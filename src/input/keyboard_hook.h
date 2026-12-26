#pragma once
// Win+Tab takeover (Phase 5): a WH_KEYBOARD_LL hook on its own thread. On Win+Tab it swallows the
// Tab and injects the "bridge" chord Ctrl+Alt+F24, which the app has registered with RegisterHotKey
// (with and without MOD_WIN). The resulting WM_HOTKEY gives the overlay foreground rights, and the
// injected key also stops the shell from opening Start when Win is released.
// Safety: no system setting changes. If this process crashes or exits, Windows removes the hook; if
// the hook thread ever stalls past LowLevelHooksTimeout, Windows removes it silently. Either way
// Win+Tab opens Windows Task View again.
#include <windows.h>

#include <atomic>
#include <thread>

#include "input/wintab_detector.h"

namespace mc {

class KeyboardHook {
public:
    static constexpr WORD kBridgeKey = VK_F24;  // modifiers: Ctrl+Alt (Win too when the user holds it)
    static constexpr WORD kDesktopPrevKey = VK_F21, kDesktopNextKey = VK_F22;  // same modifiers: Ctrl+Win+Left / Right
    static constexpr WORD kSearchKey = VK_F20;  // same modifiers: Win+S
    static constexpr WORD kSwitchKey = VK_F19;  // same modifiers (Shift too while held): Alt was let go in the app switcher
    static constexpr WORD kFocusKey = VK_F18;   // likewise: the app switcher takes the focus from Windows' own
    static constexpr UINT kMsgSwitch = WM_APP + 47;  // wParam: WinTabDetector::Action

    ~KeyboardHook() { stop(); }
    // acceptInjected: tests only; winKeyAlone: a lone Win tap opens the overview. See WinTabDetector.
    bool start(bool acceptInjected, bool winKeyAlone = false);
    void stop();
    void reinstall();  // after resume / display change / overview close: re-arm in case Windows dropped it
    void forgetKeys();  // after unlocking: no key counts as held. Other desktop switches are noticed by the hook itself.
    // on: Ctrl+Win+Left/Right become bridge chords, and Windows does not see the arrow, so its own switch animation does
    // not run. off: the keys are Windows' again.
    static void takeDesktopKeys(bool on);
    static void takeSearchKey(bool on);  // Win+S likewise
    static void takeSearchTap(bool on);  // a lone Win tap opens the search panel
    // Alt+Tab goes to the app switcher: `w` gets kMsgSwitch for every key, and the kSwitchKey chord when Alt is let go. Null: off.
    static void takeAltTab(HWND w);
    static bool takesAltTab();
    void joinSwitch();  // Alt is down though the hook did not see it: the keys go to the switcher from now on
    // Our chord; its WM_HOTKEY also gives the right to come to the front. False: not sent, so a swallowed key-up must go through.
    static bool sendBridge(WORD key, WORD modUp = 0);
    // While one exists no chord is on its way. WM_HOTKEY comes 2 to 9 ms before the key-ups of its chord, and Windows drops those
    // when an elevated window has come to the front by then: Ctrl and Alt stayed down.
    struct Quiet {
        Quiet();
        ~Quiet();
        Quiet(const Quiet&) = delete;
        Quiet& operator=(const Quiet&) = delete;
    };
    static void takeCapsLock(bool on);   // CapsLock opens the overview; if it is lit it is switched off first
    bool active() const { return installed_; }

private:
    static LRESULT CALLBACK proc(int code, WPARAM wp, LPARAM lp);
    void run(bool acceptInjected, bool winKeyAlone);

    std::thread thread_;
    std::atomic<DWORD> threadId_{0};
    std::atomic<bool> installed_{false};
    HANDLE ready_ = nullptr;
};

}  // namespace mc
