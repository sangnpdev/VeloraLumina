#pragma once
// Alt+Tab as on a Mac (ADR-024): one row with an icon per app, and live pictures of the windows of the chosen one when it has several.
// Never takes the focus: the keyboard hook sends the keys while Alt is down, and its chord when Alt is let go.
// Lives on the UI thread like the search panel, hidden and at rest until Alt+Tab.
#include <windows.h>

#include <functional>
#include <memory>
#include <vector>

#include "input/wintab_detector.h"
#include "window/window_manager.h"

namespace mc {

class AppSwitcher {
public:
    AppSwitcher();
    ~AppSwitcher();
    AppSwitcher(const AppSwitcher&) = delete;
    AppSwitcher& operator=(const AppSwitcher&) = delete;

    // on: gets ready; off: frees everything. windows: those to choose from, top to bottom.
    void configure(HINSTANCE inst, bool on, std::function<std::vector<WindowInfo>()> windows);
    void key(WinTabDetector::Action a);
    void commit();  // Alt was let go: goes to the chosen window. Call it from WM_HOTKEY, which gives the right to do so.
    bool ready() const { return impl_ != nullptr; }

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace mc
