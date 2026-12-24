#pragma once
// Translation + uniform scale + opacity of a rectangle with a fixed aspect ratio. Used for window
// cards and for shared-element transitions (a card flying between two layouts).
#include <algorithm>

#include "animation/animation.h"
#include "core/geometry.h"

namespace mc::anim {

class VisualMotion {
public:
    VisualMotion() = default;
    // `base` fixes the aspect ratio and the size at scale 1.
    VisualMotion(double baseW, double baseH) : baseW_(std::max(baseW, 1.0)), baseH_(std::max(baseH, 1.0)) {}

    // A velocity (px/s) is not applied now; the next springTo() launches with it.
    void jump(const Rect& r, double opacity, double vx = 0.0, double vy = 0.0) {
        cx_.jump(r.cx(), vx);
        cy_.jump(r.cy(), vy);
        scale_.jump(r.w / baseW_);
        opacity_.jump(opacity);
    }

    // A gesture catches the motion at progress p between a and b: remember how far off that line it is, for scrub().
    void grab(const Rect& a, const Rect& b, double p, double opacity, double now) {
        const Rect r = lerp(a, b, p);
        offX_ = cx_.value(now) - r.cx();
        offY_ = cy_.value(now) - r.cy();
        offScale_ = scale_.value(now) - r.w / baseW_;
        offOpacity_ = opacity_.value(now) - opacity;
    }

    // Gesture scrub: place at lerp(a, b, p) moving with dp/dt = pVelocity, so a following springTo
    // continues the finger's motion. `keep` (0..1): share of the offset from grab() that is left.
    void scrub(const Rect& a, const Rect& b, double p, double pVelocity, double opacity, double keep = 0.0) {
        const Rect r = lerp(a, b, p);
        cx_.jump(r.cx() + offX_ * keep, (b.cx() - a.cx()) * pVelocity);
        cy_.jump(r.cy() + offY_ * keep, (b.cy() - a.cy()) * pVelocity);
        scale_.jump(r.w / baseW_ + offScale_ * keep, (b.w - a.w) / baseW_ * pVelocity);
        opacity_.jump(opacity + offOpacity_ * keep);
    }

    // Retargets all channels; current velocities carry over. Only r's width sets the scale.
    void springTo(const Rect& r, double opacity, double now, const SpringParams& p, double delay = 0.0) {
        cx_.springTo(r.cx(), now, p, kPositionEps, delay);
        cy_.springTo(r.cy(), now, p, kPositionEps, delay);
        scale_.springTo(r.w / baseW_, now, p, kPositionEps / baseW_, delay);
        opacity_.springTo(opacity, now, p, kOpacityEps, delay);
    }

    // Timed Bézier on all channels (desktop transitions). Does not carry velocity.
    void easeTo(const Rect& r, double opacity, double now, double duration, CubicBezier bez, double delay = 0.0) {
        cx_.easeTo(r.cx(), now, duration, bez, delay);
        cy_.easeTo(r.cy(), now, duration, bez, delay);
        scale_.easeTo(r.w / baseW_, now, duration, bez, delay);
        opacity_.easeTo(opacity, now, duration, bez, delay);
    }

    // Moves the picture by dx now, keeping its velocity (its frame of reference moved the other way).
    void shiftX(double dx, double now) { cx_.jump(cx_.value(now) + dx, cx_.velocity(now)); }

    Rect rect(double now) const {
        const double s = scale_.value(now), w = baseW_ * s, h = baseH_ * s;
        return {cx_.value(now) - w * 0.5, cy_.value(now) - h * 0.5, w, h};
    }
    double opacity(double now) const { return std::clamp(opacity_.value(now), 0.0, 1.0); }
    bool settled(double now) const {
        return cx_.settled(now) && cy_.settled(now) && scale_.settled(now) && opacity_.settled(now);
    }

private:
    static constexpr double kPositionEps = 0.25;        // px: the last step to the target; cards move in sub-pixels, half a pixel was a visible tick
    static constexpr double kOpacityEps = 1.0 / 512.0;  // half of one 8-bit opacity step
    double baseW_ = 1, baseH_ = 1;
    double offX_ = 0, offY_ = 0, offScale_ = 0, offOpacity_ = 0;
    AnimatedValue cx_, cy_, scale_, opacity_;
};

}  // namespace mc::anim
