#pragma once
// Zero-idle-CPU Hot Corners: creates tiny 2x2 invisible topmost trigger windows ONLY for enabled corners.
// No polling, no global mouse hooks. Other topmost windows (the top bar of a dock program) can come to lie over a corner, so while
// a corner is on, a change of the foreground window puts ours back on top, then and once more a moment later.
// Automatically ignores triggers during fullscreen apps.
#include <windows.h>

#include <array>
#include <functional>
#include <string>

namespace mc {

class HotCorners {
public:
    enum Corner { TopLeft = 0, TopRight = 1, BottomLeft = 2, BottomRight = 3 };

    ~HotCorners() { stop(); }

    void configure(HINSTANCE inst, const std::array<std::string, 4>& actions,
                   std::function<void(const std::string&)> onTrigger);
    void reposition();
    void keepOnTop();  // where the window of another program lies over a corner
    void stop();

private:
    struct Slot {
        HWND hwnd = nullptr;
        std::string action;
        bool armed = true;
        bool tracking = false;
        ULONGLONG lastTrigger = 0;
        HotCorners* owner = nullptr;
    };

    static LRESULT CALLBACK wndProc(HWND, UINT, WPARAM, LPARAM);
    static bool isForegroundFullscreen();
    static void CALLBACK onForeground(HWINEVENTHOOK, DWORD, HWND, LONG, LONG, DWORD, DWORD);
    static void CALLBACK onSettled(HWND, UINT, UINT_PTR, DWORD);

    HINSTANCE inst_ = nullptr;
    HWINEVENTHOOK foregroundHook_ = nullptr;
    UINT_PTR settleTimer_ = 0;  // one shot
    std::array<Slot, 4> slots_{};
    std::function<void(const std::string&)> onTrigger_;
};

}  // namespace mc
