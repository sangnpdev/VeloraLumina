#include "input/keyboard_hook.h"

#include <vector>

#include "diagnostics/log.h"

namespace mc {

namespace {
constexpr UINT kMsgReinstall = WM_APP + 1;  // thread messages to the hook thread
constexpr UINT kMsgForgetKeys = WM_APP + 2;
constexpr UINT kMsgJoinSwitch = WM_APP + 3;
// The hook procedure has no context parameter; one hook per process.
WinTabDetector* g_detector = nullptr;
HHOOK g_hook = nullptr;
std::atomic<bool> g_desktopKeys{false}, g_searchKey{false}, g_searchTap{false}, g_capsLock{false};
std::atomic<HWND> g_switcher{nullptr};
std::atomic<bool> g_chord{false};  // a chord is being sent, or must not be
}  // namespace

bool KeyboardHook::start(bool acceptInjected, bool winKeyAlone) {
    stop();
    ready_ = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (!ready_) { log::lastError("CreateEvent(hook ready)"); return false; }
    thread_ = std::thread([this, acceptInjected, winKeyAlone] { run(acceptInjected, winKeyAlone); });
    WaitForSingleObject(ready_, 2000);
    return installed_;
}

void KeyboardHook::stop() {
    if (!thread_.joinable()) return;
    PostThreadMessageW(threadId_, WM_QUIT, 0, 0);
    thread_.join();
    CloseHandle(ready_);
    ready_ = nullptr;
}

void KeyboardHook::takeDesktopKeys(bool on) { g_desktopKeys = on; }
void KeyboardHook::takeSearchKey(bool on) { g_searchKey = on; }
void KeyboardHook::takeSearchTap(bool on) { g_searchTap = on; }
void KeyboardHook::takeAltTab(HWND w) { g_switcher = w; }
bool KeyboardHook::takesAltTab() { return g_switcher != nullptr; }

KeyboardHook::Quiet::Quiet() {
    for (int i = 0; i < 100 && g_chord.exchange(true); ++i) Sleep(1);  // the hook holds it for some milliseconds at most
}
KeyboardHook::Quiet::~Quiet() { g_chord = false; }

void KeyboardHook::takeCapsLock(bool on) {
    if (on && !g_capsLock && GetKeyState(VK_CAPITAL) & 1) {  // the key could not switch it off any more
        INPUT in[2]{};
        in[0].type = in[1].type = INPUT_KEYBOARD;
        in[0].ki.wVk = in[1].ki.wVk = VK_CAPITAL;
        in[1].ki.dwFlags = KEYEVENTF_KEYUP;
        if (SendInput(2, in, sizeof(INPUT)) != 2) log::lastError("SendInput(CapsLock off)");
    }
    g_capsLock = on;
}

void KeyboardHook::reinstall() {
    if (threadId_) PostThreadMessageW(threadId_, kMsgReinstall, 0, 0);
}

void KeyboardHook::forgetKeys() {
    if (threadId_) PostThreadMessageW(threadId_, kMsgForgetKeys, 0, 0);
}

void KeyboardHook::joinSwitch() {
    if (threadId_) PostThreadMessageW(threadId_, kMsgJoinSwitch, 0, 0);
}

void KeyboardHook::run(bool acceptInjected, bool winKeyAlone) {
    threadId_ = GetCurrentThreadId();
    MSG msg;
    PeekMessageW(&msg, nullptr, WM_USER, WM_USER, PM_NOREMOVE);  // create the queue before anyone posts to it
    WinTabDetector detector(acceptInjected, winKeyAlone);
    g_detector = &detector;
    auto install = [&] {
        if (g_hook) UnhookWindowsHookEx(g_hook);
        g_hook = SetWindowsHookExW(WH_KEYBOARD_LL, &KeyboardHook::proc, GetModuleHandleW(nullptr), 0);
        installed_ = g_hook != nullptr;
        if (!g_hook) log::lastError("SetWindowsHookEx(WH_KEYBOARD_LL)");
    };
    install();
    // Win+L: the lock screen gets the Win key-up. Without this the first Win tap after unlocking went to Start.
    const HWINEVENTHOOK desktopSwitch = SetWinEventHook(EVENT_SYSTEM_DESKTOPSWITCH, EVENT_SYSTEM_DESKTOPSWITCH, nullptr,
        [](HWINEVENTHOOK, DWORD, HWND, LONG, LONG, DWORD, DWORD) { if (g_detector) g_detector->forgetKeys(); }, 0, 0, WINEVENT_OUTOFCONTEXT);
    if (!desktopSwitch) log::lastError("SetWinEventHook(desktop switch)");
    log::write("keyboard hook %s%s", installed_ ? "installed" : "NOT installed", acceptInjected ? " (accepting injected input: test mode)" : "");
    SetEvent(ready_);

    // The hook procedure runs on this thread, inside GetMessage: keep this loop free of other work.
    while (GetMessageW(&msg, nullptr, 0, 0) > 0)
        if (msg.message == kMsgReinstall && !msg.hwnd) install();
        else if (msg.message == kMsgForgetKeys && !msg.hwnd) detector.forgetKeys();
        else if (msg.message == kMsgJoinSwitch && !msg.hwnd) detector.joinSwitch();
        else DispatchMessageW(&msg);

    if (desktopSwitch) UnhookWinEvent(desktopSwitch);
    if (g_hook) UnhookWindowsHookEx(g_hook);
    g_hook = nullptr;
    g_detector = nullptr;
    installed_ = false;
    threadId_ = 0;
    log::write("keyboard hook removed");
}

bool KeyboardHook::sendBridge(WORD bridge, WORD modUp) {
    if (g_chord.exchange(true)) return false;
    // Ctrl+Alt+`bridge`; modifiers the user already holds are left alone (same rule as desktop shortcuts).
    // modUp: a Win or Alt key whose key-up the hook swallowed; it is released after the chord.
    std::vector<INPUT> in;
    auto key = [&](WORD vk, bool up) {
        INPUT i{};
        i.type = INPUT_KEYBOARD;
        i.ki.wVk = vk;
        i.ki.dwFlags = (up ? KEYEVENTF_KEYUP : 0) | (vk == VK_RMENU ? KEYEVENTF_EXTENDEDKEY : 0);
        in.push_back(i);
    };
    const bool ctrlHeld = GetAsyncKeyState(VK_CONTROL) < 0, altHeld = GetAsyncKeyState(VK_MENU) < 0;
    if (!ctrlHeld) key(VK_CONTROL, false);
    if (!altHeld) key(VK_MENU, false);
    key(bridge, false);
    key(bridge, true);
    if (!altHeld) key(VK_MENU, true);
    if (!ctrlHeld) key(VK_CONTROL, true);
    if (modUp) key(modUp, true);
    const UINT sent = SendInput(UINT(in.size()), in.data(), sizeof(INPUT));
    g_chord = false;
    if (sent != in.size()) log::lastError("SendInput(bridge chord)");
    return sent != 0;
}

LRESULT CALLBACK KeyboardHook::proc(int code, WPARAM wp, LPARAM lp) {
    if (code == HC_ACTION && g_detector) {
        const auto* k = reinterpret_cast<const KBDLLHOOKSTRUCT*>(lp);
        const KeyEvent e{k->vkCode, wp == WM_KEYDOWN || wp == WM_SYSKEYDOWN, (k->flags & LLKHF_INJECTED) != 0};
        if (e.down) {
            const auto held = [](int vk) { return GetAsyncKeyState(vk) < 0; };
            g_detector->syncModifiers(held(VK_CONTROL), held(VK_MENU), held(VK_SHIFT), held(VK_LWIN) || held(VK_RWIN));
        }
        const HWND switcher = g_switcher;
        const auto action = g_detector->onKey(e, g_desktopKeys, g_searchKey, g_searchTap, g_capsLock, switcher != nullptr);
        switch (action) {
        case WinTabDetector::Action::Trigger:
            sendBridge(kBridgeKey);
            return 1;
        case WinTabDetector::Action::TriggerWinUp:
            if (sendBridge(kBridgeKey, WORD(k->vkCode))) return 1;  // chord first, then the Win key-up: the shell keeps Start closed
            break;
        case WinTabDetector::Action::DesktopPrev:
            sendBridge(kDesktopPrevKey);
            return 1;
        case WinTabDetector::Action::DesktopNext:
            sendBridge(kDesktopNextKey);
            return 1;
        case WinTabDetector::Action::Search:
            sendBridge(kSearchKey);
            return 1;
        case WinTabDetector::Action::SearchWinUp:
            if (sendBridge(kSearchKey, WORD(k->vkCode))) return 1;
            break;
        case WinTabDetector::Action::Swallow:
            // Windows saw this key go down (in front of an elevated window, say), so it must see it go up.
            if (!e.down && GetAsyncKeyState(int(k->vkCode)) < 0) break;
            return 1;
        case WinTabDetector::Action::SwitchCommit:
            if (sendBridge(kSwitchKey, WORD(k->vkCode))) return 1;
            break;
        case WinTabDetector::Action::Pass:
            break;
        default:  // the other keys of the switcher
            PostMessageW(switcher, kMsgSwitch, WPARAM(action), 0);
            return 1;
        }
    }
    return CallNextHookEx(nullptr, code, wp, lp);
}

}  // namespace mc
