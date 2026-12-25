#include "input/touchpad_gesture.h"

#include <algorithm>
#include <cmath>
#include <utility>

namespace mc {

namespace {
constexpr double kSwipeMm = 2.5;     // vertical travel that makes it a swipe
constexpr double kSidewaysMm = 4.0;  // horizontal travel that makes it none
constexpr double kFourMm = 6.0;      // travel of four fingers that counts
constexpr double kTapMm = 2.0;
constexpr double kTapSec = 0.30;     // from the first finger down to the last one up
constexpr double kJoinSec = 0.35;    // a third or fourth finger that comes later rests there by chance (a scroll goes on)
}  // namespace

TouchEvent TouchpadGesture::feed(double t, const std::vector<TouchContact>& down) {
    using Kind = TouchEvent::Kind;
    if (down.empty()) {
        const bool tap = active_ && !dead_ && !swiping_ && start_.size() == 3 && t - t0_ <= kTapSec && moved_ <= kTapMm;
        const TouchEvent e{swiping_ ? Kind::SwipeEnd : tap ? Kind::Tap : Kind::None, dy_};
        reset();
        return e;
    }
    if (!active_) {
        active_ = true;
        t0_ = t;
    }
    if (dead_) return {};
    const std::size_t n = down.size();
    if (n < 3 || n > 4 || n < start_.size() || (swiping_ && n > 3)) {
        dead_ = swiping_ || n > 3 || start_.size() > 3;
        return {std::exchange(swiping_, false) ? Kind::SwipeEnd : Kind::None, dy_};
    }
    if (n > start_.size()) {
        if (t - t0_ > kJoinSec) dead_ = true;
        start_ = down;
        moved_ = 0;
        return {};
    }
    double dx = 0, dy = 0;
    for (const auto& c : down) {
        const auto from = std::find_if(start_.begin(), start_.end(), [&](const TouchContact& s) { return s.id == c.id; });
        if (from == start_.end()) {  // a finger was lifted and put down again
            dead_ = true;
            return {std::exchange(swiping_, false) ? Kind::SwipeEnd : Kind::None, dy_};
        }
        moved_ = std::max(moved_, std::hypot(c.x - from->x, c.y - from->y));
        dx += (c.x - from->x) / double(n);
        dy += (c.y - from->y) / double(n);
    }
    if (n == 4) {  // one step per swipe; up and down belong to nobody
        dead_ = std::max(std::abs(dx), std::abs(dy)) >= kFourMm;
        if (!dead_ || std::abs(dx) <= 1.5 * std::abs(dy)) return {};
        return {dx < 0 ? Kind::FourLeft : Kind::FourRight};
    }
    dy_ = dy;
    if (swiping_) return {Kind::SwipeMove, dy};
    if (std::abs(dy) >= kSwipeMm && std::abs(dy) > 1.5 * std::abs(dx)) {
        swiping_ = true;
        return {Kind::SwipeBegin, dy};
    }
    if (std::abs(dx) >= kSidewaysMm) dead_ = true;
    return {};
}

}  // namespace mc
