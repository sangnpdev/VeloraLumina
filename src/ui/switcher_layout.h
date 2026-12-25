#pragma once
// Pure logic of the app switcher (ADR-024): what is chosen, and where everything is. Physical pixels.
#include <vector>

#include "core/geometry.h"

namespace mc::ui {

// Which app and which of its windows is chosen. Apps and windows are in the order they were last used.
struct SwitcherPick {
    std::vector<int> windows;  // per app, at least 1
    int app = 0, window = 0;
    bool inWindows = false;    // the arrows move between the windows
    bool frontFirst = false;   // app 0 is the one in front: its other window is the interesting one

    void begin(std::vector<int> counts, bool front, bool reverse);
    void tab(bool reverse);
    void side(int step);       // left or right, in the row that has the arrows
    void down();
    void up() { inWindows = false; window = 0; }
    void remove(int a, int w);  // the window is gone; the app too when it was its last
    bool empty() const { return windows.empty(); }
};

// The icons and the windows are placed from the middle line of the panel (x = 0), which stays where it is when another app is
// chosen and the panel changes its width. y from the top of the panel.
struct SwitcherLayout {
    double w = 0, h = 0;
    std::vector<Rect> cells, icons;  // as many apps as fit
    Rect name;                       // the row for the name of the chosen app
    double dotsY = 0;
    std::vector<Rect> tiles, shots, titles;  // as many windows as fit; empty = the app has only one
};

constexpr double kSwitcherShotH = 132;  // at 96 DPI

// aspects: width / height of the windows of the chosen app; one or none = no row of windows. maxW: the widest the panel may be.
SwitcherLayout layoutSwitcher(int apps, const std::vector<double>& aspects, double maxW, double scale);
// Where a name of this width goes in its row: centred below its icon, as far as the panel allows.
Rect switcherName(const Rect& row, double middle, double width);

}  // namespace mc::ui
