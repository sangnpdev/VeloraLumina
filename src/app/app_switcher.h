#pragma once
// Alt+Tab as on a Mac (ADR-024): one row with an icon per app, and live pictures of the windows of the chosen one when it has several.
// Never takes the focus: the keyboard hook sends the keys while Alt is down, and its chord when Alt is let go. The one exception:
// an elevated window is in front. The hook is blind then, Windows' own switcher starts, and this one takes the focus from it.
// Takes a drag along: resting on a card brings its window to the front, and the drop happens there.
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
    // join: tells the keyboard hook that Alt is down, when the switcher takes over from Windows' own.
    void configure(HINSTANCE inst, bool on, std::function<std::vector<WindowInfo>()> windows, std::function<void()> join);
    void key(WinTabDetector::Action a);
    // Both from WM_HOTKEY, which gives the right to change what is in front.
    void commit();     // Alt was let go: goes to the chosen window
    void takeFocus();  // from Windows' own switcher
    bool ready() const { return impl_ != nullptr; }

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace mc
