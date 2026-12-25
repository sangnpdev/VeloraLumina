#pragma once
// Three fingers on a touchpad: a swipe up or down that can be followed, or a tap. Four: a swipe left or right. Pure: positions in, gestures out. No <windows.h>.
#include <vector>

namespace mc {

struct TouchContact {
    unsigned id = 0;
    double x = 0, y = 0;  // mm, y grows toward the user
};

struct TouchEvent {
    enum class Kind { None, SwipeBegin, SwipeMove, SwipeEnd, Tap, FourLeft, FourRight } kind = Kind::None;
    double dy = 0;  // mm since the fingers came down; negative = away from the user (up)
};

class TouchpadGesture {
public:
    // `down`: the fingers on the pad now, one call per report. t: seconds.
    TouchEvent feed(double t, const std::vector<TouchContact>& down);
    bool swiping() const { return swiping_; }
    void reset() { *this = {}; }

private:
    std::vector<TouchContact> start_;  // where all three or four were first seen together
    double t0_ = 0;       // the first finger came down
    double moved_ = 0;    // the farthest any of them went
    double dy_ = 0;
    bool active_ = false, swiping_ = false;
    bool dead_ = false;   // something else (five fingers, the wrong way, over): nothing more until all are up
};

}  // namespace mc
