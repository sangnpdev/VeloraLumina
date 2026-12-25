#include "app/hot_corners.h"

#include <algorithm>

namespace mc {

namespace {

constexpr wchar_t kCornerClass[] = L"VeloraHotCornerTrigger";
constexpr int kCornerSizePx = 2;
constexpr ULONGLONG kCooldownMs = 650;
constexpr UINT kSettleMs = 700;  // a dock comes back up a moment after the foreground changed
HotCorners* g_corners = nullptr;  // one per app; the hook and the timer carry no context

}  // namespace

bool HotCorners::isForegroundFullscreen() {
    HWND fg = GetForegroundWindow();
    if (!fg) return false;
    wchar_t cls[64] = {};
    GetClassNameW(fg, cls, int(std::size(cls)));
    if (wcscmp(cls, L"Progman") == 0 || wcscmp(cls, L"WorkerW") == 0 || wcscmp(cls, L"Shell_TrayWnd") == 0)
        return false;
    RECT wr{};
    if (!GetWindowRect(fg, &wr)) return false;
    HMONITOR mon = MonitorFromWindow(fg, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi{sizeof mi};
    if (!GetMonitorInfoW(mon, &mi)) return false;
    return wr.left <= mi.rcMonitor.left && wr.top <= mi.rcMonitor.top &&
           wr.right >= mi.rcMonitor.right && wr.bottom >= mi.rcMonitor.bottom;
}

LRESULT CALLBACK HotCorners::wndProc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    Slot* slot = nullptr;
    if (msg == WM_NCCREATE) {
        slot = static_cast<Slot*>(reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams);
        SetWindowLongPtrW(h, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(slot));
    } else {
        slot = reinterpret_cast<Slot*>(GetWindowLongPtrW(h, GWLP_USERDATA));
    }
    if (!slot) return DefWindowProcW(h, msg, wp, lp);

    switch (msg) {
    case WM_MOUSEMOVE: {
        if (!slot->tracking) {
            TRACKMOUSEEVENT tme{sizeof tme, TME_LEAVE, h, 0};
            TrackMouseEvent(&tme);
            slot->tracking = true;
        }
        const ULONGLONG now = GetTickCount64();
        if (slot->armed && now - slot->lastTrigger >= kCooldownMs && !isForegroundFullscreen()) {
            slot->armed = false;
            slot->lastTrigger = now;
            if (slot->owner && slot->owner->onTrigger_ && !slot->action.empty() && slot->action != "off")
                slot->owner->onTrigger_(slot->action);
        }
        return 0;
    }
    case WM_MOUSELEAVE:
        slot->tracking = false;
        slot->armed = true;
        return 0;
    case WM_MOUSEACTIVATE:
        return MA_NOACTIVATE;
    }
    return DefWindowProcW(h, msg, wp, lp);
}

void HotCorners::configure(HINSTANCE inst, const std::array<std::string, 4>& actions,
                           std::function<void(const std::string&)> onTrigger) {
    stop();
    inst_ = inst;
    onTrigger_ = std::move(onTrigger);

    bool any = false;
    for (const auto& a : actions)
        if (!a.empty() && a != "off") any = true;
    if (!any) return;  // zero windows when all corners are off

    WNDCLASSEXW wc{sizeof wc};
    wc.lpfnWndProc = &HotCorners::wndProc;
    wc.hInstance = inst;
    wc.lpszClassName = kCornerClass;
    RegisterClassExW(&wc);

    for (int i = 0; i < 4; ++i) {
        slots_[i].action = actions[i];
        slots_[i].armed = true;
        slots_[i].tracking = false;
        slots_[i].lastTrigger = 0;
        slots_[i].owner = this;
        if (actions[i].empty() || actions[i] == "off") continue;
        HWND w = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_LAYERED,
                                 kCornerClass, L"", WS_POPUP, 0, 0, kCornerSizePx, kCornerSizePx,
                                 nullptr, nullptr, inst, &slots_[i]);
        if (w) {
            SetLayeredWindowAttributes(w, 0, 1, LWA_ALPHA);  // invisible 1/255 alpha while remaining hit-testable
            slots_[i].hwnd = w;
            ShowWindow(w, SW_SHOWNOACTIVATE);
        }
    }
    reposition();
    g_corners = this;
    foregroundHook_ = SetWinEventHook(EVENT_SYSTEM_FOREGROUND, EVENT_SYSTEM_FOREGROUND, nullptr, &HotCorners::onForeground, 0, 0, WINEVENT_OUTOFCONTEXT);
}

void HotCorners::onForeground(HWINEVENTHOOK, DWORD, HWND, LONG, LONG, DWORD, DWORD) {
    if (!g_corners) return;
    g_corners->keepOnTop();
    g_corners->settleTimer_ = SetTimer(nullptr, g_corners->settleTimer_, kSettleMs, &HotCorners::onSettled);
}

void HotCorners::onSettled(HWND, UINT, UINT_PTR id, DWORD) {
    KillTimer(nullptr, id);
    if (!g_corners) return;
    g_corners->settleTimer_ = 0;
    g_corners->keepOnTop();
}

void HotCorners::keepOnTop() {
    for (const auto& s : slots_) {
        RECT r{};
        if (!s.hwnd || !GetWindowRect(s.hwnd, &r)) continue;
        const HWND above = WindowFromPoint({r.left, r.top});
        DWORD pid = 0;
        if (above) GetWindowThreadProcessId(above, &pid);
        if (above == s.hwnd || pid == GetCurrentProcessId()) continue;  // the open overview stays above
        SetWindowPos(s.hwnd, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOACTIVATE | SWP_NOMOVE | SWP_NOSIZE);
    }
}

void HotCorners::reposition() {
    const HMONITOR mon = MonitorFromPoint({0, 0}, MONITOR_DEFAULTTOPRIMARY);
    MONITORINFO mi{sizeof mi};
    if (!GetMonitorInfoW(mon, &mi)) return;
    const RECT& r = mi.rcMonitor;
    const int xs[4] = {r.left, r.right - kCornerSizePx, r.left, r.right - kCornerSizePx};
    const int ys[4] = {r.top, r.top, r.bottom - kCornerSizePx, r.bottom - kCornerSizePx};
    for (int i = 0; i < 4; ++i) {
        if (slots_[i].hwnd) {
            SetWindowPos(slots_[i].hwnd, HWND_TOPMOST, xs[i], ys[i], kCornerSizePx, kCornerSizePx,
                         SWP_NOACTIVATE | SWP_SHOWWINDOW);
        }
    }
}

void HotCorners::stop() {
    if (foregroundHook_) UnhookWinEvent(foregroundHook_);
    if (settleTimer_) KillTimer(nullptr, settleTimer_);
    foregroundHook_ = nullptr;
    settleTimer_ = 0;
    if (g_corners == this) g_corners = nullptr;
    for (auto& s : slots_) {
        if (s.hwnd) {
            DestroyWindow(s.hwnd);
            s.hwnd = nullptr;
        }
        s.action.clear();
        s.armed = true;
        s.tracking = false;
    }
    onTrigger_ = nullptr;
}

}  // namespace mc
