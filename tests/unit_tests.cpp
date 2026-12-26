#include "test_main.h"

#include <cstdio>

#include "animation/animation.h"
#include "animation/gesture.h"
#include "animation/visual_motion.h"
#include "config/animation_config.h"
#include "config/json.h"
#include "desktop/desktop_state.h"
#include "effects/effects_collision.h"
#include "effects/effects_themes.h"
#include "effects/decor_model.h"
#include "effects/event_calendar.h"
#include "effects/effects_rules.h"
#include "effects/effects_simulation.h"
#include "effects/effects_types.h"
#include "input/touchpad_gesture.h"
#include "input/wintab_detector.h"
#include "session/session_core.h"
#include "app/autostart.h"
#include "ui/control_center_layout.h"
#include "search/search_core.h"
#include "ui/layout.h"
#include "ui/search_layout.h"
#include "ui/switcher_layout.h"
#include "ui/tile_menu_layout.h"
#include "ui/traffic_lights.h"
#include "window/app_registry.h"
#include "window/compat_engine.h"
#include "window/layout_engine.h"
#include "window/titlebar_profile.h"
#include "window/window_classifier.h"
#include "window/window_filter.h"

using namespace mc;
using namespace mc::anim;

// ---------- Bézier ----------
TEST(bezier_endpoints_and_linear) {
    for (auto b : {easing::linear, easing::easeIn, easing::easeOut, easing::easeInOut, easing::emphasized}) {
        CHECK_NEAR(b(0.0), 0.0, 1e-9);
        CHECK_NEAR(b(1.0), 1.0, 1e-9);
        CHECK_NEAR(b(-1.0), 0.0, 1e-9);
        CHECK_NEAR(b(2.0), 1.0, 1e-9);
    }
    for (double x = 0; x <= 1.0; x += 0.1) CHECK_NEAR(easing::linear(x), x, 1e-6);
}

TEST(bezier_shapes_and_monotonic) {
    CHECK(easing::easeIn(0.5) < 0.5);
    CHECK(easing::easeOut(0.5) > 0.5);
    CHECK_NEAR(easing::easeInOut(0.5), 0.5, 1e-5);
    double prev = 0;
    for (int i = 1; i <= 1000; ++i) {
        const double v = easing::emphasized(i / 1000.0);
        CHECK(v >= prev - 1e-9);
        prev = v;
    }
}

TEST(bezier_known_value) {
    // CSS "ease" (0.25,0.1,0.25,1) at x=0.5 is ~0.8024 (reference value from browser engines).
    CHECK_NEAR((CubicBezier{0.25, 0.1, 0.25, 1.0})(0.5), 0.8024, 1e-3);
}

// ---------- Spring ----------
TEST(spring_starts_at_zero_with_initial_velocity) {
    for (double z : {0.3, 1.0, 2.0}) {
        Spring s({200, z, 1, 3.0});
        CHECK_NEAR(s.value(0), 0.0, 1e-9);
        CHECK_NEAR(s.velocity(0), 3.0, 1e-9);
    }
}

TEST(spring_converges_and_settles) {
    for (double z : {0.3, 0.86, 1.0, 1.5}) {
        Spring s({300, z, 1, 0});
        const double T = s.settleTime();
        CHECK(T > 0.05 && T < 10.0);
        for (double t = T; t < T + 2.0; t += 0.01) CHECK(std::abs(s.value(t) - 1.0) < 1e-3);
    }
}

TEST(spring_velocity_matches_derivative) {
    for (double z : {0.4, 1.0, 1.7}) {
        Spring s({250, z, 1.3, -1.0});
        for (double t = 0.01; t < 1.0; t += 0.05) {
            const double h = 1e-6;
            CHECK_NEAR(s.velocity(t), (s.value(t + h) - s.value(t - h)) / (2 * h), 1e-3);
        }
    }
}

TEST(spring_underdamped_overshoots_critical_does_not) {
    Spring under({300, 0.3, 1, 0}), crit({300, 1.0, 1, 0});
    double maxU = 0, maxC = 0;
    for (double t = 0; t < 3; t += 0.001) { maxU = std::max(maxU, under.value(t)); maxC = std::max(maxC, crit.value(t)); }
    CHECK(maxU > 1.1);
    CHECK(maxC <= 1.0 + 1e-9);
}

TEST(spring_matches_numeric_integration) {
    // Semi-implicit Euler with a tiny step as an independent reference.
    SpringParams p{280, 0.7, 1.0, 0.5};
    Spring s(p);
    double x = 0, v = p.initialVelocity, t = 0;
    const double dt = 1e-5, c = 2 * p.dampingRatio * std::sqrt(p.stiffness * p.mass);
    while (t < 0.5) { v += (-p.stiffness * (x - 1) - c * v) / p.mass * dt; x += v * dt; t += dt; }
    CHECK_NEAR(s.value(t), x, 2e-3);
}

// ---------- Curve / Track / stagger ----------
TEST(curve_timed_and_track_delay) {
    Track tr{0.1, Curve::timed(0.2, easing::linear)};
    CHECK_NEAR(tr.progress(0.05), 0.0, 1e-9);
    CHECK_NEAR(tr.progress(0.2), 0.5, 1e-6);
    CHECK_NEAR(tr.progress(0.35), 1.0, 1e-9);
    CHECK(!tr.done(0.29));
    CHECK(tr.done(0.3 + 1e-9));  // 0.1 + 0.2 is slightly above 0.3 in binary floating point
    CHECK_NEAR(Curve::timed(0.0, easing::linear).value(0.0), 1.0, 1e-9);  // zero duration jumps to end
}

TEST(curve_spring_clamps_after_settle) {
    Curve c = Curve::spring({300, 0.5, 1, 0});
    CHECK_NEAR(c.value(c.duration() + 0.001), 1.0, 1e-12);
    CHECK_NEAR(c.value(-1), 0.0, 1e-12);
}

TEST(stagger_delay) {
    CHECK_NEAR(staggerDelay(0, 1, 0.02, 0.1), 0.0, 1e-12);
    CHECK_NEAR(staggerDelay(3, 4, 0.02, 1.0), 0.06, 1e-12);
    CHECK_NEAR(staggerDelay(29, 30, 0.02, 0.1), 0.1, 1e-12);  // compressed to maxTotal
    CHECK_NEAR(staggerDelay(15, 31, 0.02, 0.1), 0.05, 1e-12);
}

TEST(next_frame_time_is_the_next_refresh) {
    const double p = 1.0 / 240.0, a = 10.0;
    CHECK_NEAR(nextFrameTime(a + 5.01 * p, a, p), a + 6.0 * p, 1e-12);  // woke just after a refresh: the next one
    CHECK_NEAR(nextFrameTime(a + 4.95 * p, a, p), a + 6.0 * p, 1e-12);  // a little early: the same answer
    CHECK_NEAR(nextFrameTime(a + 5.5 * p, a, p), a + 6.0 * p, 1e-12);   // between refreshes (a command): the next one too
    CHECK_NEAR(nextFrameTime(a + 5.95 * p, a, p), a + 7.0 * p, 1e-12);  // too close to it to make it
    CHECK_NEAR(nextFrameTime(a - 0.99 * p, a, p), a, 1e-12);            // anchor one refresh ahead (DWM reports so at times)
    for (double now = 9.9; now < 10.1; now += 0.00037) {
        const double t = nextFrameTime(now, a, p);
        CHECK(t > now + 0.1 * p - 1e-9 && t <= now + 1.1 * p + 1e-9);
    }
    CHECK(nextFrameTime(3.0, a, 0.0) == 3.0);  // no rate known: wall clock
}

// ---------- Layout ----------
static void checkLayout(const Rect& area, const std::vector<Rect>& in, const LayoutParams& p) {
    auto out = layoutOverview(area, in, p);
    CHECK(out.size() == in.size());
    for (std::size_t i = 0; i < out.size(); ++i) {
        const Rect& r = out[i];
        CHECK(!r.empty());
        CHECK(r.x >= area.x + p.padding - 1e-6 && r.right() <= area.right() - p.padding + 1e-6);
        CHECK(r.y >= area.y + p.padding - 1e-6 && r.bottom() <= area.bottom() - p.padding + 1e-6);
        CHECK_NEAR(r.w / r.h, in[i].w / in[i].h, 1e-9);           // aspect preserved
        CHECK(r.w <= in[i].w * p.maxScale + 1e-6);                 // never upscaled past cap
        for (std::size_t j = i + 1; j < out.size(); ++j) CHECK(!r.intersects(out[j]));
    }
}

TEST(layout_counts_5_10_20_30_100) {
    const Rect area{0, 0, 2880, 1800};
    for (int n : {1, 2, 5, 10, 20, 30, 100}) {
        std::vector<Rect> in;
        for (int i = 0; i < n; ++i) in.push_back({double(i * 37 % 900), double(i * 53 % 700), 600.0 + (i % 5) * 150, 400.0 + (i % 3) * 200});
        checkLayout(area, in, {});
    }
}

TEST(layout_offset_monitor_and_extreme_aspect) {
    checkLayout({-1920, 200, 1920, 1040}, {{-1900, 220, 3000, 100}, {-1000, 300, 100, 3000}, {-500, 500, 800, 600}}, {});
}

TEST(layout_single_window_centered_and_capped) {
    LayoutParams p;
    auto out = layoutOverview({0, 0, 2000, 1000}, {{0, 0, 400, 300}}, p);
    CHECK_NEAR(out[0].w, 400 * p.maxScale, 1e-6);
    CHECK_NEAR(out[0].cx(), 1000, 1e-6);
    CHECK_NEAR(out[0].cy(), 500, 1e-6);
}

TEST(layout_degenerate_inputs) {
    CHECK(layoutOverview({0, 0, 100, 100}, {}, {}).empty());
    auto out = layoutOverview({0, 0, 50, 50}, {{0, 0, 10, 10}}, {});  // padding eats the area
    CHECK(out.size() == 1 && out[0].empty());
    auto z = layoutOverview({0, 0, 1000, 1000}, {{0, 0, 0, 0}}, {});  // zero-size window does not crash
    CHECK(z.size() == 1);
}

TEST(layout_keeps_reading_order) {
    // Two windows side by side should stay left/right of each other.
    auto out = layoutOverview({0, 0, 2000, 1000}, {{1000, 0, 800, 600}, {0, 0, 800, 600}}, {});
    CHECK(out[1].x < out[0].x);
}

// ---------- Adaptive spatial layout ----------
static std::vector<Rect> mixedWindows(int n) {
    std::vector<Rect> in;
    for (int i = 0; i < n; ++i) in.push_back({double(i * 211 % 1500), double(i * 97 % 800), 500.0 + (i * 7 % 5) * 250, 300.0 + (i * 3 % 4) * 220});
    return in;
}

TEST(layout_is_deterministic) {
    const auto in = mixedWindows(11);
    CHECK(layoutOverview({0, 0, 1920, 1080}, in, {}) == layoutOverview({0, 0, 1920, 1080}, in, {}));
}

TEST(layout_sizes_differ_but_stay_comparable) {
    LayoutParams p;
    p.labelHeight = 30;
    const auto in = mixedWindows(9);
    const auto out = layoutOverview({0, 0, 1920, 1080}, in, p);
    double lo = 1e9, hi = 0, minW = 1e9, maxW = 0;
    for (std::size_t i = 0; i < out.size(); ++i) {
        const double s = out[i].w / in[i].w;
        lo = std::min(lo, s); hi = std::max(hi, s); minW = std::min(minW, out[i].w); maxW = std::max(maxW, out[i].w);
    }
    CHECK(maxW > minW * 1.3);  // cards are not one size
    CHECK(hi < lo * 4.0);   // but no tiny/huge extremes
}

TEST(layout_stable_when_window_closes) {
    LayoutParams p;
    p.labelHeight = 30;
    const Rect area{0, 0, 1920, 1080};
    auto in = mixedWindows(12);
    const auto a = layoutOverview(area, in, p);
    in.erase(in.begin() + 5);
    std::vector<Rect> prev = a;
    prev.erase(prev.begin() + 5);
    const auto b = layoutOverview(area, in, p, prev);
    CHECK(b.size() == 11);
    for (std::size_t i = 0; i < b.size(); ++i) CHECK(b[i] == prev[i]);
}

TEST(layout_new_window_goes_to_free_space_without_moving_others) {
    LayoutParams p;
    p.labelHeight = 30;
    const Rect area{0, 0, 1920, 1080};
    auto in = mixedWindows(2);
    const auto a = layoutOverview(area, in, p);
    in.push_back({100, 100, 400, 300});
    std::vector<Rect> prev = a;
    prev.push_back({});  // new window
    const auto b = layoutOverview(area, in, p, prev);
    CHECK(b.size() == 3);
    for (std::size_t i = 0; i < 2; ++i) CHECK(b[i] == a[i]);
    CHECK(!b[2].empty());
    CHECK_NEAR(b[2].w / b[2].h, 400.0 / 300.0, 1e-9);
    for (std::size_t i = 0; i < 2; ++i) CHECK(!b[2].intersects(Rect{b[i].x, b[i].y, b[i].w, b[i].h + p.labelHeight}));
    CHECK(b[2].x >= p.padding && b[2].right() <= area.right() - p.padding);
    CHECK(b[2].y >= p.padding && b[2].bottom() + p.labelHeight <= area.bottom() - p.padding);
}

TEST(layout_full_relayout_when_no_room_or_many_closed) {
    LayoutParams p;
    const Rect area{0, 0, 1920, 1080};
    auto in = mixedWindows(20);
    const auto a = layoutOverview(area, in, p);
    in.push_back({0, 0, 1600, 1000});
    std::vector<Rect> prev = a;
    prev.push_back({});
    const auto b = layoutOverview(area, in, p, prev);  // no free slot that large: everything is re-laid out
    for (std::size_t i = 0; i < b.size(); ++i) {
        CHECK(!b[i].empty());
        for (std::size_t j = i + 1; j < b.size(); ++j) CHECK(!b[i].intersects(b[j]));
    }
    // 20 -> 1 window: the survivor grows instead of staying tiny.
    std::vector<Rect> one{in[0]}, prevOne{a[0]};
    CHECK(layoutOverview(area, one, p, prevOne)[0].w > a[0].w * 1.25);
}

TEST(layout_spacing_between_cards) {
    LayoutParams p;
    const auto out = layoutOverview({0, 0, 1920, 1080}, mixedWindows(8), p);
    for (std::size_t i = 0; i < out.size(); ++i)
        for (std::size_t j = i + 1; j < out.size(); ++j)
            CHECK(!scaled(out[i], 1.0).intersects(Rect{out[j].x - p.spacing + 1e-6, out[j].y - p.spacing + 1e-6, out[j].w + 2 * p.spacing - 2e-6, out[j].h + 2 * p.spacing - 2e-6}));
}

// ---------- Windows of one app together (ADR-015) ----------
static Rect boundsOfGroup(const std::vector<Rect>& r, const std::vector<int>& g, int id) {
    double x0 = 1e9, y0 = 1e9, x1 = -1e9, y1 = -1e9;
    for (std::size_t i = 0; i < r.size(); ++i)
        if (g[i] == id) { x0 = std::min(x0, r[i].x); y0 = std::min(y0, r[i].y); x1 = std::max(x1, r[i].right()); y1 = std::max(y1, r[i].bottom()); }
    return {x0, y0, x1 - x0, y1 - y0};
}

static void checkGrouped(const Rect& area, const std::vector<Rect>& out, const std::vector<int>& g, const LayoutParams& p) {
    for (std::size_t i = 0; i < out.size(); ++i) {
        CHECK(!out[i].empty());
        CHECK(out[i].x >= area.x + p.padding - 1e-6 && out[i].right() <= area.right() - p.padding + 1e-6);
        CHECK(out[i].y >= area.y + p.padding - 1e-6 && out[i].bottom() + p.labelHeight <= area.bottom() - p.padding + 1e-6);
        for (std::size_t j = 0; j < out.size(); ++j) {
            if (i != j) CHECK((!Rect{out[i].x, out[i].y, out[i].w, out[i].h + p.labelHeight}.intersects(out[j])));
            if (g[i] != g[j]) CHECK(!boundsOfGroup(out, g, g[i]).intersects(out[j]));  // nothing of another app in between
        }
    }
}

TEST(layout_keeps_windows_of_one_app_together) {
    LayoutParams p;
    p.labelHeight = 30;
    for (const Rect& area : {Rect{0, 0, 1920, 1080}, Rect{0, 140, 2880, 1600}, Rect{-1080, 0, 1080, 1920}})
        for (int n : {2, 3, 5, 9, 17, 30})
            for (int apps : {1, 2, 4, 7}) {
                const auto in = mixedWindows(n);
                std::vector<int> g;
                for (int i = 0; i < n; ++i) g.push_back(i * 5 % apps);  // the windows of an app are far apart on the desktop
                const auto out = layoutOverview(area, in, p, {}, g);
                checkGrouped(area, out, g, p);
                CHECK(out == layoutOverview(area, in, p, {}, g));
            }
}

TEST(layout_puts_two_windows_of_one_app_side_by_side) {
    LayoutParams p;
    p.labelHeight = 30;
    for (const Rect& area : {Rect{0, 0, 1920, 1080}, Rect{0, 140, 2880, 1600}, Rect{-1080, 0, 1080, 1920}})
        for (int n : {2, 4, 8, 17}) {
            std::vector<Rect> in;  // the two are one above the other or far apart on the desktop, other apps around
            for (int i = 0; i < n; ++i) in.push_back({double(i % 2) * 900, double(i / 2) * 130, 1200.0 - i % 3 * 300, 750.0 - i % 4 * 120});
            std::vector<int> g;
            for (int i = 0; i < n; ++i) g.push_back(i % ((n + 1) / 2));  // i and i + n/2 are one app
            const auto out = layoutOverview(area, in, p, {}, g);
            checkGrouped(area, out, g, p);
            for (std::size_t i = 0; i < in.size(); ++i)
                for (std::size_t j = i + 1; j < in.size(); ++j) {
                    if (g[i] != g[j]) continue;
                    CHECK_NEAR(out[i].cy(), out[j].cy(), 1e-6);
                    const double gap = std::max(out[j].x - out[i].right(), out[i].x - out[j].right());
                    CHECK(gap >= p.spacing - 1e-6 && gap < std::max(out[i].w, out[j].w));
                }
        }
}

TEST(layout_without_shared_apps_is_unchanged) {
    const auto in = mixedWindows(11);
    std::vector<int> g;
    for (int i = 0; i < 11; ++i) g.push_back(i);
    CHECK(layoutOverview({0, 0, 1920, 1080}, in, {}, {}, g) == layoutOverview({0, 0, 1920, 1080}, in, {}));
}

TEST(layout_new_window_goes_next_to_its_app) {
    LayoutParams p;
    p.labelHeight = 30;
    const Rect area{0, 0, 1920, 1080};
    auto in = mixedWindows(6);
    std::vector<int> g{0, 1, 2, 3, 4, 5};
    auto prev = layoutOverview(area, in, p, {}, g);
    in.push_back({100, 100, 400, 300});
    prev.push_back({});
    g.push_back(0);
    checkGrouped(area, layoutOverview(area, in, p, prev, g), g, p);
    p.arranged = true;  // the user's own arrangement is stronger
    const auto out = layoutOverview(area, in, p, prev, g);
    for (std::size_t i = 0; i < 6; ++i) CHECK(out[i] == prev[i]);
}

// ---------- Traffic lights ----------
TEST(traffic_lights_geometry_and_hit_test) {
    const Rect card{100, 100, 400, 300};
    for (double dpi : {1.0, 1.5, 2.0}) {
        const auto t = layoutTrafficLights(card, 6 * dpi, 24 * dpi, dpi, {});
        CHECK(!t.empty());
        for (int i = 0; i < 3; ++i) {
            CHECK_NEAR(t.circle[i].w, 12 * dpi, 1e-9);
            CHECK(t.hit[i].w >= 20 * dpi - 1e-9 && t.hit[i].h >= 20 * dpi - 1e-9);   // minimum target
            CHECK(t.circle[i].y >= card.bottom());                                   // below the card, never over it
            CHECK(t.zone.contains(t.circle[i].cx(), t.circle[i].cy()));
            CHECK(t.hitTest(t.circle[i].cx(), t.circle[i].cy()) == i);
            if (i) CHECK_NEAR(t.circle[i].cx() - t.circle[i - 1].cx(), 20 * dpi, 1e-9);
        }
        CHECK(!t.hit[0].intersects(t.hit[1]) && !t.hit[1].intersects(t.hit[2]));
        CHECK(t.hitTest(card.cx(), card.cy()) == -1);  // the card itself is not a button
        CHECK(t.circle[0].x >= card.x + 12 * dpi - 1e-9);
    }
}

TEST(traffic_lights_hidden_on_narrow_card_or_row) {
    CHECK(layoutTrafficLights({0, 0, 60, 100}, 6, 24, 1.0, {}).empty());
    CHECK(layoutTrafficLights({0, 0, 400, 100}, 6, 0, 1.0, {}).empty());
    CHECK(layoutTrafficLights({0, 0, 0, 0}, 6, 24, 1.0, {}).empty());
    CHECK(layoutTrafficLights({0, 0, 60, 100}, 6, 24, 1.0, {}).hitTest(10, 110) == -1);
}

TEST(traffic_lights_config) {
    AnimationConfig c;
    CHECK(c.trafficLights);
    CHECK(loadAnimationConfig(R"({"trafficLights": {"enabled": false, "diameter": 14, "spacing": 24}})", c).empty());
    CHECK(!c.trafficLights && c.trafficDiameter == 14 && c.trafficSpacing == 24);
    AnimationConfig d;
    CHECK(!loadAnimationConfig(R"({"trafficLights": {"diameter": 12, "spacing": 12}})", d).empty());  // circles would touch
    CHECK(!loadAnimationConfig(R"({"trafficLights": {"colour": 1}})", d).empty());
}

// ---------- Title bar classifier ----------
static TitleBarFacts edgeFacts() {  // values read from a real Edge window on Windows 11
    TitleBarFacts f;
    f.className = L"Chrome_WidgetWin_1"; f.exeName = L"msedge.exe";
    f.hasCaption = true; f.hasSysMenu = true; f.captionBoundsOk = true;
    return f;
}

TEST(classifier_edge_is_native_fallback) {
    const auto c = classifyTitleBar(edgeFacts());
    CHECK(c.kind == TitleBarKind::Edge);
    CHECK(c.mode == IntegrationMode::NativeFallback);
}

TEST(classifier_uses_window_properties_not_only_process_name) {
    auto f = edgeFacts();
    f.exeName = L"chrome.exe";
    CHECK(classifyTitleBar(f).kind == TitleBarKind::Chromium);
    f = edgeFacts(); f.className = L"SomethingElse";  // msedge.exe but not a browser frame
    CHECK(classifyTitleBar(f).kind == TitleBarKind::Win32Standard);
    f = edgeFacts(); f.hasSysMenu = false; f.className = L"X";
    CHECK(classifyTitleBar(f).kind == TitleBarKind::Unsupported);
}

TEST(classifier_fullscreen_borderless_hidden_never_integrated) {
    auto f = edgeFacts(); f.hasCaption = false; f.coversMonitor = true;
    CHECK(classifyTitleBar(f).kind == TitleBarKind::Fullscreen);
    f.coversMonitor = false;
    CHECK(classifyTitleBar(f).kind == TitleBarKind::Borderless);
    f = edgeFacts(); f.cloaked = true;
    CHECK(classifyTitleBar(f).kind == TitleBarKind::Unsupported);
    f = edgeFacts(); f.visible = false;
    CHECK(classifyTitleBar(f).mode == IntegrationMode::NativeFallback);
}

TEST(traffic_lights_centered_in_strip) {
    for (double dpi : {1.0, 2.0}) {
        const Rect strip{0, 0, 146 * dpi, 30 * dpi};
        const auto t = layoutTrafficLightsIn(strip, dpi, {});
        CHECK(!t.empty());
        for (int i = 0; i < 3; ++i) {
            CHECK(t.circle[i].x >= 0 && t.circle[i].right() <= strip.w && t.circle[i].y >= 0 && t.circle[i].bottom() <= strip.h);
            CHECK(t.hit[i].y >= 0 && t.hit[i].bottom() <= strip.h + 1e-9);
            CHECK(t.hitTest(t.circle[i].cx(), t.circle[i].cy()) == i);
        }
        CHECK_NEAR((t.circle[0].x + t.circle[2].right()) / 2, strip.w / 2, 1e-9);   // centered
        CHECK_NEAR(t.circle[1].cx() - t.circle[0].cx(), 20 * dpi, 1e-9);
    }
    CHECK(layoutTrafficLightsIn({0, 0, 30, 30}, 1.0, {}).empty());
}

TEST(edge_poc_config_defaults_off) {
    AnimationConfig c;
    CHECK(!c.edgePocEnabled);
    CHECK(loadAnimationConfig(R"({"globalTrafficLights": {"experimentalOverlay": {"enabled": true, "titleContains": "X1"}}})", c).empty());
    CHECK(c.edgePocEnabled && c.edgePocTitle == "X1");
    AnimationConfig d;
    CHECK(loadAnimationConfig(R"({"globalTrafficLights": {"experimentalOverlay": {"enabled": true}}})", d).empty());
    CHECK(d.edgePocEnabled && d.edgePocTitle.empty());  // no title filter: every Edge window
    CHECK(!loadAnimationConfig(R"({"globalTrafficLights": {"experimentalOverlay": {"all": true}}})", d).empty());
}

// ---------- Title bar profiles (which apps get traffic lights) ----------
static TitleBarFacts facts(const wchar_t* cls, const wchar_t* exe) {
    TitleBarFacts f;
    f.className = cls; f.exeName = exe;
    f.hasCaption = f.hasSysMenu = f.captionBoundsOk = true;
    return f;
}

TEST(profile_verified_apps_only) {
    const std::vector<std::wstring> none;
    auto edge = stripProfileFor(facts(L"Chrome_WidgetWin_1", L"msedge.exe"), none, none);
    CHECK(edge.coverable && edge.heightLogical == 40.0);            // measured: Edge draws 40 px buttons
    CHECK(stripProfileFor(facts(L"Chrome_WidgetWin_1", L"Chrome.EXE"), none, none).heightLogical == 40.0);
    auto explorer = stripProfileFor(facts(L"CabinetWClass", L"explorer.exe"), none, none);
    CHECK(explorer.coverable && explorer.heightLogical == 0.0);     // Windows-drawn: DWM bounds are exact
    CHECK(stripProfileFor(facts(L"Notepad", L"notepad.exe"), none, none).coverable);
    CHECK(!stripProfileFor(facts(L"SomeClass", L"unknown.exe"), none, none).coverable);
    CHECK(!stripProfileFor(facts(L"Chrome_WidgetWin_1", L"code.exe"), none, none).coverable);  // Electron: not measured
}

TEST(profile_conditions_and_config_lists) {
    const std::vector<std::wstring> none;
    auto f = facts(L"CabinetWClass", L"explorer.exe");
    f.captionBoundsOk = false;  // VS Code and UWP windows: Windows reports no buttons
    CHECK(!stripProfileFor(f, none, none).coverable);
    f = facts(L"CabinetWClass", L"explorer.exe"); f.hasSysMenu = false;
    CHECK(!stripProfileFor(f, none, none).coverable);
    f = facts(L"CabinetWClass", L"explorer.exe"); f.cloaked = true;
    CHECK(!stripProfileFor(f, none, none).coverable);
    // opt-in list works for Windows-drawn frames only, case-insensitively; exclusion always wins
    CHECK(stripProfileFor(facts(L"MSPaintApp", L"mspaint.exe"), {L"MSPaint.exe"}, none).coverable);
    CHECK(!stripProfileFor(facts(L"Chrome_WidgetWin_1", L"slack.exe"), {L"slack.exe"}, none).coverable);
    CHECK(!stripProfileFor(facts(L"CabinetWClass", L"explorer.exe"), none, {L"Explorer.exe"}).coverable);
}

TEST(profile_config_lists) {
    AnimationConfig c;
    CHECK(loadAnimationConfig(R"({"globalTrafficLights":{"experimentalOverlay":{"extraApps":["mspaint.exe"],"excludeApps":["notepad.exe","x.exe"]}}})", c).empty());
    CHECK(c.edgePocExtraApps.size() == 1 && c.edgePocExcludeApps.size() == 2);
    AnimationConfig d;
    CHECK(!loadAnimationConfig(R"({"globalTrafficLights":{"experimentalOverlay":{"extraApps":"mspaint.exe"}}})", d).empty());
    CHECK(!loadAnimationConfig(R"({"globalTrafficLights":{"experimentalOverlay":{"excludeApps":[1]}}})", d).empty());
    CHECK(d.edgePocExtraApps.empty());  // a rejected file leaves the defaults
}

// ---------- Compatibility engine and application registry ----------
static TitleBarFacts gfacts(const wchar_t* cls, const wchar_t* exe, bool sysmenu = true) {
    TitleBarFacts f;
    f.className = cls; f.exeName = exe;
    f.hasCaption = true; f.hasSysMenu = sysmenu; f.captionBoundsOk = true;
    return f;
}

TEST(engine_verified_profile_wins) {
    Probe p;  // nothing found at all: a measured profile still applies
    const auto a = assess(gfacts(L"CASCADIA_HOSTING_WINDOW_CLASS", L"WindowsTerminal.exe"), p);
    CHECK(a.verdict == Verdict::Supported && a.source == StripSource::Verified && a.heightLogical == 40.0);   // measured 46x40
    CHECK(assess(gfacts(L"CabinetWClass", L"explorer.exe"), p).source == StripSource::Verified);
}

TEST(engine_combines_sources_for_unknown_apps) {
    TitleBarFacts f = gfacts(L"SomeFramework", L"unknown.exe");
    Probe p; p.dwm = {true, 146, 30}; p.hit = {true, 140, 21};          // classic hit-test inside the DWM bounds (mc_testwin)
    auto a = assess(f, p);
    CHECK(a.verdict == Verdict::Supported && a.source == StripSource::Combined && a.heightLogical == 0.0);
    p.hit = {true, 143, 40};                                             // app draws taller buttons than the bounds say
    a = assess(f, p);
    CHECK(a.verdict == Verdict::Supported && a.heightLogical == 40.0);
    p.dwm = {};                                                          // VS Code / UWP: Windows reports no bounds
    a = assess(f, p);
    CHECK(a.verdict == Verdict::Supported && a.source == StripSource::HitTest && a.useHit && a.hitHeight == 40.0);
    p.hit = {}; p.dwm = {true, 146, 30};                                 // only DWM bounds: covered but Partial
    a = assess(f, p);
    CHECK(a.verdict == Verdict::Partial && a.source == StripSource::DwmBounds && a.covers());
    p.dwm = {};
    CHECK(assess(f, p).verdict == Verdict::Unsupported && !assess(f, p).covers());
}

TEST(engine_hard_exclusions) {
    Probe p; p.dwm = {true, 146, 30}; p.hit = {true, 140, 30};
    CHECK(assess(gfacts(L"Windows.UI.Core.CoreWindow", L"SearchHost.exe"), p).verdict == Verdict::Excluded);
    TitleBarFacts f = gfacts(L"X", L"app.exe"); f.hasCaption = false;    // fullscreen / borderless game window
    CHECK(assess(f, p).verdict == Verdict::Unsupported);
    f = gfacts(L"X", L"app.exe"); f.cloaked = true;
    CHECK(!assess(f, p).covers());
    CHECK(assess(gfacts(L"X", L""), p).verdict == Verdict::Unsupported);
}

TEST(registry_priority_window_over_app_over_default) {
    RegistryData d;
    d.apps[L"app.exe"].enabled = false;
    d.windows.push_back({L"app.exe", L"Dialog", L"", true});
    CHECK(!resolvePolicy(d, L"APP.EXE", L"Main", L"x").enabled.value());       // application setting
    CHECK(resolvePolicy(d, L"app.exe", L"Dialog", L"x").enabled.value());      // window rule wins
    CHECK(!resolvePolicy(d, L"other.exe", L"Main", L"x").enabled.has_value()); // global default: no opinion
    d.windows.push_back({L"app.exe", L"", L"secret", false});
    CHECK(resolvePolicy(d, L"app.exe", L"Dialog", L"my secret").enabled.value());  // first matching rule wins
    CHECK(!resolvePolicy(d, L"app.exe", L"Main", L"my secret").enabled.value());   // second rule matches by title
}

TEST(registry_decision_by_mode) {
    Assessment verified; verified.verdict = Verdict::Supported; verified.source = StripSource::Verified;
    Assessment detected; detected.verdict = Verdict::Supported; detected.source = StripSource::HitTest;
    Assessment partial; partial.verdict = Verdict::Partial; partial.source = StripSource::DwmBounds;
    Assessment none;
    Policy def, off, on;
    off.enabled = false; on.enabled = true;
    CHECK(decide(verified, def, CoverMode::AllCompatible).cover && decide(detected, def, CoverMode::AllCompatible).cover && decide(partial, def, CoverMode::AllCompatible).cover);
    CHECK(!decide(none, def, CoverMode::AllCompatible).cover);                 // unsupported: native buttons stay
    CHECK(!decide(none, on, CoverMode::AllCompatible).cover);                  // opting in never forces an unsupported window
    CHECK(!decide(verified, off, CoverMode::AllCompatible).cover);             // excluded by the user
    CHECK(decide(verified, def, CoverMode::VerifiedOnly).cover);
    CHECK(!decide(detected, def, CoverMode::VerifiedOnly).cover && !decide(partial, def, CoverMode::VerifiedOnly).cover);
    CHECK(decide(partial, on, CoverMode::VerifiedOnly).cover);                 // explicit opt-in
}

TEST(registry_json_roundtrip_and_errors) {
    RegistryData d;
    d.mode = CoverMode::VerifiedOnly;
    d.apps[L"code.exe"].enabled = false;
    d.apps[L"x.exe"].heightLogical = 36;
    d.windows.push_back({L"app.exe", L"Cls", L"ti\"tle \u00e9", false});
    const std::string text = toJson(d);
    auto parsed = json::parse(text);
    CHECK(parsed.value.has_value());
    RegistryData back; std::vector<std::string> errs;
    parseRegistry(*parsed.value, "r", back, errs);
    CHECK(errs.empty());
    CHECK(back.mode == CoverMode::VerifiedOnly && back.apps.size() == 2 && back.windows.size() == 1);
    CHECK(back.apps[L"code.exe"].enabled.value() == false && back.apps[L"x.exe"].heightLogical.value() == 36);
    CHECK(back.windows[0] == d.windows[0]);
    for (const char* bad : {R"({"mode":"x"})", R"({"apps":{"a.exe":{"enabled":1}}})", R"({"apps":{"a.exe":{"height":500}}})",
                            R"({"windows":[{"class":"c"}]})", R"({"windows":{"exe":"a"}})", R"({"zzz":1})"}) {
        RegistryData r; std::vector<std::string> e;
        auto pr = json::parse(bad);
        CHECK(pr.value.has_value());
        parseRegistry(*pr.value, "r", r, e);
        CHECK(!e.empty());
    }
}

TEST(registry_config_keys) {
    AnimationConfig c;
    CHECK(loadAnimationConfig(R"({"globalTrafficLights":{"experimentalOverlay":{"enabled":true,"mode":"verifiedOnly","apps":{"Code.EXE":{"enabled":false}}}}})", c).empty());
    CHECK(c.edgePocRegistry.mode == CoverMode::VerifiedOnly && c.edgePocRegistry.apps.count(L"code.exe") == 1);   // names are case-insensitive
    AnimationConfig d;
    CHECK(!loadAnimationConfig(R"({"globalTrafficLights":{"experimentalOverlay":{"apps":{"a.exe":{"nope":1}}}}})", d).empty());
}

TEST(registry_toggle_semantics) {
    RegistryData d;
    setAppOn(d, L"A.exe", false, true);                         // turn off an app that is covered by default
    CHECK(isExcludedApp(d, L"a.exe") && !isCustomApp(d, L"a.exe"));
    setAppOn(d, L"a.exe", true, true);                          // back on: the default already covers, so the entry disappears
    CHECK(d.apps.empty());
    setAppOn(d, L"b.exe", true, false);                         // an app the default would not cover: explicit opt-in
    CHECK(isCustomApp(d, L"B.EXE"));
    d.apps[L"b.exe"].heightLogical = 36;
    setAppOn(d, L"b.exe", false, false);
    setAppOn(d, L"b.exe", true, true);                          // the custom height survives the on/off cycle
    CHECK(d.apps.count(L"b.exe") == 1 && d.apps[L"b.exe"].heightLogical.value() == 36 && !d.apps[L"b.exe"].enabled);
    resetApp(d, L"B.exe");
    CHECK(d.apps.empty());
}

TEST(registry_feature_flag_roundtrip) {
    RegistryData d;
    d.featureEnabled = true;
    auto parsed = json::parse(toJson(d));
    CHECK(parsed.value.has_value());
    RegistryData back; std::vector<std::string> errs;
    parseRegistry(*parsed.value, "r", back, errs);
    CHECK(errs.empty() && back.featureEnabled.has_value() && *back.featureEnabled);
    RegistryData none; auto p2 = json::parse(toJson(none));
    parseRegistry(*p2.value, "r", none, errs);
    CHECK(!none.featureEnabled.has_value());                    // unset stays unset: the config file decides
}

TEST(registry_listed_apps_mode) {
    Assessment detected; detected.verdict = Verdict::Supported; detected.source = StripSource::HitTest;
    Assessment none;
    Policy def, on; on.enabled = true;
    CHECK(RegistryData{}.mode == CoverMode::ListedApps);                                       // the default
    CHECK(isListedApp(L"Code.exe") && isListedApp(L"Docker Desktop.exe") && isListedApp(L"MICROSOFT.MEDIA.PLAYER.EXE"));
    CHECK(!isListedApp(L"slack.exe"));
    CHECK(decide(detected, def, CoverMode::ListedApps, true).cover);                          // listed and compatible
    CHECK(!decide(detected, def, CoverMode::ListedApps, false).cover);                        // compatible but not listed
    CHECK(decide(detected, on, CoverMode::ListedApps, false).cover);                          // added by the user
    CHECK(!decide(none, def, CoverMode::ListedApps, true).cover);                             // listed but unsupported: native stays
    AnimationConfig c;
    CHECK(loadAnimationConfig(R"({"globalTrafficLights":{"experimentalOverlay":{"mode":"listedApps"}}})", c).empty());
    CHECK(c.edgePocRegistry.mode == CoverMode::ListedApps);
}

TEST(profile_fixed_strips_for_apps_that_report_nothing) {
    TitleBarFacts f;
    f.className = L"Chrome_WidgetWin_1"; f.exeName = L"Zalo.exe"; f.hasCaption = true;  // no WS_SYSMENU, no caption bounds
    auto p = stripProfileFor(f, {}, {});
    CHECK(p.coverable && p.fixedStrip && p.leftFromRight == 157 && p.heightLogical == 24);
    Probe none;
    const auto a = assess(f, none);
    CHECK(a.verdict == Verdict::Supported && a.source == StripSource::Verified && a.useFixed && a.fixedLeftFromRight == 157);
    f.exeName = L"Docker Desktop.exe";
    CHECK(stripProfileFor(f, {}, {}).fixedStrip && stripProfileFor(f, {}, {}).rightGap == 10);
    f.className = L"Other";                                            // same exe, another window class: no profile
    CHECK(!stripProfileFor(f, {}, {}).coverable);
    f.className = L"Chrome_WidgetWin_1"; f.exeName = L"discord.exe";
    CHECK(stripProfileFor(f, {}, {}).fixedStrip && stripProfileFor(f, {}, {}).leftFromRight == 106);
    f.exeName = L"warp.exe"; f.className = L"Window Class";
    CHECK(stripProfileFor(f, {}, {}).heightLogical == 35);
    f.exeName = L"ms-teams.exe"; f.className = L"TeamsWebView";   // measured: the DWM bounds run into the avatar
    CHECK(stripProfileFor(f, {}, {}).fixedStrip && stripProfileFor(f, {}, {}).leftFromRight == 132 && stripProfileFor(f, {}, {}).heightLogical == 46);
}

TEST(profile_captionless_app_wps) {
    TitleBarFacts f;
    f.className = L"OpusApp"; f.exeName = L"wps.exe"; f.hasCaption = false; f.hasSysMenu = true;  // own frame, no WS_CAPTION
    const auto p = stripProfileFor(f, {}, {});
    CHECK(p.coverable && p.fixedStrip && p.captionless && p.leftFromRight == 120 && p.rightGap == 0 && p.heightLogical == 40);
    Probe none;
    const auto a = assess(f, none);
    CHECK(a.verdict == Verdict::Supported && a.useFixed && a.captionless);
    f.coversMonitor = true;                                   // full screen: its title bar is gone
    CHECK(!stripProfileFor(f, {}, {}).coverable && !assess(f, none).covers());
    f.coversMonitor = false; f.hasSysMenu = false;            // no system menu: not the document window
    CHECK(!assess(f, none).covers());
    f.hasSysMenu = true; f.className = L"OtherClass";         // other WPS windows (dialogs, popups): untouched
    CHECK(!assess(f, none).covers());
    f.className = L"Chrome_WidgetWin_1"; f.exeName = L"zalo.exe"; f.hasCaption = false;  // the exemption is per profile
    CHECK(!assess(f, none).covers());
    CHECK(isListedApp(L"WPS.exe"));
}

// ---------- Window tiling ----------

TEST(tile_halves_and_quarters_share_edges_for_odd_sizes) {
    const Rect work{-1921, 7, 1919, 1033};  // odd sizes, a monitor left of the primary one
    const Rect L = layoutRect(TileLayout::LeftHalf, work), R = layoutRect(TileLayout::RightHalf, work);
    CHECK(L.x == work.x && R.right() == work.right() && L.right() == R.x && L.h == work.h);
    const Rect T = layoutRect(TileLayout::TopHalf, work), B = layoutRect(TileLayout::BottomHalf, work);
    CHECK(T.y == work.y && B.bottom() == work.bottom() && T.bottom() == B.y);
    const Rect tl = layoutRect(TileLayout::TopLeft, work), tr = layoutRect(TileLayout::TopRight, work);
    const Rect bl = layoutRect(TileLayout::BottomLeft, work), br = layoutRect(TileLayout::BottomRight, work);
    CHECK(tl.right() == tr.x && bl.right() == br.x && tl.bottom() == bl.y && tr.bottom() == br.y);
    CHECK(tl.w + tr.w == work.w && tl.h + bl.h == work.h);
    CHECK(layoutRect(TileLayout::Full, work) == work);
    CHECK(tl.x == work.x && tl.y == work.y && br.right() == work.right() && br.bottom() == work.bottom());
}

TEST(tile_layout_scales_with_the_work_area_not_a_fixed_resolution) {
    for (double w : {1280.0, 1920.0, 3440.0, 3841.0}) {
        const Rect work{0, 0, w, 1000};
        CHECK(layoutRect(TileLayout::LeftHalf, work).w + layoutRect(TileLayout::RightHalf, work).w == w);
    }
    CHECK(std::string(tileLayoutName(TileLayout::TopLeft)) == "Top Left");
}

TEST(tile_outer_rect_adds_the_invisible_border_and_scales_with_dpi) {
    const FrameInsets in{7, 0, 7, 7};  // typical Windows 11 frame at 100%
    const Rect v{0, 0, 960, 1040};
    const Rect o = outerRect(v, in);
    CHECK(o.x == -7 && o.y == 0 && o.w == 974 && o.h == 1047);
    const FrameInsets s = scaleInsets(in, 1.5);  // moving to a 150% monitor
    CHECK(s.left == 11 && s.top == 0 && s.bottom == 11);
}

TEST(tile_fit_keeps_a_window_with_its_own_size_inside_the_work_area) {
    const Rect work{0, 0, 1920, 1040}, want{960, 0, 960, 1040};
    const Rect big = fitWithin(want, 1100, 1040, work);   // min size wider than the tile: stays on screen
    CHECK(big.right() <= work.right() && big.x == 820);
    const Rect edge = fitWithin(want, 1300, 1040, work);  // would overflow on the right: pushed back
    CHECK(edge.right() == work.right());
    const Rect small = fitWithin(want, 600, 400, work);   // max size smaller than the tile: centred in it
    CHECK(small.x == 1140 && small.y == 320);
    const Rect near{961, 1, 959, 1041}, far{963, 0, 960, 1040};
    CHECK(sameRect(want, near, 1) && !sameRect(want, far, 2));
}

TEST(tile_clamp_keeps_the_invisible_border_on_its_own_monitor) {
    const Rect mon{0, 0, 1920, 1080}, outer{-7, 24, 974, 535};   // a border pixel strip reaches the monitor on the left
    const Rect c = clampInside(outer, mon);
    CHECK(c.x == 0 && c.y == 24 && c.right() == 967 && c.bottom() == 559);
    const Rect inside{100, 100, 500, 400};
    CHECK(clampInside(inside, mon) == inside);
    CHECK(clampInside({3000, 0, 100, 100}, mon).empty());
}

TEST(tile_menu_geometry_hit_test_and_placement) {
    for (double dpi : {1.0, 1.5, 2.0}) {
        const TileMenuGeometry g = layoutTileMenu(dpi);
        for (int i = 0; i < kTileLayoutCount; ++i) {
            const Rect& t = g.tile[i];
            CHECK(t.x >= 0 && t.y >= 0 && t.right() <= g.panel.w && t.bottom() <= g.panel.h);
            CHECK(tileMenuHit(g, t.cx(), t.cy()) == i);
            for (int j = i + 1; j < kTileLayoutCount; ++j) CHECK(!t.intersects(g.tile[j]));
        }
        CHECK(tileMenuHit(g, -1, -1) == -1);
    }
    const TileMenuGeometry g = layoutTileMenu(1.0);
    const Rect work{0, 0, 1920, 1040}, strip{1700, 0, 146, 40}, dot{1815, 14, 12, 12};
    const Rect a1{dot.x, strip.y, dot.w, strip.h}, a2{1900, 0, 12, 40}, a3{500, 1000, 12, 40};
    const Rect below = placeTileMenu(g.panel, a1, work, 4);
    CHECK(below.y == 44 && below.right() <= work.right() && below.x >= 0);  // under the strip, the strip stays free
    const Rect nearEdge = placeTileMenu(g.panel, a2, work, 4);
    CHECK(nearEdge.right() == work.right());                                // not cut by the screen edge
    const Rect low = placeTileMenu(g.panel, a3, work, 4);
    CHECK(low.bottom() <= work.bottom() && low.bottom() <= 1000 - 4 + 0.5);  // no room below: above the strip
}

TEST(registry_animations_switch_round_trips) {
    RegistryData d;
    std::vector<std::string> errs;
    auto v = json::parse("{\"animations\": false}");
    CHECK(v.value.has_value());
    parseRegistry(*v.value, "apps", d, errs);
    CHECK(errs.empty() && d.animations && !*d.animations);
    CHECK(toJson(d).find("\"animations\": false") != std::string::npos);
    RegistryData d2;
    CHECK(!d2.animations);  // unset = animations on
}

TEST(registry_per_app_side_and_native_buttons) {
    RegistryData d;
    std::vector<std::string> errs;
    auto v = json::parse(R"({"side": "left", "apps": {"Explorer.exe": {"side": "right"}, "code.exe": {"nativeButtons": false, "height": 35}}})");
    CHECK(v.value.has_value());
    parseRegistry(*v.value, "apps", d, errs);
    CHECK(errs.empty());
    const Policy pe = resolvePolicy(d, L"explorer.exe", L"CabinetWClass", L"Home");
    CHECK(pe.side == std::optional<ButtonSide>(ButtonSide::Right) && !pe.nativeButtons);          // app setting beats the global "left"
    const Policy pc = resolvePolicy(d, L"Code.exe", L"Chrome_WidgetWin_1", L"x");
    CHECK(pc.nativeButtons && !*pc.nativeButtons && pc.heightLogical && *pc.heightLogical == 35 && !pc.side);
    CHECK(!resolvePolicy(d, L"notepad.exe", L"Notepad", L"").side);  // unset: the global side decides

    RegistryData back;  // what the tray writes to apps.json keeps the new keys
    auto j = json::parse(toJson(d));
    CHECK(j.value.has_value());
    parseRegistry(*j.value, "apps", back, errs);
    CHECK(errs.empty() && back.apps.at(L"explorer.exe").side == std::optional<ButtonSide>(ButtonSide::Right));
    CHECK(back.apps.at(L"code.exe").nativeButtons == std::optional<bool>(false));

    setAppOn(d, L"explorer.exe", true, true);  // "turn back on": must not forget the side
    CHECK(d.apps.count(L"explorer.exe") == 1);

    for (const char* bad : {R"({"apps": {"a.exe": {"side": "bottom"}}})", R"({"apps": {"a.exe": {"nativeButtons": "no"}}})"}) {
        RegistryData b;
        std::vector<std::string> e;
        parseRegistry(*json::parse(bad).value, "apps", b, e);
        CHECK(e.size() == 1 && b.apps.empty());
    }
}

TEST(card_close_button_on_the_top_left_corner) {
    const Rect card{100, 200, 400, 300};
    const Rect b = cardCloseButton(card, 1.25);
    CHECK(b.w == std::round(28 * 1.25) && b.h == b.w);
    CHECK(b.contains(card.x + 1, card.y + 1));                  // covers the corner
    CHECK_NEAR(b.cx() - card.x, b.w * 0.25, 1e-9);              // center inside the card
    CHECK(b.x > card.x - b.w / 2 && b.y > card.y - b.h / 2);    // never more than half outside
    CHECK(cardCloseButton({}, 1.0).empty());
}

TEST(traffic_lights_scaled_to_a_narrow_corner) {
    const TrafficLightsStyle full = styleForWidth(76);
    CHECK(full.diameter == 12 && full.spacing == 20 && full.inset == 12);
    CHECK(styleForWidth(120).diameter == 12);                       // wider: never larger than the standard
    const TrafficLightsStyle s = styleForWidth(33);
    CHECK_NEAR(s.diameter / s.spacing, 12.0 / 20.0, 1e-9);           // macOS proportions
    CHECK_NEAR(2 * s.inset + 2 * s.spacing + s.diameter, 33, 1e-9);  // exactly the given width
    CHECK(s.minHit <= s.spacing);                                     // hit targets do not overlap
    const TrafficLights tl = layoutTrafficLightsIn({0, 0, 33 * 1.25, 40}, 1.25, s);  // what the overlay does at 120 DPI
    CHECK(!tl.empty());
    CHECK(tl.circle[0].x >= 0 && tl.circle[2].right() <= 33 * 1.25 + 1e-9);
    CHECK(tl.hit[0].right() <= tl.hit[1].x + 1e-9 && tl.hit[1].right() <= tl.hit[2].x + 1e-9);  // touching at most

    RegistryData d;
    std::vector<std::string> errs;
    parseRegistry(*json::parse(R"({"apps": {"chrome.exe": {"side": "left", "dotsWidth": 33}}})").value, "apps", d, errs);
    CHECK(errs.empty() && resolvePolicy(d, L"chrome.exe", L"Chrome_WidgetWin_1", L"").dotsWidth == std::optional<double>(33));
    CHECK(toJson(d).find("\"dotsWidth\": 33") != std::string::npos);
    RegistryData wide;
    parseRegistry(*json::parse(R"({"apps": {"browser.exe": {"dotsWidth": 102}}})").value, "apps", wide, errs);
    CHECK(errs.empty() && wide.apps.at(L"browser.exe").dotsWidth == std::optional<double>(102));  // wider than the dots: cover
    RegistryData bad;
    parseRegistry(*json::parse(R"({"apps": {"chrome.exe": {"dotsWidth": 10}}})").value, "apps", bad, errs);
    CHECK(errs.size() == 1 && bad.apps.empty());
    parseRegistry(*json::parse(R"({"apps": {"chrome.exe": {"dotsWidth": 200}}})").value, "apps", bad, errs);
    CHECK(errs.size() == 2 && bad.apps.empty());
}

TEST(registry_side_round_trips_and_rejects_bad_values) {
    for (const char* side : {"left", "right", "top"}) {
        RegistryData d;
        std::vector<std::string> errs;
        auto v = json::parse(std::string("{\"side\": \"") + side + "\"}");
        CHECK(v.value.has_value());
        parseRegistry(*v.value, "apps", d, errs);
        CHECK(errs.empty() && d.side && *d.side == (side[0] == 'l' ? ButtonSide::Left : side[0] == 't' ? ButtonSide::Top : ButtonSide::Right));
        CHECK(toJson(d).find(std::string("\"side\": \"") + side + "\"") != std::string::npos);
    }
    RegistryData bad;
    std::vector<std::string> errs;
    auto v = json::parse("{\"side\": \"bottom\"}");
    parseRegistry(*v.value, "apps", bad, errs);
    CHECK(errs.size() == 1 && !bad.side);  // invalid value: error, setting stays unset (= right)
    RegistryData unset;
    CHECK(toJson(unset).find("\"side\"") == std::string::npos);
}

// ---------- Window filter ----------
static WindowFacts normal() {
    WindowFacts f;
    f.visible = true; f.width = 800; f.height = 600; f.className = L"Notepad"; f.title = L"x";
    return f;
}

TEST(filter_rules) {
    WindowFilterRules r;
    CHECK(includeWindow(normal(), r));
    auto f = normal(); f.visible = false; CHECK(!includeWindow(f, r));
    f = normal(); f.cloaked = true; CHECK(!includeWindow(f, r));
    f = normal(); f.ownProcess = true; CHECK(!includeWindow(f, r));
    f = normal(); f.onCurrentDesktop = false; CHECK(!includeWindow(f, r));
    f = normal(); f.toolWindow = true; CHECK(!includeWindow(f, r));
    f.appWindow = true; CHECK(includeWindow(f, r));
    f = normal(); f.hasOwner = true; CHECK(!includeWindow(f, r));
    f.appWindow = true; CHECK(includeWindow(f, r));
    f = normal(); f.noActivate = true; CHECK(!includeWindow(f, r));
    f = normal(); f.width = 10; CHECK(!includeWindow(f, r));
    f = normal(); f.title.clear(); CHECK(!includeWindow(f, r));
    f = normal(); f.className = L"Progman"; CHECK(!includeWindow(f, r));
    r.allowClasses = {L"MCBenchWindow"};
    CHECK(!includeWindow(normal(), r));
    f = normal(); f.className = L"MCBenchWindow"; CHECK(includeWindow(f, r));
}

// ---------- Config ----------
TEST(config_validation) {
    AnimationConfig c;
    CHECK(validate(c).empty());
    c.dimOpacity = 1.5; c.entranceSpring.stiffness = -1; c.staggerStep = std::nan("");
    CHECK(validate(c).size() == 3);
    AnimationConfig d;
    d.dimInEasing = {1.5, 0, 0.5, 1};  // x outside [0,1]
    CHECK(validate(d).size() == 1);
}

// ---------- Phase 2: general spring ----------
TEST(spring_general_from_to_velocity) {
    for (double z : {0.3, 1.0, 1.8}) {
        Spring s({250, z, 1, 0}, 40.0, -10.0, 300.0, 0.25);
        CHECK_NEAR(s.value(0), 40.0, 1e-9);
        CHECK_NEAR(s.velocity(0), 300.0, 1e-6);
        const double T = s.settleTime();
        for (double t = T; t < T + 1.0; t += 0.005) {
            CHECK(std::abs(s.value(t) + 10.0) < 0.25);
            CHECK(std::abs(s.velocity(t)) < 2.5);
        }
    }
    Spring still({300, 0.8, 1, 0}, 5.0, 5.0, 0.0, 0.1);  // already there
    CHECK_NEAR(still.settleTime(), 0.0, 1e-12);
}

TEST(spring_settle_time_envelope_is_tight) {
    // Envelope bound refined by a 1 ms backward scan: within 1 ms of a 0.1 ms brute-force scan.
    for (double z : {0.2, 0.5, 0.86, 1.0, 1.3, 2.5}) {
        for (double v0 : {0.0, 4.0, -6.0}) {
            Spring s({260, z, 1, 0}, 0.0, 1.0, v0, 1e-3);
            double last = 0;
            for (double t = 0; t < 20; t += 1e-4)
                if (std::abs(s.value(t) - 1) >= 1e-3 || std::abs(s.velocity(t)) >= 1e-2) last = t;
            CHECK(s.settleTime() >= last - 1e-3);
            CHECK(s.settleTime() <= last + 2e-3);
        }
    }
}

// ---------- AnimatedValue ----------
TEST(animated_value_retarget_preserves_velocity) {
    AnimatedValue a(0.0);
    SpringParams p{300, 0.85, 1, 0};
    a.springTo(100.0, 1.0, p, 0.25);
    const double tr = 1.08;
    const double vBefore = a.velocity(tr), xBefore = a.value(tr);
    CHECK(vBefore > 100.0);
    a.springTo(0.0, tr, p, 0.25);  // interrupt: reverse direction
    CHECK_NEAR(a.value(tr), xBefore, 1e-9);
    CHECK_NEAR(a.velocity(tr + 1e-9), vBefore, 1e-3);  // no velocity jump
    CHECK(a.value(tr + 0.01) > xBefore);                // keeps moving forward briefly before turning
    CHECK(a.settled(tr + 5.0));
    CHECK_NEAR(a.value(tr + 5.0), 0.0, 1e-12);
}

TEST(animated_value_timed_delay_and_jump) {
    AnimatedValue a(10.0);
    a.easeTo(20.0, 0.0, 0.5, easing::linear, 0.1);
    CHECK_NEAR(a.value(0.05), 10.0, 1e-12);  // delay holds the start value
    CHECK_NEAR(a.value(0.35), 15.0, 1e-6);
    CHECK_NEAR(a.velocity(0.35), 20.0, 1e-3);
    CHECK(!a.settled(0.55));
    CHECK(a.settled(0.6));
    CHECK_NEAR(a.target(), 20.0, 1e-12);

    a.jump(0.4, 3.0);  // gesture release: position and velocity
    CHECK_NEAR(a.value(9.0), 0.4, 1e-12);
    a.springTo(1.0, 9.0, {300, 0.9, 1, 0}, 1e-3);
    CHECK_NEAR(a.velocity(9.0 + 1e-9), 3.0, 1e-3);
}

TEST(animated_value_initial_velocity_param) {
    AnimatedValue a(0.0);
    a.springTo(50.0, 0.0, {300, 0.9, 1, 2.0}, 0.25);  // 2 x distance per second
    CHECK_NEAR(a.velocity(1e-9), 100.0, 1e-3);
}

// ---------- Gesture ----------
TEST(gesture_velocity_and_release) {
    GestureTracker g;
    g.begin(0.0, 0.0);
    for (int i = 1; i <= 48; ++i) g.update(i / 240.0, 2.0 * i / 240.0);  // 2 progress/s at 240 Hz
    CHECK_NEAR(g.velocity(), 2.0, 1e-6);
    auto r = g.release(0.15);
    CHECK_NEAR(r.from, 0.4, 1e-9);
    CHECK_NEAR(r.target, 1.0, 1e-12);  // 0.4 + 2 * 0.15 = 0.7 -> commit

    GestureTracker back;
    back.begin(0.0, 0.7);
    for (int i = 1; i <= 24; ++i) back.update(i / 240.0, 0.7 - 4.0 * i / 240.0);  // flick back
    CHECK(back.release(0.15).target == 0.0);                                   // 0.3 - 0.6 < 0.5

    GestureTracker slow;
    slow.begin(0.0, 0.55);
    slow.update(0.5, 0.55);  // held still
    CHECK_NEAR(slow.velocity(), 0.0, 1e-12);
    CHECK(slow.release().target == 1.0);
}

TEST(gesture_that_catches_a_transition) {
    auto release = [](double start, double end, double heading) {
        GestureTracker g;
        g.begin(0, start);
        for (int i = 1; i <= 12; ++i) g.update(i * 0.02, i < 5 ? start + (end - start) * i / 5 : end);  // then holds still
        return g.release(0.15, heading).target;
    };
    CHECK(release(0.9, 0.95, 0.0) == 0.0);  // just started opening: a touch does not close it
    CHECK(release(0.9, 1.1, 0.0) == 0.0);   // one wheel notch, or the rest of a scroll in another app
    CHECK(release(0.4, 1.0, 0.0) == 1.0);
    CHECK(release(0.2, 0.4, 0.0) == 0.0);   // still mostly open
    CHECK(release(0.9, 0.85, 1.0) == 1.0);
    CHECK(release(0.9, 0.7, 1.0) == 0.0);   // pulled back
    CHECK(release(0.4, 0.38, 1.0) == 1.0);
    CHECK(release(0.0, 0.6, 0.0) == 1.0);   // from rest: as without a heading
    CHECK(release(0.0, 0.4, 0.0) == 0.0);
    GestureTracker late;  // two messages that waited in the queue
    late.begin(1.0, 0.9);
    late.update(1.0, 0.7);
    late.update(1.00003, 0.5);
    CHECK(late.velocity() == 0.0);
    late.update(1.006, 0.3);
    CHECK(std::abs(late.velocity()) <= 12.0);
}

TEST(visual_motion_caught_by_a_gesture_does_not_jump) {
    const Rect slot{100, 100, 400, 300}, window{900, 500, 1200, 900};
    VisualMotion m(400, 300);
    m.jump({300, 900, 600, 450}, 0.5);  // not on the line between the two
    m.springTo(slot, 1.0, 0.0, {420, 0.94, 1, 0});
    const Rect before = m.rect(0.05);
    const double opacity = m.opacity(0.05);
    m.grab(slot, window, 0.4, 1.0, 0.05);
    m.scrub(slot, window, 0.4, 0.0, 1.0, 1.0);
    const Rect after = m.rect(0.05);
    CHECK_NEAR(after.x, before.x, 1e-9);
    CHECK_NEAR(after.y, before.y, 1e-9);
    CHECK_NEAR(after.w, before.w, 1e-9);
    CHECK_NEAR(m.opacity(0.05), opacity, 1e-9);
    m.scrub(slot, window, 0.7, 0.0, 1.0, 0.0);  // joined the line
    CHECK_NEAR(m.rect(0.06).x, lerp(slot, window, 0.7).x, 1e-9);
}

TEST(gesture_rubber_band) {
    CHECK_NEAR(rubberBand(0.5, 0, 1, 0.15), 0.5, 1e-12);
    double prev = 1.0;
    for (double x = 1.0; x < 5.0; x += 0.01) {
        const double y = rubberBand(x, 0, 1, 0.15);
        CHECK(y >= prev - 1e-12 && y < 1.15);
        prev = y;
    }
    CHECK_NEAR(rubberBand(1.0 + 1e-6, 0, 1, 0.15), 1.0 + 0.55e-6, 1e-9);  // continuous at the edge
    CHECK(rubberBand(-1.0, 0, 1, 0.15) > -0.15);
    GestureTracker g(0.2);
    g.begin(0, 3.0);
    CHECK(g.progress() < 1.2);
}

TEST(parallax_offset) {
    CHECK_NEAR(parallaxOffset(0.5, 1920, 0.25), -240.0, 1e-9);
    CHECK_NEAR(parallaxOffset(1.0, 1920, 1.0), -1920.0, 1e-9);
}

// ---------- VisualMotion (scale + translation + opacity, shared transition) ----------
TEST(visual_motion_shift_keeps_the_velocity) {
    VisualMotion m(400, 300);
    m.jump({0, 0, 400, 300}, 1.0);
    m.springTo({1000, 0, 400, 300}, 1.0, 0.0, {200.0, 1.0, 1.0, 0.0});
    const Rect at = m.rect(0.1);
    const double step = m.rect(0.101).x - at.x;
    m.shiftX(-500.0, 0.1);
    CHECK_NEAR(m.rect(0.1).x, at.x - 500.0, 1e-9);
    m.springTo({500, 0, 400, 300}, 1.0, 0.1, {200.0, 1.0, 1.0, 0.0});
    CHECK_NEAR(m.rect(0.101).x - m.rect(0.1).x, step, 0.01);  // the same motion, 500 px to the left
    CHECK_NEAR(m.rect(5.0).x, 500.0, 0.3);
}

TEST(visual_motion_keeps_aspect_and_lands) {
    VisualMotion m(800, 600);
    m.jump({100, 100, 800, 600}, 1.0);
    m.springTo({1000, 500, 200, 150}, 0.5, 0.0, {260, 0.6, 1, 0});
    for (double t = 0; t < 2.0; t += 0.01) {
        const Rect r = m.rect(t);
        CHECK_NEAR(r.w / r.h, 800.0 / 600.0, 1e-9);
        CHECK(m.opacity(t) >= 0.0 && m.opacity(t) <= 1.0);
    }
    CHECK(m.settled(5.0));
    const Rect end = m.rect(5.0);
    CHECK_NEAR(end.x, 1000, 1e-9);
    CHECK_NEAR(end.w, 200, 1e-9);
    CHECK_NEAR(m.opacity(5.0), 0.5, 1e-12);
}

// ---------- JSON ----------
TEST(json_parses_values) {
    auto r = json::parse("\xEF\xBB\xBF { \"a\": [1, -2.5e2, true, false, null], \"s\": \"x\\n\\u00e9\\ud83d\\ude00\", \"o\": {} }");
    CHECK(r.value.has_value());
    if (!r.value) return;
    const json::Value* a = r.value->find("a");
    CHECK(a && a->array.size() == 5 && a->array[1].number == -250.0 && a->array[4].type == json::Value::Type::Null);
    CHECK(r.value->find("s")->string == "x\n\xC3\xA9\xF0\x9F\x98\x80");
    CHECK(r.value->find("o")->object.empty());
}

TEST(json_rejects_invalid_with_position) {
    for (const char* bad : {"{\"a\": 1,}", "{\"a\": 1, \"a\": 2}", "[01]", "[1.]", "\"\\x\"", "\"\\ud800\"", "{a: 1}", "[1] 2", "", "nul",
                            "\"tab\there\"", "[1e999]"}) {
        auto r = json::parse(bad);
        CHECK(!r.value.has_value());
        CHECK(r.error.rfind("line ", 0) == 0);
    }
    auto r = json::parse("{\n  \"a\": tru\n}");
    CHECK(r.error.rfind("line 2, column 8", 0) == 0);
    std::string deep(100, '[');
    CHECK(!json::parse(deep).value.has_value());
}

// ---------- Config loading ----------
static std::string readFile(const char* path) {
    std::string s;
    FILE* f = nullptr;
    if (fopen_s(&f, path, "rb") == 0 && f) {
        char buf[4096];
        for (std::size_t n; (n = std::fread(buf, 1, sizeof buf, f)) > 0;) s.append(buf, n);
        std::fclose(f);
    }
    return s;
}

TEST(config_default_file_matches_defaults) {
    const std::string text = readFile(MC_SOURCE_DIR "/resources/config.default.json");
    CHECK(!text.empty());
    AnimationConfig c;
    CHECK(loadAnimationConfig(text, c).empty());
    const AnimationConfig d;
    CHECK(c.entranceSpring == d.entranceSpring && c.exitSpring == d.exitSpring && c.hoverSpring == d.hoverSpring && c.gestureSpring == d.gestureSpring);
    CHECK(c.dimInEasing == d.dimInEasing && c.dimOutEasing == d.dimOutEasing && c.desktopEasing == d.desktopEasing);
    CHECK(c.staggerStep == d.staggerStep && c.staggerMax == d.staggerMax && c.dimOpacity == d.dimOpacity && c.desktopParallax == d.desktopParallax);
    CHECK(c.dimInDuration == d.dimInDuration && c.dimOutDuration == d.dimOutDuration && c.hoverScale == d.hoverScale);
    CHECK(c.desktopDuration == d.desktopDuration && c.gestureRubberBand == d.gestureRubberBand && c.gestureProjection == d.gestureProjection);
    CHECK(c.minimizedStartScale == d.minimizedStartScale && c.blurEnabled == d.blurEnabled && c.blurIntensity == d.blurIntensity);
    CHECK(c.takeoverWinTab == d.takeoverWinTab && c.slideDesktopKeys == d.slideDesktopKeys && c.search == d.search && c.searchWithWinKey == d.searchWithWinKey && c.capsLockOverview == d.capsLockOverview && c.touchpadGestures == d.touchpadGestures && c.appSwitcher == d.appSwitcher);
    CHECK(c.compositionThumbnails == d.compositionThumbnails);
    AnimationConfig off;
    CHECK(loadAnimationConfig(R"({"integration": {"takeoverWinTab": false}})", off).empty() && !off.takeoverWinTab);
}

TEST(config_partial_override_and_errors) {
    AnimationConfig c;
    CHECK(loadAnimationConfig(R"({"dim": {"opacity": 0.7, "inEasing": [0.3, 0, 0.1, 1]}, "exit": {"spring": {"stiffness": 500}}})", c).empty());
    CHECK(c.dimOpacity == 0.7 && c.exitSpring.stiffness == 500 && c.exitSpring.dampingRatio == AnimationConfig{}.exitSpring.dampingRatio);
    CHECK((c.dimInEasing == CubicBezier{0.3, 0, 0.1, 1}));

    const AnimationConfig before = c;
    auto errs = loadAnimationConfig(R"({"dim": {"opacty": 0.7}, "hover": {"scale": "big"}, "blur": {"enabled": 1}})", c);
    CHECK(errs.size() == 3);  // unknown key, wrong type, wrong type
    CHECK(!errs.empty() && errs[0].find("dim.opacty") != std::string::npos);
    CHECK(c.dimOpacity == before.dimOpacity);  // unchanged on error

    CHECK(loadAnimationConfig(R"({"dim": {"opacity": 3}})", c).size() == 1);  // out of range
    CHECK(c.dimOpacity == before.dimOpacity);
    CHECK(loadAnimationConfig(R"({"dim": {"inEasing": "bouncy"}})", c).size() == 1);
    CHECK(loadAnimationConfig("[1]", c).size() == 1);
    CHECK(loadAnimationConfig("{", c).size() == 1);
    CHECK(loadAnimationConfig(R"({"$schemaVersion": 2})", c).size() == 1);
}

TEST(hotkey_parsing) {
    Hotkey h;
    CHECK(parseHotkey("Ctrl+Alt+Space", h) && h.mods == (2u | 1u) && h.vk == 0x20);
    CHECK(parseHotkey("shift+win+alt+m", h) && h.mods == (4u | 8u | 1u) && h.vk == 'M');  // any order, any case
    CHECK(parseHotkey("Ctrl+Alt+F12", h) && h.vk == 0x7B);
    CHECK(parseHotkey("Ctrl+Alt+F24", h) && h.vk == 0x87);
    CHECK(parseHotkey("Win+Ctrl+Up", h) && h.vk == 0x26);
    CHECK(parseHotkey("Ctrl+7", h) && h.vk == '7');
    CHECK(parseHotkey("pause", h) && h.mods == 0 && h.vk == 0x13);  // the one key that works alone
    for (const char* bad : {"", "Space", "Ctrl+Alt", "Ctrl+Ctrl+M", "Ctrl+M+N", "Ctrl++M", "Ctrl+M+", "+M", "Ctrl+F25", "Ctrl+F0", "Ctrl+Enter", "Ctrl+MM"})
        CHECK(!parseHotkey(bad, h));

    AnimationConfig c;
    CHECK(c.hotkey.empty());  // no overview hotkey by default
    CHECK(loadAnimationConfig(R"({"integration": {"hotkey": "Ctrl+Shift+Alt+M"}})", c).empty() && c.hotkey == "Ctrl+Shift+Alt+M");
    CHECK(loadAnimationConfig(R"({"integration": {"hotkey": ""}})", c).empty() && c.hotkey.empty());  // empty = off
    CHECK(loadAnimationConfig(R"({"integration": {"hotkey": "Ctrl+Shift+Alt+M"}})", c).empty());
    CHECK(loadAnimationConfig(R"({"integration": {"hotkey": "Ctrl+Banana"}})", c).size() == 1 && c.hotkey == "Ctrl+Shift+Alt+M");  // rejected, unchanged

    AnimationConfig e;
    CHECK(e.appExposeHotkey == "Ctrl+Shift+Alt+Down" && parseHotkey(e.appExposeHotkey, h) && h.vk == 0x28);
    CHECK(loadAnimationConfig(R"({"integration": {"appExposeHotkey": "Win+Alt+E"}})", e).empty() && e.appExposeHotkey == "Win+Alt+E");
    CHECK(loadAnimationConfig(R"({"integration": {"appExposeHotkey": "Down"}})", e).size() == 1);  // no modifier
    CHECK(loadAnimationConfig(R"({"integration": {"hotkey": "Ctrl+Alt+E", "appExposeHotkey": "Ctrl+Alt+E"}})", e).size() == 1);  // same chord twice
}

// ---------- Phase 4 layout ----------
TEST(layout_reserves_label_space) {
    LayoutParams p;
    p.labelHeight = 30;
    const Rect area{0, 0, 1920, 1080};
    for (int n : {1, 4, 12, 30}) {
        std::vector<Rect> in;
        for (int i = 0; i < n; ++i) in.push_back({double(i * 41 % 900), double(i * 29 % 600), 800.0 + (i % 3) * 200, 600.0});
        auto out = layoutOverview(area, in, p);
        for (std::size_t i = 0; i < out.size(); ++i) {
            const Rect withLabel{out[i].x, out[i].y, out[i].w, out[i].h + p.labelHeight};
            CHECK(withLabel.bottom() <= area.bottom() - p.padding + 1e-6);
            for (std::size_t j = 0; j < out.size(); ++j)
                if (j != i) CHECK(!withLabel.intersects(out[j]));
        }
    }
}

TEST(quick_look_rect) {
    const Rect area{100, 140, 1000, 800};
    const auto big = quickLookRect(area, {0, 0, 4000, 2000}, 32, 30);  // shrunk, aspect kept, inside the area
    CHECK_NEAR(big.w, 936, 1e-6);
    CHECK_NEAR(big.w / big.h, 2.0, 1e-9);
    CHECK_NEAR(big.cx(), area.cx(), 1e-6);
    const auto tall = quickLookRect(area, {0, 0, 500, 5000}, 32, 30);
    CHECK(tall.y >= area.y + 32 - 1e-6 && tall.bottom() + 30 <= area.bottom() - 32 + 1e-6);
    const auto small = quickLookRect(area, {0, 0, 300, 200}, 32, 30);  // never enlarged
    CHECK(small.w == 300 && small.h == 200);
}

TEST(drag_rect) {
    const Rect slot{400, 600, 600, 400}, band{0, 0, 1920, 140}, tile{800, 12, 170, 96};
    const auto low = dragRect(slot, 0.25, 0.5, 700, 800, band, tile);  // away from the strip: slot size, grabbed point under the mouse
    CHECK_NEAR(low.w, 600, 1e-9);
    CHECK_NEAR(low.x + 0.25 * low.w, 700, 1e-9);
    CHECK_NEAR(low.y + 0.5 * low.h, 800, 1e-9);
    const auto over = dragRect(slot, 0.25, 0.5, 850, 60, band, tile);  // over the strip: fits a tile, aspect kept
    CHECK(over.w <= tile.w && over.h <= tile.h);
    CHECK_NEAR(over.w / over.h, 1.5, 1e-9);
    CHECK_NEAR(over.x + 0.25 * over.w, 850, 1e-9);
    const auto mid = dragRect(slot, 0.25, 0.5, 850, 210, band, tile);
    CHECK(mid.w < low.w && mid.w > over.w);
}

// ---------- Rearranging cards by hand ----------
static void checkArranged(const Rect& area, const std::vector<Rect>& in, const std::vector<Rect>& out, const LayoutParams& p) {
    for (std::size_t i = 0; i < out.size(); ++i) {
        const Rect& r = out[i];
        CHECK_NEAR(r.w / r.h, in[i].w / in[i].h, 1e-6);
        CHECK(r.x >= area.x + p.padding - 1e-6 && r.right() <= area.right() - p.padding + 1e-6);
        CHECK(r.y >= area.y + p.padding - 1e-6 && r.bottom() + p.labelHeight <= area.bottom() - p.padding + 1e-6);
        for (std::size_t j = i + 1; j < out.size(); ++j)
            CHECK(!Rect({r.x, r.y, r.w, r.h + p.labelHeight}).intersects({out[j].x, out[j].y, out[j].w, out[j].h + p.labelHeight}));
    }
}

TEST(move_card_never_overlaps_and_leaves_the_others_alone) {
    const Rect area{0, 140, 1920, 900};
    LayoutParams p;
    p.labelHeight = 30;
    for (int n : {2, 5, 9, 17}) {
        const auto in = mixedWindows(n);
        const auto slots = layoutOverview(area, in, p);
        const auto places = slotPlaces(area, slots, p);
        for (std::size_t i = 0; i < places.size(); ++i) {
            CHECK(places[i].contains(slots[i].cx(), slots[i].cy()));
            for (std::size_t j = i + 1; j < places.size(); ++j) CHECK(!places[i].intersects(places[j]));
        }
        for (std::size_t from = 0; from < slots.size(); ++from)
            for (std::size_t to = 0; to < slots.size(); ++to) {
                const auto out = moveCard(slots, places, in, p, from, to);
                checkArranged(area, in, out, p);
                if (from == to) { CHECK(out == slots); continue; }
                CHECK(places[to].contains(out[from].cx(), out[from].cy()));
                CHECK(!(out[to] == slots[to]));
                // The result counts as a previous layout: a later change of the window set keeps it.
                CHECK(layoutOverview(area, in, p, out).size() == out.size());
            }
    }
}

TEST(move_card_shifts_a_row_and_swaps_between_rows) {
    const Rect area{0, 0, 1000, 700};
    LayoutParams p;
    p.labelHeight = 0;
    std::vector<Rect> slots, in;
    for (int row = 0; row < 2; ++row)
        for (int i = 0; i < 4; ++i) { slots.push_back({50.0 + i * 230, 60.0 + row * 320, 200, 150}); in.push_back({0, 0, 400, 300}); }
    const auto places = slotPlaces(area, slots, p);
    const auto right = moveCard(slots, places, in, p, 0, 2);
    CHECK(right[0] == slots[2] && right[1] == slots[0] && right[2] == slots[1] && right[3] == slots[3] && right[4] == slots[4]);
    const auto left = moveCard(slots, places, in, p, 3, 1);
    CHECK(left[3] == slots[1] && left[1] == slots[2] && left[2] == slots[3] && left[0] == slots[0]);
    const auto down = moveCard(slots, places, in, p, 1, 6);
    CHECK(down[1] == slots[6] && down[6] == slots[1] && down[2] == slots[2] && down[5] == slots[5]);
}

TEST(move_card_many_times_does_not_shrink_the_cards) {
    const Rect area{0, 140, 1920, 900};
    LayoutParams p;
    p.labelHeight = 30;
    const auto in = mixedWindows(12);
    const auto first = layoutOverview(area, in, p);
    auto slots = first;
    unsigned seed = 7;
    for (int k = 0; k < 400; ++k) {
        seed = seed * 1103515245u + 12345u;
        const std::size_t from = (seed >> 16) % 12, to = (seed >> 22) % 12;
        slots = moveCard(slots, slotPlaces(area, slots, p), in, p, from, to);
        checkArranged(area, in, slots, p);
    }
    double before = 0, after = 0, least = 1e9;
    for (std::size_t i = 0; i < in.size(); ++i) {
        before += first[i].w / in[i].w;
        after += slots[i].w / in[i].w;
        least = std::min(least, slots[i].w / first[i].w);
    }
    std::printf("  after 400 moves: total scale %.2f of the start, smallest card %.2f\n", after / before, least);
    CHECK(after > before * 0.6);
    CHECK(least > 0.3);
}

TEST(arranged_layout_survives_a_resized_and_a_new_window) {
    const Rect area{0, 140, 1920, 900};
    LayoutParams p;
    p.labelHeight = 30;
    auto in = mixedWindows(9);
    const auto slots = layoutOverview(area, in, p);
    auto arranged = moveCard(slots, slotPlaces(area, slots, p), in, p, 0, 5);
    in[3].w *= 1.4;
    p.arranged = true;
    auto out = layoutOverview(area, in, p, arranged);
    for (std::size_t i = 0; i < out.size(); ++i)
        if (i != 3) CHECK(out[i] == arranged[i]);
    checkArranged(area, in, out, p);
    in.push_back({0, 0, 300, 200});
    arranged = out;
    arranged.push_back({});
    out = layoutOverview(area, in, p, arranged);
    checkArranged(area, in, out, p);
    CHECK(out[0] == arranged[0] && out[5] == arranged[5]);
}

TEST(layout_drops_previous_slots_that_collide) {
    LayoutParams p;
    const std::vector<Rect> in{{0, 0, 800, 600}, {900, 0, 800, 600}};
    const std::vector<Rect> prev{{100, 100, 400, 300}, {300, 200, 400, 300}};
    const auto out = layoutOverview({0, 0, 1920, 1080}, in, p, prev);
    CHECK(!out[0].intersects(out[1]));
}

TEST(strip_layout) {
    StripParams sp;
    const Rect mon{0, 0, 1920, 1080};
    auto s = layoutStrip(mon, 3, 16.0 / 9.0, true, sp);
    CHECK(s.tiles.size() == 3 && !s.plus.empty());
    CHECK(s.band.h >= sp.minHeight && s.band.h <= sp.maxHeight);
    CHECK_NEAR(s.tiles[0].w / s.tiles[0].h, 16.0 / 9.0, 1e-9);
    CHECK_NEAR((s.tiles.front().x + s.plus.right()) / 2, mon.cx(), 1e-6);  // centered
    for (auto& t : s.tiles) CHECK(t.bottom() + sp.nameHeight <= s.band.bottom() + 1e-6);
    auto many = layoutStrip(mon, 40, 16.0 / 9.0, true, sp);  // shrinks to fit
    CHECK(many.tiles.front().x >= mon.x + sp.padding - 1e-6 && many.plus.right() <= mon.right() - sp.padding + 1e-6);
    CHECK(layoutStrip(mon, 2, 16.0 / 9.0, false, sp).plus.empty());
    CHECK(layoutStrip(mon, 0, 16.0 / 9.0, true, sp).tiles.empty());
    CHECK(s.closes.size() == 3 && s.closes[1].contains(s.tiles[1].x, s.tiles[1].y));
    for (auto& c : s.closes) CHECK(c.y >= s.band.y);  // inside the strip surface
    CHECK(layoutStrip(mon, 1, 16.0 / 9.0, true, sp).closes.empty());  // the last desktop cannot be removed
}

TEST(keyboard_navigation) {
    // 2 x 2 grid plus one card below.
    const std::vector<Rect> r = {{0, 0, 100, 100}, {200, 0, 100, 100}, {0, 200, 100, 100}, {200, 200, 100, 100}, {100, 400, 100, 100}};
    CHECK(navigate(r, -1, NavDir::Right) == 0);
    CHECK(navigate(r, 0, NavDir::Right) == 1);
    CHECK(navigate(r, 1, NavDir::Right) == 1);  // nothing further right
    CHECK(navigate(r, 0, NavDir::Down) == 2);
    CHECK(navigate(r, 3, NavDir::Left) == 2);
    CHECK(navigate(r, 3, NavDir::Down) == 4);
    CHECK(navigate(r, 4, NavDir::Up) == 2 || navigate(r, 4, NavDir::Up) == 3);
    CHECK(navigate({}, -1, NavDir::Left) == -1);
}

// ---------- Win+Tab detector (Phase 5) ----------
TEST(wintab_detector) {
    using A = WinTabDetector::Action;
    constexpr std::uint32_t Tab = 0x09, LWin = 0x5B, RWin = 0x5C, LCtrl = 0xA2, LAlt = 0xA4, Shift = 0xA0, A_ = 0x41;
    WinTabDetector d;
    CHECK(d.onKey({Tab, true}) == A::Pass);  // plain Tab
    CHECK(d.onKey({Tab, false}) == A::Pass);
    CHECK(d.onKey({LWin, true}) == A::Pass);
    CHECK(d.onKey({Tab, true}) == A::Trigger);   // Win+Tab
    CHECK(d.onKey({Tab, true}) == A::Swallow);   // auto-repeat: no second trigger
    CHECK(d.onKey({Tab, false}) == A::Swallow);  // its key-up too
    CHECK(d.onKey({Tab, true}) == A::Trigger);   // pressed again while Win still held
    CHECK(d.onKey({Tab, false}) == A::Swallow);
    CHECK(d.onKey({LWin, false}) == A::Pass);    // Win itself is never swallowed
    CHECK(d.onKey({Tab, true}) == A::Pass);
    CHECK(d.onKey({Tab, false}) == A::Pass);

    // Right Win and Win+Shift+Tab trigger; Ctrl or Alt keep Windows' meaning.
    CHECK(d.onKey({RWin, true}) == A::Pass);
    CHECK(d.onKey({Shift, true}) == A::Pass);
    CHECK(d.onKey({Tab, true}) == A::Trigger);
    CHECK(d.onKey({Tab, false}) == A::Swallow);
    CHECK(d.onKey({LCtrl, true}) == A::Pass);
    CHECK(d.onKey({Tab, true}) == A::Pass);
    CHECK(d.onKey({Tab, false}) == A::Pass);
    CHECK(d.onKey({LCtrl, false}) == A::Pass);
    CHECK(d.onKey({LAlt, true}) == A::Pass);
    CHECK(d.onKey({Tab, true}) == A::Pass);
    CHECK(d.onKey({LAlt, false}) == A::Pass);
    CHECK(d.onKey({A_, true}) == A::Pass);  // other keys untouched

    // Ctrl+Win+Left/Right: ours while the app takes them, once per press; Windows' otherwise.
    constexpr std::uint32_t Left = 0x25, Right = 0x27;
    WinTabDetector k;
    k.onKey({LCtrl, true}, true);
    CHECK(k.onKey({Right, true}, true) == A::Pass);  // no Win: Ctrl+Right
    CHECK(k.onKey({Right, false}, true) == A::Pass);
    k.onKey({LWin, true}, true);
    CHECK(k.onKey({Right, true}, true) == A::DesktopNext);
    CHECK(k.onKey({Right, true}, true) == A::Swallow);
    CHECK(k.onKey({Right, false}, false) == A::Swallow);  // turned off in between: still no lone key-up
    CHECK(k.onKey({Right, true}, false) == A::Pass);
    CHECK(k.onKey({Right, false}, false) == A::Pass);
    CHECK(k.onKey({Left, true}, true) == A::DesktopPrev);
    CHECK(k.onKey({Left, false}, true) == A::Swallow);
    k.onKey({LCtrl, false}, true);
    CHECK(k.onKey({Left, true}, true) == A::Pass);  // Win+Left snaps

    // Synthetic input is ignored by default (no loops with our own injected keys).
    WinTabDetector real;
    CHECK(real.onKey({LWin, true, true}) == A::Pass);
    CHECK(real.onKey({Tab, true, true}) == A::Pass);
    WinTabDetector test(true);
    CHECK(test.onKey({LWin, true, true}) == A::Pass);
    CHECK(test.onKey({Tab, true, true}) == A::Trigger);

    // Lone Win tap: off by default, opens the overview on key-up when enabled.
    WinTabDetector off;
    CHECK(off.onKey({LWin, true}) == A::Pass);
    CHECK(off.onKey({LWin, false}) == A::Pass);
    WinTabDetector w(false, true);
    CHECK(w.onKey({LWin, true}) == A::Pass);
    CHECK(w.onKey({LWin, true}) == A::Pass);           // auto-repeat
    CHECK(w.onKey({LWin, false}) == A::TriggerWinUp);  // tap
    CHECK(w.onKey({LWin, true}) == A::Pass);
    CHECK(w.onKey({A_, true}) == A::Pass);             // Win+A: a chord, not a tap
    CHECK(w.onKey({A_, false}) == A::Pass);
    CHECK(w.onKey({LWin, false}) == A::Pass);
    CHECK(w.onKey({LWin, true}) == A::Pass);
    CHECK(w.onKey({Tab, true}) == A::Trigger);         // Win+Tab still triggers once, not again on Win-up
    CHECK(w.onKey({Tab, false}) == A::Swallow);
    CHECK(w.onKey({LWin, false}) == A::Pass);
    CHECK(w.onKey({LWin, true}) == A::Pass);
    CHECK(w.onKey({RWin, true}) == A::Pass);
    CHECK(w.onKey({RWin, false}) == A::Pass);          // one Win still held
    CHECK(w.onKey({LWin, false}) == A::TriggerWinUp);
    CHECK(w.onKey({LWin, true, true}) == A::Pass);     // synthetic Win ignored
    CHECK(w.onKey({LWin, false, true}) == A::Pass);
}

// ---------- Autostart (StartupApproved parsing) ----------
TEST(autostart_startup_approved) {
    const std::uint8_t enabled[] = {0x02, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0};
    const std::uint8_t enabled6[] = {0x06, 0, 0, 0};
    const std::uint8_t disabled[] = {0x03, 0, 0, 0, 0x10, 0x20, 0x30, 0x40, 0, 0, 0, 0};
    CHECK(autostart::startupApproved(enabled, sizeof enabled));
    CHECK(autostart::startupApproved(enabled6, sizeof enabled6));
    CHECK(!autostart::startupApproved(disabled, sizeof disabled));
    CHECK(autostart::startupApproved(nullptr, 0));  // no entry: Windows treats it as enabled
}

// ---------- Virtual desktop state ----------
TEST(desktop_ids_parse_and_lookup) {
    std::uint8_t raw[32];
    for (int i = 0; i < 32; ++i) raw[i] = std::uint8_t(i);
    auto ids = parseDesktopIds(raw, 32);
    CHECK(ids && ids->size() == 2 && (*ids)[1].bytes[0] == 16 && (*ids)[1].bytes[15] == 31);
    CHECK(parseDesktopIds(raw, 0).has_value() && parseDesktopIds(raw, 0)->empty());
    CHECK(!parseDesktopIds(raw, 17).has_value());
    CHECK(!parseDesktopIds(nullptr, 16).has_value());

    DesktopState s;
    s.desktops = {{(*ids)[0], L""}, {(*ids)[1], L"Work"}};
    s.current = 1;
    CHECK(s.indexOf((*ids)[1]) == 1);
    CHECK(s.indexOf(DesktopId{}) == -1);
    CHECK(s.displayName(0) == L"Desktop 1");
    CHECK(s.displayName(1) == L"Work");
    CHECK(s.displayName(5).empty());
    CHECK(DesktopId{}.isNull() && !(*ids)[1].isNull());
}

TEST(desktop_switch_steps) {
    CHECK(switchSteps(0, 3) == 3);
    CHECK(switchSteps(3, 1) == -2);
    CHECK(switchSteps(2, 2) == 0);
    CHECK(switchSteps(-1, 2) == 0);  // unknown current: do nothing rather than guess
}

// ---------- Velora Effects pure tests (catalog, validation, collision, physics, accumulation, rules) ----------

TEST(effects_catalog_has_all_ids_and_defaults) {
    using namespace mc::effects;
    const auto& cat = effectCatalog();
    CHECK(cat.size() == kEffectCount);
    CHECK(kEffectCount == 57);
    for (std::size_t i = 0; i < cat.size(); ++i) CHECK(int(cat[i].id) == int(i) + 1);  // descriptorOf indexes by id
    CHECK(descriptorOf(EffectId::E01_WinterSnow).priority == EffectPriority::P0);
    CHECK(descriptorOf(EffectId::E02_GoldenMai).priority == EffectPriority::P0);
    CHECK(descriptorOf(EffectId::E03_PeachBlossom).priority == EffectPriority::P0);
    CHECK(descriptorOf(EffectId::E04_Sakura).priority == EffectPriority::P0);
    CHECK(descriptorOf(EffectId::E10_Thunderstorm).defaults.flashOptIn == false);  // M-11
    CHECK(descriptorOf(EffectId::E38_ElasticWindow).priority == EffectPriority::POC);
    CHECK(descriptorOf(EffectId::E41_WorkspaceTransition).priority == EffectPriority::POC);
    for (int i = 1; i <= int(kEffectCount); ++i) {
        const auto id = EffectId(i);
        const auto parsed = parseEffectId(effectCode(id));
        CHECK(parsed.has_value() && *parsed == id);
    }
    const auto cfg = defaultEffectsConfig();
    CHECK(!cfg.masterEnabled);     // M-08 / UX-02
    CHECK(!cfg.weather.enabled);   // M-18 / DYN-03
    CHECK(!cfg.allowPocEffects);
}

TEST(effects_config_and_preset_validation_security) {
    using namespace mc::effects;
    EffectsConfig cfg = defaultEffectsConfig();
    cfg.masterEnabled = true;
    cfg.fpsLimit = 120;
    cfg.excludedApps = {"vlc.exe", "game.exe"};
    cfg.birthdayMonth = 5;
    cfg.birthdayDay = 20;
    const std::string text = serializeEffectsConfigJson(cfg);
    EffectsConfig roundtrip;
    CHECK(parseEffectsConfigJson(text, roundtrip).empty());
    CHECK(roundtrip.masterEnabled == true && roundtrip.fpsLimit == 120 && roundtrip.excludedApps.size() == 2);
    CHECK(roundtrip.birthdayMonth == 5 && roundtrip.birthdayDay == 20);
    for (int fps : {30, 60, 120, 144, 180, 240}) {
        EffectsConfig c3 = cfg;
        c3.fpsLimit = fps;
        EffectsConfig back;
        CHECK(parseEffectsConfigJson(serializeEffectsConfigJson(c3), back).empty() && back.fpsLimit == fps);
        PerformancePolicy pp;
        pp.configure(QualityLevel::High, fps, false);
        CHECK(pp.effectiveFpsCap() == fps);
    }
    for (int fps : {0, 59, 90, 165, 241, 1000}) {
        EffectsConfig c3 = cfg;
        c3.fpsLimit = fps;
        CHECK(!validateConfig(c3).empty());
    }
    CHECK(defaultEffectsConfig().windowLayering == WindowLayering::OverWindows);  // default: over windows
    for (auto mode : {WindowLayering::BehindWindows, WindowLayering::BehindFocused, WindowLayering::OverWindows}) {
        EffectsConfig c2 = cfg;
        c2.windowLayering = mode;
        EffectsConfig back;
        CHECK(parseEffectsConfigJson(serializeEffectsConfigJson(c2), back).empty());
        CHECK(back.windowLayering == mode);
    }
    {
        EffectsConfig bad;
        CHECK(!parseEffectsConfigJson(R"({"schemaVersion":1,"windowLayering":"sideways"})", bad).empty());
    }

    // Schema 2: event-theme fields round-trip; a version 1 file still loads and its birthday becomes a personal event.
    {
        EffectsConfig v2 = cfg;
        v2.manualThemeIds = {"int-christmas", "vn-tet"};
        v2.themeAuto = {{"int-halloween", false}, {"vn-tet", true}};
        PersonalEvent ev;
        ev.id = "ev1";
        ev.kind = PersonalEventKind::Countdown;
        ev.month = 2; ev.day = 29; ev.year = 2028; ev.hour = 23; ev.minute = 59;
        ev.label = "Sinh nh\xE1\xBA\xADt m\xE1\xBA\xB9";
        v2.personalEvents = {ev};
        v2.firstRunDate = "2026-12-19";
        v2.bedtimeHour = 23;
        v2.morningGreeting = true;
        v2.layers.push_back({EffectId::E46_Fireworks, true, descriptorOf(EffectId::E46_Fireworks).defaults});
        v2.layers.back().params.style = 2;
        v2.layers.back().params.shootingRatio = 0.3;
        EffectsConfig back;
        CHECK(parseEffectsConfigJson(serializeEffectsConfigJson(v2), back).empty());
        CHECK(back == v2);

        EffectsConfig old;
        CHECK(parseEffectsConfigJson(R"({"schemaVersion":1,"birthdayMonth":5,"birthdayDay":20})", old).empty());
        CHECK(old.schemaVersion == kEffectsSchemaVersion && old.personalEvents.size() == 1);
        CHECK(old.personalEvents[0].kind == PersonalEventKind::Birthday && old.personalEvents[0].month == 5 && old.personalEvents[0].day == 20);

        // A file from before themes could stack holds one id; it becomes a one-item list.
        EffectsConfig legacy;
        CHECK(parseEffectsConfigJson(R"({"schemaVersion":2,"manualThemeId":"sky-aurora"})", legacy).empty());
        CHECK(legacy.manualThemeIds.size() == 1 && legacy.manualThemeIds[0] == "sky-aurora");

        EffectsConfig rej;
        CHECK(!parseEffectsConfigJson(R"({"schemaVersion":3})", rej).empty());
        CHECK(!parseEffectsConfigJson(R"({"schemaVersion":2,"manualThemeIds":["a","b","c","d","e"]})", rej).empty());
        CHECK(!parseEffectsConfigJson(R"({"schemaVersion":2,"manualThemeIds":["../x"]})", rej).empty());
        CHECK(!parseEffectsConfigJson(R"({"schemaVersion":2,"bedtimeHour":24})", rej).empty());
        CHECK(!parseEffectsConfigJson(R"({"schemaVersion":2,"personalEvents":[{"id":"a","month":2,"day":30}]})", rej).empty());
        CHECK(!parseEffectsConfigJson(R"({"schemaVersion":2,"personalEvents":[{"id":"../x","month":1,"day":1}]})", rej).empty());
        CHECK(!parseEffectsConfigJson(R"({"schemaVersion":2,"layers":[{"effectId":"E46","params":{"style":3}}]})", rej).empty());
        CHECK(!parseEffectsConfigJson(R"({"schemaVersion":2,"layers":[{"effectId":"E01","params":{"style":1}}]})", rej).empty());
        CHECK(parseEffectsConfigJson(R"({"schemaVersion":2,"layers":[{"effectId":"E49","params":{"style":15}}]})", rej).empty());
        std::string many = R"({"schemaVersion":2,"personalEvents":[)";
        for (int i = 0; i < int(kMaxPersonalEvents) + 1; ++i)
            many += std::string(i ? "," : "") + R"({"id":"e)" + std::to_string(i) + R"(","month":1,"day":1})";
        CHECK(!parseEffectsConfigJson(many + "]}", rej).empty());
        // Labels: cut at a character boundary, control characters dropped.
        CHECK(clampUtf8("ab\x01" "c", 64) == "abc");
        CHECK(clampUtf8("\xE1\xBA\xAD\xE1\xBA\xAD", 4) == "\xE1\xBA\xAD");
        CHECK(clampUtf8("\xFF\xE1\xBA", 64).empty());
        CHECK(isValidMonthDay(2, 29) && !isValidMonthDay(4, 31) && !isValidMonthDay(13, 1) && !isValidMonthDay(0, 5));
    }

    // Preset JSON roundtrip
    const auto presets = builtInPresets();
    CHECK(presets.size() >= 10);
    EffectsPreset prOut;
    CHECK(parsePresetJson(serializePresetJson(presets[1]), prOut).empty());
    CHECK(prOut.id == presets[1].id && prOut.layers.size() == presets[1].layers.size());

    // Security rejections: oversized JSON, path traversal, unknown script field, deep nesting, future schema
    EffectsPreset bad;
    std::string huge(kMaxPresetJsonBytes + 64, ' ');
    CHECK(!parsePresetJson(huge, bad).empty());
    CHECK(!parsePresetJson(R"({"schemaVersion":99,"id":"a","name":"b","layers":[]})", bad).empty());
    CHECK(!parsePresetJson(R"({"schemaVersion":1,"id":"a","name":"b","script":"rm -rf","layers":[]})", bad).empty());
    CHECK(!parsePresetJson(R"({"schemaVersion":1,"id":"a","name":"b","layers":[{"effectId":"E02","params":{"customTextureId":"../secret"}}]})", bad).empty());
    CHECK(!isSafeManagedAssetId("../escape"));
    CHECK(!isSafeManagedAssetId("C:\\windows\\a.png"));
    CHECK(isSafeManagedAssetId("tex_0123456789abcdef"));
    std::string deep;
    for (int i = 0; i < 24; ++i) deep += "{\"a\":";
    deep += "1";
    for (int i = 0; i < 24; ++i) deep += "}";
    CHECK(!parsePresetJson(deep, bad).empty());
}

TEST(effects_occlusion_and_mixed_dpi_geometry) {
    using namespace mc::effects;
    // Interval subtraction invariants
    const auto spans = subtractIntervals(100, 500, {{200, 320}, {300, 360}, {50, 120}});
    CHECK(spans.size() == 2);
    CHECK_NEAR(spans[0].a, 120.0, 1e-6);
    CHECK_NEAR(spans[0].b, 200.0, 1e-6);
    CHECK_NEAR(spans[1].a, 360.0, 1e-6);
    CHECK_NEAR(spans[1].b, 500.0, 1e-6);

    // Dual-monitor negative-origin mixed-DPI scene with foreground overlapping background & excluded app
    SceneSnapshot snap;
    snap.revision = 1;
    snap.desktopValid = true;
    snap.monitors = {
        {"DISPLAY1", {-2880, 0, 2880, 1800}, {-2880, 0, 2880, 1740}, 2.0f, 120, false, true},
        {"DISPLAY2", {0, 0, 1920, 1080}, {0, 0, 1920, 1042}, 1.0f, 240, true, true},
    };
    // Foreground excluded app covers right half of background window (zOrder 0)
    WindowGeom fg;
    fg.id = {10, 1}; fg.bounds = {400, 150, 400, 300}; fg.zOrder = 0; fg.monitorIndex = 1; fg.isExcluded = true;
    // Background eligible window (zOrder 1)
    WindowGeom bg;
    bg.id = {20, 1}; bg.bounds = {200, 200, 400, 300}; bg.zOrder = 1; bg.monitorIndex = 1;
    // Taskbar (zOrder 2)
    WindowGeom tb;
    tb.id = {30, 1}; tb.bounds = {0, 1042, 1920, 38}; tb.zOrder = 2; tb.monitorIndex = 1; tb.isTaskbar = true;
    snap.windows = {fg, bg, tb};

    CollisionScene col;
    col.rebuild(snap, true, 12.0);
    CHECK(col.isExcludedPoint(500, 250));
    CHECK(!col.isExcludedPoint(250, 250));
    // Background window ledge [206..594] minus foreground [400..800] => exposed [206..400] only!
    bool foundBgClipped = false;
    for (const auto& seg : col.topSegments()) {
        CHECK(seg.surface != fg.id);  // Excluded window never produces collision ledge
        if (seg.surface == bg.id) {
            CHECK(seg.end <= 400.0 + 1e-6);
            CHECK(seg.start >= 200.0);
            foundBgClipped = true;
        }
    }
    CHECK(foundBgClipped);
    // Sweeping onto occluded right half must NOT hit bg!
    CHECK(!col.sweep(500, 180, 500, 220, 2.0, 1.0 / 60.0).hit);
    // Sweeping onto exposed left half MUST hit bg!
    const auto hit = col.sweep(280, 180, 280, 220, 2.0, 1.0 / 60.0);
    CHECK(hit.hit && hit.segment && hit.segment->surface == bg.id);
}

TEST(effects_snow_growth_melt_shedding_and_hwnd_reuse) {
    using namespace mc::effects;
    SceneSnapshot snap;
    snap.revision = 1;
    snap.desktopValid = true;
    snap.desktopToken = 100;
    snap.monitors = {{"M0", {0, 0, 1280, 720}, {0, 0, 1280, 680}, 1.0f, 60, true, true}};
    WindowGeom topWin;
    topWin.id = {101, 1}; topWin.bounds = {200, 180, 500, 180}; topWin.zOrder = 0;
    WindowGeom botWin;
    botWin.id = {102, 1}; botWin.bounds = {100, 480, 900, 180}; botWin.zOrder = 1;
    snap.windows = {topWin, botWin};

    EffectsSimulation sim(42);
    PerformancePolicy perf;
    perf.configure(QualityLevel::High, 60, false);
    EffectLayerConfig snow{EffectId::E01_WinterSnow, true, descriptorOf(EffectId::E01_WinterSnow).defaults};
    snow.params.density = 1.0;
    snow.params.speed = 1.4;
    snow.params.meltRate = 0.0;
    sim.setEffectiveLayers({snow}, false, false);

    // 1. Run 4 seconds of snowfall -> snowbank visibly grows and remains bounded <= maxDepthPx.
    for (int f = 0; f < 240; ++f) sim.update(1.0 / 60.0, snap, {}, perf);
    CHECK(!sim.snowBanks().empty());
    float peakMass = 0.0f;
    for (const auto& b : sim.snowBanks())
        for (float m : b.mass) { CHECK(m >= 0.0f && m <= float(b.maxDepthPx) + 0.01f); peakMass = std::max(peakMass, m); }
    CHECK(peakMass > 1.0f);

    // 2. Fast drag sheds deposits into falling particles!
    snap.revision = 2;
    snap.windows[0].vx = 1400.0;
    snap.windows[0].ax = 6000.0;
    const auto shedBefore = sim.shedDeposits();
    for (int f = 0; f < 15; ++f) sim.update(1.0 / 60.0, snap, {}, perf);  // a sharp start: the layer slides, some falls off
    CHECK(sim.shedDeposits() > shedBefore);

    // 3. Melt with spawning disabled (density = 0) reduces snowbank mass cleanly.
    snap.revision = 3;
    snap.windows[0].vx = 0.0; snap.windows[0].ax = 0.0;
    snow.params.density = 0.0;
    snow.params.meltRate = 1.0;
    sim.setEffectiveLayers({snow}, false, false);
    float sumBeforeMelt = 0.0f;
    for (const auto& b : sim.snowBanks()) for (float m : b.mass) sumBeforeMelt += m;
    for (int f = 0; f < 120; ++f) sim.update(1.0 / 60.0, snap, {}, perf);
    float sumAfterMelt = 0.0f;
    for (const auto& b : sim.snowBanks()) for (float m : b.mass) { CHECK(m >= 0.0f); sumAfterMelt += m; }
    CHECK(sumAfterMelt < sumBeforeMelt);

    // 4. Reused HWND with incremented generation must NOT inherit old snowbank (COL-04, SEC-01).
    snap.revision = 4;
    snap.windows[0].id = {101, 2};
    sim.update(1.0 / 60.0, snap, {}, perf);
    for (const auto& b : sim.snowBanks()) CHECK(!(b.surface.handle == 101 && b.surface.generation == 1));
}

TEST(effects_ground_surface_collects_what_misses_windows) {
    using namespace mc::effects;
    SceneSnapshot snap;
    snap.revision = 1;
    snap.desktopValid = true;
    snap.desktopToken = 1;
    snap.monitors = {{"M0", {0, 0, 1280, 720}, {0, 0, 1280, 720}, 1.0f, 60, true, true}};
    // The ground lies in front of a window that reaches the bottom (a maximized one keeps its snow at the bottom);
    // an excluded app and the taskbar cut it out.
    WindowGeom w;
    w.id = {700, 1}; w.bounds = {0, 560, 400, 300}; w.zOrder = 1; w.isExcluded = true;
    WindowGeom tb;
    tb.id = {701, 1}; tb.bounds = {1000, 680, 280, 40}; tb.zOrder = 0; tb.isTaskbar = true;
    WindowGeom big;
    big.id = {702, 1}; big.bounds = {300, 0, 980, 720}; big.zOrder = 2;
    snap.windows = {tb, w, big};

    CollisionScene col;
    col.rebuild(snap, false, 12.0);
    CHECK(col.groundSegments().size() == 1);
    for (const auto& g : col.groundSegments()) {
        CHECK(g.isGround && isGroundSurface(g.surface) && groundMonitorIndex(g.surface) == 0);
        CHECK_NEAR(g.start, 400.0, 1e-6);  // excluded app cut out
        CHECK_NEAR(g.end, 1000.0, 1e-6);   // taskbar cut out
        CHECK_NEAR(g.coord, 720.0, 1e-6);
    }
    CHECK(col.sweepGround(800, 700, 800, 730, 2.0, 0).hit);
    CHECK(!col.sweepGround(200, 700, 200, 730, 2.0, 0).hit);   // excluded app
    CHECK(!col.sweepGround(1100, 700, 1100, 730, 2.0, 0).hit); // taskbar
    CHECK(!col.sweepGround(800, 700, 800, 730, 2.0, 1).hit);   // other monitor
    CHECK(!col.isOccludedForZ(800, 715, kGroundZOrder, snap));  // in front of the big window
    CHECK(col.isOccludedForZ(200, 715, kGroundZOrder, snap));
    const auto spans = col.visibleDepositSpans(0, 1280, 720, 20, 2, kGroundZOrder, 0, snap);
    CHECK(spans.size() == 1 && std::abs(spans[0].a - 400.0) < 1e-6 && std::abs(spans[0].b - 1000.0) < 1e-6);
    // An auto-hidden taskbar (a 2 px sliver on screen) leaves the ground alone.
    snap.windows[0].bounds = {1000, 718, 280, 48};
    col.rebuild(snap, false, 12.0);
    CHECK(col.groundSegments().size() == 1 && std::abs(col.groundSegments()[0].end - 1280.0) < 1e-6);
    snap.windows[0].bounds = tb.bounds;

    WindowGeom tmp;
    const WindowGeom* g = resolveSurface(snap, groundSurfaceId(0), tmp);
    CHECK(g && g->bounds.y == 720.0 && g->bounds.w == 1280.0 && g->zOrder == kGroundZOrder);
    CHECK(resolveSurface(snap, groundSurfaceId(3), tmp) == nullptr);
    CHECK(!isGroundSurface(w.id));

    // Snow with no window to land on settles across the bottom of the screen, within the bin cap.
    snap.windows.clear();
    snap.revision = 2;
    EffectsSimulation sim(7);
    PerformancePolicy perf;
    perf.configure(QualityLevel::High, 60, false);
    EffectLayerConfig snow{EffectId::E01_WinterSnow, true, descriptorOf(EffectId::E01_WinterSnow).defaults};
    snow.params.density = 1.0;
    snow.params.speed = 1.6;
    snow.params.meltRate = 0.0;
    sim.setEffectiveLayers({snow}, false, false);
    for (int f = 0; f < 600; ++f) sim.update(1.0 / 60.0, snap, {}, perf);
    const SnowBankState* ground = nullptr;
    for (const auto& b : sim.snowBanks()) if (isGroundSurface(b.surface)) ground = &b;
    CHECK(ground != nullptr);
    if (ground) {
        CHECK(int(ground->mass.size()) <= kHardMaxSnowBinsPerSegment);
        CHECK(double(ground->mass.size()) * ground->binWidthPx >= 1280.0 - ground->binWidthPx);
        float peak = 0.0f;
        for (float m : ground->mass) { CHECK(m >= 0.0f && m <= float(ground->maxDepthPx) + 0.01f); peak = std::max(peak, m); }
        CHECK(peak > 1.0f);
        CHECK(ground->maxDepthPx > snow.params.maxDepthDip);  // the ground holds a deeper layer
    }
    const auto pkt = sim.buildRenderPacket(snap);
    CHECK(!pkt.snowBanks.empty());
}

TEST(effects_petals_tumble_in_3d_and_lie_flat_on_the_ground) {
    using namespace mc::effects;
    SceneSnapshot snap;
    snap.revision = 1;
    snap.desktopValid = true;
    snap.desktopToken = 1;
    snap.monitors = {{"M0", {0, 0, 1280, 720}, {0, 0, 1280, 720}, 1.0f, 60, true, true}};
    PerformancePolicy perf;
    perf.configure(QualityLevel::High, 60, false);
    EffectsSimulation sim(11);
    EffectLayerConfig sakura{EffectId::E04_Sakura, true, descriptorOf(EffectId::E04_Sakura).defaults};
    sakura.params.density = 1.0;
    sakura.params.speed = 1.8;
    sim.setEffectiveLayers({sakura}, false, false);

    bool sawTumble = false, sawBackFace = false;
    for (int f = 0; f < 900; ++f) {
        sim.update(1.0 / 60.0, snap, {}, perf);
        for (const auto& p : sim.particlePool()) {
            if (!p.active || p.sprite != SpriteKind::SakuraPetal) continue;
            CHECK(std::isfinite(p.tumble) && std::abs(p.tumble) <= 3.15);
            if (p.tumbleRate != 0.0) sawTumble = true;
            if (std::cos(p.tumble) < -0.5) sawBackFace = true;
        }
    }
    CHECK(sawTumble && sawBackFace);
    int onGround = 0;
    for (const auto& dep : sim.discreteDeposits()) {
        if (!isGroundSurface(dep.surface)) continue;
        ++onGround;
        CHECK(dep.flatY > 0.3 && dep.flatY < 0.7);
        CHECK(dep.maxAge >= 45.0);
    }
    CHECK(onGround > 0);

    // A brisk pointer sweep along the bottom scatters the pile; nothing is kept about the pointer.
    const auto shedBefore = sim.shedDeposits();
    for (int f = 0; f < 40; ++f)
        sim.update(1.0 / 60.0, snap, {20.0 + f * 30.0, 717.0, true, false, false}, perf);
    CHECK(sim.shedDeposits() > shedBefore);

    // Reduce Motion keeps the turn slow.
    EffectsSimulation calm(12);
    calm.setEffectiveLayers({sakura}, true, false);
    for (int f = 0; f < 120; ++f) calm.update(1.0 / 60.0, snap, {}, perf);
    for (const auto& p : calm.particlePool())
        if (p.active && p.sprite == SpriteKind::SakuraPetal) CHECK(std::abs(p.tumbleRate) <= 7.4 * 0.35 + 1e-9);
}

TEST(effects_ledge_snow_rides_slides_and_takes_off_with_the_window) {
    using namespace mc::effects;
    // Friction on a ledge: holds under static friction, slides past it, and comes to rest again.
    CHECK(slideOnLedge(0.0, 1000.0, 2000.0, 1.0, 0.8, 1.0 / 60.0) == 0.0);
    const double v0 = slideOnLedge(0.0, 5000.0, 2000.0, 1.0, 0.8, 1.0 / 60.0);
    CHECK(v0 < 0.0);  // the window speeds up to the right: the load lags behind, to the left
    double v = v0;
    for (int i = 0; i < 120 && v != 0.0; ++i) v = slideOnLedge(v, 0.0, 2000.0, 1.0, 0.8, 1.0 / 60.0);
    CHECK(v == 0.0);
    CHECK(slideOnLedge(0.0, 9000.0, 0.0, 1.0, 0.8, 1.0 / 60.0) < 0.0);  // nothing presses it: no grip at all

    SceneSnapshot snap;
    snap.revision = 1;
    snap.desktopValid = true;
    snap.desktopToken = 1;
    snap.monitors = {{"M0", {0, 0, 1280, 720}, {0, 0, 1280, 720}, 1.0f, 60, true, true}};
    WindowGeom w;
    w.id = {900, 1}; w.bounds = {200, 160, 800, 300}; w.zOrder = 0;
    snap.windows = {w};
    PerformancePolicy perf;
    perf.configure(QualityLevel::High, 60, false);
    EffectsSimulation sim(41);
    EffectLayerConfig snow{EffectId::E01_WinterSnow, true, descriptorOf(EffectId::E01_WinterSnow).defaults};
    snow.params.density = 1.0;
    snow.params.speed = 1.6;
    snow.params.meltRate = 0.0;
    snow.params.cursorInteraction = false;
    sim.setEffectiveLayers({snow}, false, false);
    for (int f = 0; f < 900; ++f) sim.update(1.0 / 60.0, snap, {}, perf);
    snow.params.density = 0.0;  // no new snow: watch only what is on the window
    sim.setEffectiveLayers({snow}, false, false);
    for (int f = 0; f < 600; ++f) sim.update(1.0 / 60.0, snap, {}, perf);  // let the air clear

    const auto bankOf = [&]() -> const SnowBankState* {
        for (const auto& b : sim.snowBanks()) if (b.surface == w.id) return &b;
        return nullptr;
    };
    const auto massBetween = [&](double x0, double x1) {
        double m = 0.0;
        if (const auto* b = bankOf())
            for (std::size_t i = 0; i < b->mass.size(); ++i) {
                const double x = b->originX + (double(i) + 0.5) * b->binWidthPx;
                if (x >= x0 && x < x1) m += b->mass[i];
            }
        return m;
    };
    const double m0 = massBetween(0, 2000);
    CHECK(m0 > 50.0);
    int rev = 2;

    // 1. A steady drag: the layer rides along, nothing falls.
    snap.windows[0].vx = 120.0;
    for (int f = 0; f < 60; ++f) {
        snap.revision = rev++;
        snap.windows[0].bounds.x += 2.0;
        sim.update(1.0 / 60.0, snap, {}, perf);
    }
    snap.windows[0].vx = 0.0;
    CHECK(massBetween(0, 2000) > m0 * 0.97);
    if (const auto* b = bankOf()) {
        CHECK(b->slideX >= 0.0 && b->slideX < b->binWidthPx);
        CHECK(std::abs(b->originX - (snap.windows[0].bounds.x + b->slideX)) < 1e-6);
    }

    // 2. A sharp start to the right: the layer lags, and what passes the left end falls off.
    const auto shed0 = sim.shedDeposits();
    snap.windows[0].ax = 9000.0;
    for (int f = 0; f < 8; ++f) {
        snap.revision = rev++;
        snap.windows[0].vx += 150.0;
        snap.windows[0].bounds.x += snap.windows[0].vx / 60.0;
        sim.update(1.0 / 60.0, snap, {}, perf);
    }
    snap.windows[0].ax = 0.0;
    snap.windows[0].vx = 0.0;
    for (int f = 0; f < 30; ++f) sim.update(1.0 / 60.0, snap, {}, perf);
    CHECK(sim.shedDeposits() > shed0);
    const double m1 = massBetween(0, 2000);
    CHECK(m1 < m0 * 0.97 && m1 > 0.0);

    // 3. Pulling the left edge in keeps the rest where it is on screen; only the cut part falls.
    const double left = snap.windows[0].bounds.x, right = snap.windows[0].bounds.right();
    const double keptBefore = massBetween(left + 200.0, right - 20.0);
    snap.revision = rev++;
    snap.windows[0].bounds.x += 160.0;
    snap.windows[0].bounds.w -= 160.0;
    sim.update(1.0 / 60.0, snap, {}, perf);
    const double keptAfter = massBetween(left + 200.0, right - 20.0);
    CHECK(std::abs(keptAfter - keptBefore) <= keptBefore * 0.06 + 1.0);
    CHECK(massBetween(left - 50.0, left + 150.0) < 1.0);

    // 4. The window drops faster than snow can follow: the band takes off, and lands on it again once it stops.
    for (int f = 0; f < 240; ++f) sim.update(1.0 / 60.0, snap, {}, perf);
    const double beforeDrop = massBetween(0, 2000);
    CHECK(beforeDrop > 10.0);
    snap.windows[0].ay = 9000.0;
    snap.windows[0].vy = 300.0;
    for (int f = 0; f < 4; ++f) {
        snap.revision = rev++;
        snap.windows[0].bounds.y += 8.0;
        sim.update(1.0 / 60.0, snap, {}, perf);
    }
    CHECK(massBetween(0, 2000) < beforeDrop * 0.2);
    int flying = 0;
    for (const auto& p : sim.particlePool())
        if (p.active && p.fling > 0.0) { ++flying; CHECK(std::isfinite(p.x) && std::isfinite(p.y)); }
    CHECK(flying > 10);
    snap.windows[0].ay = 0.0;
    snap.windows[0].vy = 0.0;
    snap.revision = rev++;
    for (int f = 0; f < 180; ++f) sim.update(1.0 / 60.0, snap, {}, perf);
    CHECK(massBetween(0, 2000) > beforeDrop * 0.3);  // caught again by the window it left

    // 5. Closing the window drops its snow from where it lay.
    int activeBefore = 0;
    for (const auto& p : sim.particlePool()) activeBefore += p.active ? 1 : 0;
    snap.revision = rev++;
    snap.windows.clear();
    sim.update(1.0 / 60.0, snap, {}, perf);
    int activeAfter = 0;
    for (const auto& p : sim.particlePool()) activeAfter += p.active ? 1 : 0;
    CHECK(bankOf() == nullptr);
    CHECK(activeAfter > activeBefore);
}

TEST(effects_snowballs_roll_merge_stack_and_fall) {
    using namespace mc::effects;
    // Contact rule
    CHECK(classifySnowballContact(10, 9, false, false, 10, 0) == SnowballContact::Merge);
    CHECK(classifySnowballContact(14, 8, false, false, 14, 0) == SnowballContact::Climb);
    CHECK(classifySnowballContact(14, 8, true, false, 10, 1) == SnowballContact::Climb);   // third ball: the head
    CHECK(classifySnowballContact(14, 8, true, false, 9, 2) == SnowballContact::Bump);     // snowman complete
    CHECK(classifySnowballContact(14, 3, false, false, 14, 0) == SnowballContact::Bump);   // too small to climb
    CHECK(classifySnowballContact(14, 12, true, false, 14, 0) == SnowballContact::Climb);  // a rider blocks merging

    SceneSnapshot snap;
    snap.revision = 1;
    snap.desktopValid = true;
    snap.desktopToken = 1;
    snap.monitors = {{"M0", {0, 0, 1280, 720}, {0, 0, 1280, 720}, 1.0f, 60, true, true}};
    WindowGeom w;
    w.id = {800, 1}; w.bounds = {200, 160, 800, 300}; w.zOrder = 0;
    snap.windows = {w};
    PerformancePolicy perf;
    perf.configure(QualityLevel::High, 60, false);
    EffectsSimulation sim(21);
    EffectLayerConfig snow{EffectId::E01_WinterSnow, true, descriptorOf(EffectId::E01_WinterSnow).defaults};
    snow.params.density = 1.0;
    snow.params.speed = 1.6;
    snow.params.meltRate = 0.0;
    snow.params.cursorInteraction = true;
    sim.setEffectiveLayers({snow}, false, false);
    for (int f = 0; f < 900; ++f) sim.update(1.0 / 60.0, snap, {}, perf);

    // A slow pointer sweep along the window's snow rolls a ball that grows as it goes.
    for (int f = 0; f < 120; ++f)
        sim.update(1.0 / 60.0, snap, {300.0 + f * 2.0, 156.0, true, false, false}, perf);
    double maxR = 0.0;
    bool onWindow = false;
    for (const auto& b : sim.snowballs()) {
        CHECK(std::isfinite(b.x) && std::isfinite(b.y) && b.radius > 0.0);
        if (!b.falling && b.surface == w.id) { onWindow = true; maxR = std::max(maxR, b.radius); }
    }
    CHECK(onWindow);
    CHECK(maxR > 3.6);
    CHECK(int(sim.snowballs().size()) <= kHardMaxSnowballsGlobal);

    // A quick drag throws loose balls off; they land (or break) below within a few seconds. (No new balls form meanwhile.)
    snow.params.accumulation = false;
    sim.setEffectiveLayers({snow}, false, false);
    snap.windows[0].vx = 1000.0;
    for (int f = 0; f < 40; ++f) {
        snap.revision = 2 + f;
        snap.windows[0].bounds.x += 1000.0 / 60.0;
        sim.update(1.0 / 60.0, snap, {}, perf);
    }
    snap.revision = 100;
    snap.windows[0].vx = 0.0;
    for (int f = 0; f < 240; ++f) sim.update(1.0 / 60.0, snap, {}, perf);
    for (const auto& b : sim.snowballs()) {
        CHECK(!b.falling);
        bool rider = false;
        for (const auto& o : sim.snowballs()) if (o.below == b.id) rider = true;
        CHECK(!(b.below == 0 && !rider && b.surface == w.id));  // no loose ball stayed on the shaken window
    }

    // Closing the window drops everything; clearing resets.
    sim.clearRuntimeDeposits();
    CHECK(sim.snowballs().empty());
}

TEST(effects_rain_fills_water_at_the_bottom_and_drains) {
    using namespace mc::effects;
    SceneSnapshot snap;
    snap.revision = 1;
    snap.desktopValid = true;
    snap.desktopToken = 1;
    snap.monitors = {{"M0", {0, 0, 1280, 720}, {0, 0, 1280, 720}, 1.0f, 60, true, true}};
    PerformancePolicy perf;
    perf.configure(QualityLevel::High, 60, false);
    EffectsSimulation sim(31);
    EffectLayerConfig rain{EffectId::E07_Rain, true, descriptorOf(EffectId::E07_Rain).defaults};
    rain.params.density = 1.0;
    sim.setEffectiveLayers({rain}, false, false);
    bool sawRipple = false;
    for (int f = 0; f < 420; ++f) {
        sim.update(1.0 / 60.0, snap, {}, perf);
        if (!sim.waterRipples().empty()) sawRipple = true;
        CHECK(int(sim.waterRipples().size()) <= kHardMaxWaterRipplesGlobal);
    }
    CHECK(sawRipple);
    CHECK(sim.groundWater().size() == 1);
    if (!sim.groundWater().empty()) {
        CHECK(sim.groundWater()[0].level > 0.5 && sim.groundWater()[0].level <= 1.0);
    }
    const auto pkt = sim.buildRenderPacket(snap);
    CHECK(pkt.groundWater.size() == 1);

    // Rain off: the water drains away and nothing is left behind.
    sim.setEffectiveLayers({}, false, false);
    for (int f = 0; f < 60 * 20; ++f) sim.update(1.0 / 60.0, snap, {}, perf);
    CHECK(sim.groundWater().empty());
    CHECK(sim.waterRipples().empty());
}

TEST(effects_window_layering_masks) {
    using namespace mc::effects;
    SceneSnapshot snap;
    snap.monitors = {{"M0", {0, 0, 1000, 800}, {0, 0, 1000, 760}, 1.0f, 60, true, true}};
    WindowGeom a; a.id = {1, 1}; a.bounds = {100, 100, 300, 200}; a.zOrder = 0; a.focused = true;
    WindowGeom b; b.id = {2, 1}; b.bounds = {300, 200, 400, 300}; b.zOrder = 1;
    WindowGeom m; m.id = {3, 1}; m.bounds = {0, 0, 0, 0}; m.minimized = true;
    WindowGeom tb; tb.id = {4, 1}; tb.bounds = {0, 760, 1000, 40}; tb.isTaskbar = true; tb.focused = true;
    snap.windows = {a, b, m, tb};

    CHECK(layeringHoles(snap, WindowLayering::OverWindows).empty());
    CHECK(layeringHoles(snap, WindowLayering::BehindWindows).size() == 3);  // minimized skipped, taskbar kept
    const auto focusHoles = layeringHoles(snap, WindowLayering::BehindFocused);
    CHECK(focusHoles.size() == 1 && focusHoles[0] == a.bounds);              // focused app window only

    // Region = area minus holes: disjoint, outside every hole, and the areas add up.
    const Rect area{0, 0, 1000, 800};
    const auto holes = layeringHoles(snap, WindowLayering::BehindWindows);
    const auto rects = visibleRegionRects(area, holes);
    double sum = 0.0;
    for (std::size_t i = 0; i < rects.size(); ++i) {
        const auto& r = rects[i];
        CHECK(!r.empty());
        sum += r.w * r.h;
        for (const auto& h : holes) CHECK(!r.intersects(h));
        for (std::size_t j = i + 1; j < rects.size(); ++j) CHECK(!r.intersects(rects[j]));
    }
    // union of holes: 300*200 + 400*300 - overlap(100*100) + 1000*40
    CHECK_NEAR(sum, 1000.0 * 800.0 - (60000.0 + 120000.0 - 10000.0 + 40000.0), 1e-6);
    CHECK(rects.size() <= 12);  // repeated bands merge
    // No holes: the area itself.
    const auto whole = visibleRegionRects(area, {});
    CHECK(whole.size() == 1 && whole[0] == area);
    // A hole covering everything leaves nothing.
    CHECK(visibleRegionRects(area, {{-10, -10, 2000, 2000}}).empty());
}

TEST(effects_items_ride_and_follow_the_pointer) {
    using namespace mc::effects;
    SceneSnapshot snap;
    snap.revision = 1;
    snap.desktopValid = true;
    snap.desktopToken = 1;
    snap.monitors = {{"M0", {0, 0, 1280, 720}, {0, 0, 1280, 720}, 1.0f, 60, true, true}};
    PerformancePolicy perf;
    perf.configure(QualityLevel::High, 60, false);
    EffectsSimulation sim(41);
    EffectLayerConfig sakura{EffectId::E04_Sakura, true, descriptorOf(EffectId::E04_Sakura).defaults};
    sakura.params.density = 1.0;
    sakura.params.speed = 1.6;
    sakura.params.cursorInteraction = true;
    sim.setEffectiveLayers({sakura}, false, false);

    // A still pointer catches petals on its tip and arrow edge, never more than the cap.
    int maxPerched = 0;
    for (int f = 0; f < 60 * 40; ++f) {
        sim.update(1.0 / 60.0, snap, {640.0, 360.0, true, false, false}, perf);
        maxPerched = std::max(maxPerched, sim.perchedOnCursorCount());
    }
    CHECK(maxPerched > 0 && maxPerched <= 8);
    // While resting they move with the pointer.
    sim.update(1.0 / 60.0, snap, {650.0, 362.0, true, false, false}, perf);
    const auto pkt = sim.buildRenderPacket(snap);
    for (const auto& p : pkt.particles) {
        if (!p.perched) continue;
        CHECK(std::abs(p.x - (650.0 + p.perchDx)) < 1e-6 && std::abs(p.y - (362.0 + p.perchDy)) < 1e-6);
        CHECK(p.perchDx > -2.5 && p.perchDx < 13.5);
    }
    // A flick throws them off: none left on the pointer, and they fly the flick's way.
    for (int f = 0; f < 6; ++f) sim.update(1.0 / 60.0, snap, {650.0 + 30.0 * (f + 1), 362.0, true, false, false}, perf);
    CHECK(sim.perchedOnCursorCount() == 0);

    // Wake: a sweep across falling petals carries the ones near its path along.
    EffectsSimulation calm(42);
    calm.setEffectiveLayers({sakura}, false, false);
    for (int f = 0; f < 60 * 10; ++f) calm.update(1.0 / 60.0, snap, {}, perf);
    int carried = 0;
    double cx = 100.0;
    for (int f = 0; f < 40; ++f) {
        cx += 25.0;  // 1500 px/s to the right along y = 300
        calm.update(1.0 / 60.0, snap, {cx, 300.0, true, false, false}, perf);
    }
    for (const auto& p : calm.particlePool())
        if (p.active && !p.perched && std::abs(p.y - 300.0) < 60.0 && p.x < cx && p.vx > 200.0) ++carried;
    CHECK(carried > 0);
    for (const auto& p : calm.particlePool())
        if (p.active) CHECK(std::isfinite(p.x) && std::isfinite(p.vx) && std::abs(p.omega) <= 9.0 + 1e-9);

    // Interaction off: nothing ever rests on the pointer.
    EffectsSimulation off(43);
    sakura.params.cursorInteraction = false;
    off.setEffectiveLayers({sakura}, false, false);
    for (int f = 0; f < 60 * 20; ++f) {
        off.update(1.0 / 60.0, snap, {640.0, 360.0, true, false, false}, perf);
        CHECK(off.perchedOnCursorCount() == 0);
    }
}

TEST(effects_paced_sync_interval) {
    using mc::effects::pacedSyncInterval;
    CHECK(pacedSyncInterval(240.0, 60) == 4);
    CHECK(pacedSyncInterval(239.76, 60) == 4);
    CHECK(pacedSyncInterval(120.0, 60) == 2);
    CHECK(pacedSyncInterval(59.94, 60) == 1);
    CHECK(pacedSyncInterval(60.0, 120) == 1);   // slower than the cap: every refresh
    CHECK(pacedSyncInterval(240.0, 120) == 2);
    CHECK(pacedSyncInterval(144.0, 144) == 1);
    CHECK(pacedSyncInterval(143.9, 144) == 1);
    CHECK(pacedSyncInterval(240.0, 240) == 1);
    CHECK(pacedSyncInterval(360.0, 180) == 2);
    CHECK(pacedSyncInterval(240.0, 144) == 0);  // 1.67: the timer paces
    CHECK(pacedSyncInterval(240.0, 180) == 0);
    CHECK(pacedSyncInterval(60.0, 240) == 1);   // slower monitor: every refresh
    CHECK(pacedSyncInterval(144.0, 60) == 0);   // 2.4: no whole number, the timer paces
    CHECK(pacedSyncInterval(165.0, 60) == 0);
    CHECK(pacedSyncInterval(75.0, 60) == 0);    // would be 75 FPS, over the cap
    CHECK(pacedSyncInterval(240.0, 30) == 0);   // 8 is more than DXGI allows
    CHECK(pacedSyncInterval(0.0, 60) == 0);     // not measured yet
}

TEST(effects_hanging_lanterns_on_every_monitor) {
    using namespace mc::effects;
    SceneSnapshot snap;
    snap.revision = 1;
    snap.desktopValid = true;
    snap.desktopToken = 1;
    snap.monitors = {{"M0", {0, 0, 1920, 1080}, {0, 0, 1920, 1040}, 1.0f, 60, true, true},
                     {"M1", {1920, 0, 2560, 1440}, {1920, 0, 2560, 1400}, 1.25f, 60, false, true}};
    PerformancePolicy perf;
    perf.configure(QualityLevel::High, 60, false);
    for (EffectId id : {EffectId::E27_MidAutumn, EffectId::E26_VietnameseTet}) {
        EffectsSimulation sim(5);
        EffectLayerConfig layer{id, true, descriptorOf(id).defaults};
        sim.setEffectiveLayers({layer}, false, false);
        for (int f = 0; f < 10; ++f) sim.update(1.0 / 60.0, snap, {}, perf);
        int on[2] = {0, 0};
        for (const auto& e : sim.buildRenderPacket(snap).entities) {
            if (e.kind != EntityKind::StarLantern && e.kind != EntityKind::TetLantern) continue;
            if (!e.visible || e.monitorIndex < 0 || e.monitorIndex > 1) continue;
            ++on[e.monitorIndex];
            const Rect& wa = snap.monitors[e.monitorIndex].workArea;
            CHECK(e.x > wa.x && e.x < wa.right());
        }
        CHECK(on[0] >= 2);
        CHECK(on[0] == on[1]);
    }
}

TEST(effects_distinct_botanical_profiles_and_all_45_effects_bounded) {
    using namespace mc::effects;
    SceneSnapshot snap;
    snap.revision = 1;
    snap.desktopValid = true;
    snap.desktopToken = 1;
    snap.monitors = {{"M0", {0, 0, 1280, 720}, {0, 0, 1280, 680}, 1.0f, 60, true, true}};
    WindowGeom w;
    w.id = {500, 1}; w.bounds = {160, 220, 640, 260}; w.zOrder = 0; w.focused = true;
    snap.windows = {w};

    PerformancePolicy perf;
    perf.configure(QualityLevel::High, 60, false);

    // Verify E02 Golden Mai produces distinct whole+petal sprites and discrete deposits (not snowbanks).
    {
        EffectsSimulation sim(77);
        EffectLayerConfig mai{EffectId::E02_GoldenMai, true, descriptorOf(EffectId::E02_GoldenMai).defaults};
        mai.params.density = 1.0; mai.params.speed = 1.4;
        sim.setEffectiveLayers({mai}, false, false);
        bool sawWhole = false, sawPetal = false;
        for (int f = 0; f < 240; ++f) {
            sim.update(1.0 / 60.0, snap, {480, 350, true, false, false}, perf);
            for (const auto& p : sim.particlePool()) {
                if (!p.active) continue;
                if (p.sprite == SpriteKind::GoldenMaiWhole) sawWhole = true;
                if (p.sprite == SpriteKind::GoldenMaiPetal) sawPetal = true;
            }
        }
        CHECK(sawWhole && sawPetal);
        CHECK(sim.snowBanks().empty());
        CHECK(!sim.discreteDeposits().empty());
    }

    // Verify every single effect E01..E45 runs cleanly with finite coordinates, bounded pools, and zero NaN on coincident cursor.
    for (int id = 1; id <= 45; ++id) {
        EffectsSimulation sim(1000u + std::uint32_t(id));
        EffectLayerConfig layer{EffectId(id), true, descriptorOf(EffectId(id)).defaults};
        layer.params.density = 0.8;
        sim.setEffectiveLayers({layer}, false, true);
        // Simulate a 10-second post-sleep clock jump: must cap to kMaxStepsPerTick (PHY-01)
        const int steps = sim.update(10.0, snap, {480, 350, true, true, false}, perf);
        CHECK(steps == EffectsSimulation::kMaxStepsPerTick);
        for (int f = 0; f < 20; ++f) {
            sim.update(1.0 / 60.0, snap, {480, 350, true, false, false}, perf);
        }
        CHECK(sim.activeParticleCount() <= kHardMaxParticlesGlobal);
        CHECK(sim.activeDepositCount() <= kHardMaxDepositsGlobal);
        for (const auto& p : sim.particlePool()) {
            if (!p.active) continue;
            CHECK(std::isfinite(p.x) && std::isfinite(p.y) && std::isfinite(p.vx) && std::isfinite(p.vy));
        }
        // Reduce Motion must unconditionally disable thunderstorm lightning glow (M-11, T18)
        if (EffectId(id) == EffectId::E10_Thunderstorm) {
            layer.params.flashOptIn = true;
            sim.setEffectiveLayers({layer}, true, false);
            for (int f = 0; f < 30; ++f) sim.update(1.0 / 60.0, snap, {}, perf);
            CHECK(sim.buildRenderPacket(snap).ambient.stormGlow == 0.0);
        }
    }
}

TEST(effects_event_theme_building_blocks_bounded_every_style) {
    using namespace mc::effects;
    SceneSnapshot snap;
    snap.revision = 1;
    snap.desktopValid = true;
    snap.desktopToken = 1;
    snap.monitors = {{"M0", {0, 0, 1280, 720}, {0, 0, 1280, 680}, 1.0f, 60, true, true}};
    WindowGeom w;
    w.id = {500, 1}; w.bounds = {160, 220, 640, 260}; w.zOrder = 0; w.focused = true;
    snap.windows = {w};
    PerformancePolicy perf;
    perf.configure(QualityLevel::High, 60, false);

    // Every effect E01..E57 and every style of it: bounded pools, finite state, no entity runaway.
    for (int id = 1; id <= kEffectCount; ++id) {
        const int styles = std::max(1, styleCountOf(EffectId(id)));
        for (int s = 0; s < styles; ++s) {
            EffectsSimulation sim(2000u + std::uint32_t(id * 31 + s));
            EffectLayerConfig layer{EffectId(id), true, descriptorOf(EffectId(id)).defaults};
            layer.params.density = 1.0;
            layer.params.style = std::uint8_t(s);
            sim.setEffectiveLayers({layer}, false, true);
            sim.setBanner("Ch\xC3\xBA" "c m\xE1\xBB\xAB" "ng", 90);
            sim.setAudioLevel(0.8);
            CHECK(sim.update(10.0, snap, {480, 350, true, true, false}, perf) == EffectsSimulation::kMaxStepsPerTick);
            for (int f = 0; f < 600; ++f) sim.update(1.0 / 60.0, snap, {480, 350, true, false, false}, perf);
            CHECK(sim.activeParticleCount() <= kHardMaxParticlesGlobal);
            CHECK(sim.activeEntityCount() <= kHardMaxEntitiesGlobal);
            CHECK(sim.fireworkBurstsLastSecond(0) <= 3);
            for (const auto& p : sim.particlePool()) {
                if (!p.active) continue;
                CHECK(std::isfinite(p.x) && std::isfinite(p.y) && std::isfinite(p.vx) && std::isfinite(p.vy));
            }
            const RenderPacket pkt = sim.buildRenderPacket(snap);
            for (const auto& e : pkt.entities) CHECK(std::isfinite(e.x) && std::isfinite(e.y) && std::isfinite(e.tilt));
            CHECK(pkt.ambient.atmosphere[0] <= 0.15 + 1e-9);
            CHECK(pkt.ambient.glitch == 0.0);  // glitch needs flashOptIn
        }
    }

    // E46: rockets climb and open; never more than 3 bursts per second per monitor; Reduce Motion: twinkles only.
    {
        EffectsSimulation sim(9);
        EffectLayerConfig fw{EffectId::E46_Fireworks, true, descriptorOf(EffectId::E46_Fireworks).defaults};
        fw.params.density = 1.0;
        sim.setEffectiveLayers({fw}, false, false);
        int maxBursts = 0;
        bool sawSpark = false;
        for (int f = 0; f < 1200; ++f) {
            sim.update(1.0 / 60.0, snap, {}, perf);
            maxBursts = std::max(maxBursts, sim.fireworkBurstsLastSecond(0));
            for (const auto& p : sim.particlePool()) if (p.active && p.role == RoleSpark) sawSpark = true;
        }
        CHECK(sawSpark);
        CHECK(maxBursts >= 1 && maxBursts <= 3);
        sim.setEffectiveLayers({fw}, true, false);
        for (int f = 0; f < 600; ++f) sim.update(1.0 / 60.0, snap, {}, perf);
        bool rocket = false;
        for (const auto& p : sim.particlePool()) if (p.active && (p.role == RoleRocket || p.role == RoleSpark)) rocket = true;
        CHECK(!rocket);
    }

    // E55: a greeting shows, then hides by itself; a countdown under an hour stays.
    {
        EffectsSimulation sim(3);
        EffectLayerConfig b{EffectId::E55_TextBanner, true, descriptorOf(EffectId::E55_TextBanner).defaults};
        b.params.style = std::uint8_t(BannerStyle::Greeting);
        sim.setEffectiveLayers({b}, false, false);
        sim.setBanner("Hello", -1);
        for (int f = 0; f < 120; ++f) sim.update(1.0 / 60.0, snap, {}, perf);
        CHECK(sim.buildRenderPacket(snap).banner.alpha > 0.5);
        for (int f = 0; f < 60 * 14; ++f) sim.update(1.0 / 60.0, snap, {}, perf);
        CHECK(sim.buildRenderPacket(snap).banner.alpha < 0.05);
        b.params.style = std::uint8_t(BannerStyle::Countdown);
        sim.setEffectiveLayers({b}, false, false);
        sim.setBanner("2027", 1800);
        for (int f = 0; f < 60 * 20; ++f) sim.update(1.0 / 60.0, snap, {}, perf);
        const auto pkt = sim.buildRenderPacket(snap);
        CHECK(pkt.banner.countdown && pkt.banner.remainingSec == 1800 && pkt.banner.alpha > 0.9);
    }

    // E51: decor stands on the window top, clear of the caption buttons, and springs in.
    {
        EffectsSimulation sim(5);
        EffectLayerConfig d{EffectId::E51_LedgeDecor, true, descriptorOf(EffectId::E51_LedgeDecor).defaults};
        sim.setEffectiveLayers({d}, false, false);
        for (int f = 0; f < 180; ++f) sim.update(1.0 / 60.0, snap, {}, perf);
        int n = 0;
        for (const auto& e : sim.buildRenderPacket(snap).entities) {
            if (e.kind != EntityKind::LedgeDecor || !e.visible) continue;
            ++n;
            CHECK(e.y == w.bounds.y);
            CHECK(e.x >= w.bounds.x + 24.0 - 1e-6 && e.x <= w.bounds.right() - 140.0 + 1e-6);
            CHECK(e.appear > 0.9 && e.appear < 1.2);
        }
        CHECK(n >= 1);
    }
}

TEST(effects_decor_model_roundtrip_clamps_and_hit) {
    using namespace mc::effects;
    CHECK(normalizeAngleDeg(190.0) == -170.0);
    CHECK(normalizeAngleDeg(-180.0) == -180.0);
    CHECK(normalizeAngleDeg(540.0) == -180.0);
    CHECK(normalizeAngleDeg(45.0) == 45.0);

    DecorDocument doc;
    DecorScene* s = decorSceneFor(doc, "int-christmas");
    CHECK(s != nullptr);
    CHECK(decorSceneFor(doc, "../evil") == nullptr);
    DecorItem a;
    a.id = nextDecorItemId(*s);
    a.sprite = SpriteKind::SantaClaus;
    a.fx = 0.25; a.fy = 0.75; a.sizeDip = 120.0; a.angleDeg = 30.0; a.flipX = true; a.monitor = "\\\\.\\DISPLAY1";
    s->items.push_back(a);
    DecorItem b;
    b.id = nextDecorItemId(*s);
    b.sprite = SpriteKind::Ornament;
    b.variant = 2;
    b.customAsset = "tex_0123456789abcdef";
    s->items.push_back(b);
    CHECK(b.id == 2);
    DecorDocument back;
    std::string err;
    CHECK(parseDecor(serializeDecor(doc), back, err));
    CHECK(back == doc);

    // Out-of-range fields are clamped; bad items dropped; bad files rejected.
    CHECK(parseDecor(R"({"schemaVersion":1,"scenes":[{"theme":"vn-tet","items":[
        {"id":1,"sprite":80,"x":4,"y":-1,"size":9000,"angle":725},
        {"id":2,"sprite":9999,"x":0.5,"y":0.5},
        {"id":3,"sprite":80,"x":0.5,"y":0.5,"texture":"..\\x.png"}]}]})", back, err));
    CHECK(back.scenes.size() == 1 && back.scenes[0].items.size() == 1);
    const DecorItem& c = back.scenes[0].items[0];
    CHECK(c.fx == 1.0 && c.fy == 0.0 && c.sizeDip == kDecorMaxSizeDip && c.angleDeg == 5.0);
    CHECK(!parseDecor("[]", back, err));
    CHECK(!parseDecor(R"({"schemaVersion":2,"scenes":[]})", back, err));
    CHECK(!parseDecor("{", back, err));

    // Caps: at most kMaxDecorItemsPerTheme items per scene are read.
    std::string big = R"({"schemaVersion":1,"scenes":[{"theme":"int-christmas","items":[)";
    for (int i = 1; i <= 100; ++i) big += (i > 1 ? "," : "") + std::string(R"({"id":)") + std::to_string(i) + R"(,"sprite":79,"x":0.5,"y":0.5})";
    big += "]}]}";
    CHECK(parseDecor(big, back, err));
    CHECK(back.scenes[0].items.size() == kMaxDecorItemsPerTheme);

    // Hit test follows the turn: a 100 px square turned 45 degrees covers its diagonal tips, not its old corners.
    DecorItem h;
    h.fx = 0.5; h.fy = 0.5; h.sizeDip = 100.0; h.angleDeg = 45.0;
    const mc::Rect mon{0, 0, 1000, 1000};
    CHECK(decorItemHit(h, mon, 1.0, 500, 500));
    CHECK(decorItemHit(h, mon, 1.0, 500, 455));
    CHECK(!decorItemHit(h, mon, 1.0, 542, 458));
    moveDecorItemTo(h, mon, 2000, -5);
    CHECK(h.fx == 1.0 && h.fy == 0.0);
}

TEST(effects_dynamic_rules_calendar_lunar_and_suppression) {
    using namespace mc::effects;
    CHECK(isVietnameseTetWindow(2026, 2, 17));
    CHECK(!isVietnameseTetWindow(2026, 7, 17));
    CHECK(isVietnameseMidAutumnWindow(2026, 9, 25));
    CHECK(!isVietnameseMidAutumnWindow(2026, 3, 10));

    DynamicRuleEngine engine;
    EffectsConfig cfg = defaultEffectsConfig();
    cfg.masterEnabled = true;
    cfg.automationEnabled = true;

    // Tet wins over time-of-day
    RuleContext ctx;
    ctx.wall = {2026, 2, 17, 20, 0};
    ctx.monotonicSec = 100.0;
    auto ev = engine.evaluate(cfg, ctx);
    CHECK(!ev.suppressed && ev.ruleMatched && ev.themeId == "vn-tet");
    CHECK(isVietnameseTetWindow(2040, 2, 12) && isVietnameseTetWindow(2040, 2, 10) && !isVietnameseTetWindow(2040, 2, 18));

    // Master off ALWAYS overrides automation (M-20)
    cfg.masterEnabled = false;
    ev = engine.evaluate(cfg, ctx);
    CHECK(ev.suppressed && !ev.ruleMatched);
    cfg.masterEnabled = true;

    // Overview suppression overrides automation (MC-02)
    ctx.suppressionMask = SuppressOverviewOpen;
    ev = engine.evaluate(cfg, ctx);
    CHECK(ev.suppressed && (ev.suppressionMask & SuppressOverviewOpen));

    // Manual override pauses automation
    ctx.suppressionMask = SuppressNone;
    cfg.manualOverride = true;
    ev = engine.evaluate(cfg, ctx);
    CHECK(!ev.suppressed && !ev.ruleMatched);
    cfg.manualOverride = false;

    // Explicit task completion triggers burst once, then respects monotonic cooldown (DYN-04)
    ctx.explicitTaskCompleted = true;
    ev = engine.evaluate(cfg, ctx);
    CHECK(ev.burstTriggered && ev.automatedEffect == EffectId::E29_NewYear);
    ctx.monotonicSec = 105.0;  // within 15 s cooldown
    ev = engine.evaluate(cfg, ctx);
    CHECK(!ev.burstTriggered);
}

static mc::effects::SolarDate SD(int y, int m, int d) { return {y, m, d}; }

TEST(event_calendar_vietnamese_lunar_and_rules) {
    using namespace mc::effects;
    CHECK(lunarToSolarVN({2026, 1, 1}) == SD(2026, 2, 17));
    CHECK(lunarToSolarVN({2025, 1, 1}) == SD(2025, 1, 29));
    CHECK(lunarToSolarVN({2027, 1, 1}) == SD(2027, 2, 6));
    CHECK(lunarToSolarVN({2025, 8, 15}) == SD(2025, 10, 6));
    CHECK(lunarToSolarVN({2026, 8, 15}) == SD(2026, 9, 25));
    CHECK(lunarToSolarVN({2040, 1, 1}) == SD(2040, 2, 12));
    // 2025 (At Ty) has a leap 6th month starting 25 Jul 2025 in the published Vietnamese calendar.
    CHECK(lunarToSolarVN({2025, 6, 1, true}) == SD(2025, 7, 25));
    CHECK(!lunarToSolarVN({2026, 6, 1, true}));
    // Every day 2024-2036 maps to a lunar day and back.
    int checked = 0;
    for (SolarDate d{2024, 1, 1}; d.year <= 2036; d = addDays(d, 1)) {
        const auto l = solarToLunarVN(d);
        CHECK(l.has_value());
        if (l) CHECK(lunarToSolarVN(*l) == d);
        ++checked;
    }
    CHECK(checked > 4700);
    // Tet day 1 for 2024-2036. The old hard-coded table copied China's dates (UTC+8); in 2030 the new moon falls at
    // 23:07 Hanoi time on 2 Feb, so Vietnam's Tet is 2 Feb 2030 (baolamdong.vn, lich am 02/02/2030) while China's is 3 Feb.
    constexpr SolarDate kTetDay1[] = {{2024, 2, 10}, {2025, 1, 29}, {2026, 2, 17}, {2027, 2, 6},  {2028, 1, 26},
                                      {2029, 2, 13}, {2030, 2, 2},  {2031, 1, 23}, {2032, 2, 11}, {2033, 1, 31},
                                      {2034, 2, 19}, {2035, 2, 8},  {2036, 1, 28}};
    for (const auto& d : kTetDay1) CHECK(lunarToSolarVN({d.year, 1, 1}) == d);
    // Mid-Autumn 15/8 (UTC+7). 2034 is one day before China's date for the same reason as Tet 2030.
    constexpr SolarDate kMid[] = {{2024, 9, 17}, {2025, 10, 6}, {2026, 9, 25}, {2027, 9, 15}, {2028, 10, 3},
                                  {2029, 9, 22}, {2030, 9, 12}, {2031, 10, 1}, {2032, 9, 19}, {2033, 9, 8},
                                  {2034, 9, 26}, {2035, 9, 16}, {2036, 10, 4}};
    for (const auto& d : kMid) CHECK(lunarToSolarVN({d.year, 8, 15}) == d);

    CHECK(easterSunday(2025) == SD(2025, 4, 20));
    CHECK(easterSunday(2026) == SD(2026, 4, 5));
    CHECK(easterSunday(2027) == SD(2027, 3, 28));
    CHECK(weekdayOf({2026, 12, 19}) == 6);  // a Saturday
    DateRule thanks{DateRuleKind::NthWeekday, 11, 1, 4, 4};
    CHECK(isActiveOn(thanks, {2026, 11, 26}) && !isActiveOn(thanks, {2026, 11, 19}));
    DateRule lastMon{DateRuleKind::NthWeekday, 5, 1, 1, -1};
    CHECK(isActiveOn(lastMon, {2026, 5, 25}) && !isActiveOn(lastMon, {2026, 5, 18}));
    DateRule tet{DateRuleKind::Lunar, 1, 1, 0, 1, 2, 5};
    CHECK(isActiveOn(tet, {2026, 2, 15}) && isActiveOn(tet, {2026, 2, 22}) && !isActiveOn(tet, {2026, 2, 23}));
    CHECK(!isActiveOn(tet, {2026, 2, 14}));
    CHECK(clampToMonth(2027, 2, 29) == SD(2027, 2, 28));
    CHECK(clampToMonth(2028, 2, 29) == SD(2028, 2, 29));
    CHECK(!solarToLunarVN({2300, 1, 1}));
    CHECK(nextOccurrence(tet, {2026, 3, 1}) == SD(2027, 2, 6));
    CHECK(nextOccurrence(tet, {2026, 2, 20}) == SD(2026, 2, 17));  // still inside this year's window
    // Kitchen Gods L(23/12) of lunar 2025 falls in Gregorian 2026: a window across the year boundary.
    DateRule ongTao{DateRuleKind::Lunar, 12, 23};
    CHECK(isActiveOn(ongTao, {2026, 2, 10}));
    DateRule xmas{DateRuleKind::Fixed, 12, 25, 0, 1, 1, 1};
    CHECK(isActiveOn(xmas, {2026, 12, 24}) && isActiveOn(xmas, {2026, 12, 26}) && !isActiveOn(xmas, {2026, 12, 27}));
    DateRule ny{DateRuleKind::Fixed, 1, 1, 0, 1, 1, 0};
    CHECK(isActiveOn(ny, {2026, 12, 31}) && isActiveOn(ny, {2027, 1, 1}));
    CHECK(nextOccurrence(ny, {2026, 12, 31}) == SD(2027, 1, 1));
    constexpr SolarDate tbl[] = {{2026, 11, 8}};
    DateRule diwali{DateRuleKind::Table, 1, 1, 0, 1, 2, 2, tbl, 1};
    CHECK(isActiveOn(diwali, {2026, 11, 6}) && !isActiveOn(diwali, {2026, 11, 11}) && !nextOccurrence(diwali, {2027, 1, 1}));
}

TEST(effects_themes_catalog_and_resolution) {
    using namespace mc::effects;
    const auto& cat = themeCatalog();
    CHECK(cat.size() >= 70);
    for (std::size_t i = 0; i < cat.size(); ++i) {
        const auto& t = cat[i];
        CHECK(t.layers.size() >= 1 && t.layers.size() <= kMaxPresetLayers);
        CHECK(std::string(t.nameVi).size() > 0 && std::string(t.nameEn).size() > 0 && std::string(t.emoji).size() > 0);
        CHECK(isSafeManagedAssetId(t.id));
        CHECK(!t.stickers.empty());
        for (std::size_t j = i + 1; j < cat.size(); ++j) CHECK(std::string(t.id) != cat[j].id);
        EffectsPreset pr;
        pr.id = t.id;
        pr.name = t.nameEn;
        pr.layers = t.layers;
        CHECK(validatePreset(pr).empty());
        for (const auto& l : t.layers) CHECK(l.params.style < styleCountOf(l.effectId));
        CHECK(themeById(t.id) == &t);
    }
    CHECK(themeById("nope") == nullptr);

    DynamicRuleEngine engine;
    EffectsConfig cfg = defaultEffectsConfig();
    cfg.masterEnabled = true;
    cfg.automationEnabled = true;
    RuleContext ctx;
    auto at = [&](int y, int m, int d, int h, int mi = 0) {
        ctx.wall = {y, m, d, h, mi, 0};
        return engine.evaluate(cfg, ctx);
    };
    CHECK(at(2026, 2, 17, 20).themeId == "vn-tet");
    CHECK(at(2026, 2, 16, 23, 30).themeId == "vn-tet-eve");  // Giao thua: 30 Tet, 23:00
    CHECK(at(2026, 2, 17, 0, 30).themeId == "vn-tet-eve");
    CHECK(at(2026, 2, 17, 1).themeId == "vn-tet");
    CHECK(at(2026, 12, 25, 10).themeId == "int-christmas");
    CHECK(at(2026, 12, 31, 17).themeId != "vn-new-year");
    {
        const auto ev = at(2026, 12, 31, 18);
        CHECK(ev.themeId == "vn-new-year");
        CHECK(ev.countdownTargetSec == localSeconds({2027, 1, 1, 0, 0, 0}));
        CHECK(ev.countdownTargetSec - localSeconds(ctx.wall) == 6 * 3600);
    }
    CHECK(at(2026, 9, 25, 12).themeId == "vn-mid-autumn");
    CHECK(at(2026, 9, 2, 12).themeId == "vn-national-day");
    CHECK(at(2026, 3, 17, 12).themeId.empty());  // St. Patrick's is off unless the user turns it on
    cfg.themeAuto.push_back({"int-st-patrick", true});
    CHECK(at(2026, 3, 17, 12).themeId == "int-st-patrick");
    cfg.themeAuto.push_back({"int-christmas", false});
    {
        const auto ev = at(2026, 12, 25, 10);
        CHECK(ev.themeId.empty() && ev.automatedEffect == EffectId::E28_Christmas);  // the old Christmas rule
    }
    // A birthday on Tet day wins over Tet; its label becomes the banner.
    PersonalEvent b;
    b.id = "b1";
    b.month = 2;
    b.day = 17;
    b.label = "Happy birthday, An";
    cfg.personalEvents.push_back(b);
    {
        const auto ev = at(2026, 2, 17, 20);
        CHECK(ev.themeId == "me-birthday" && ev.bannerText == "Happy birthday, An");
    }
    cfg.personalEvents[0].enabled = false;
    CHECK(at(2026, 2, 17, 20).themeId == "vn-tet");
    // 29 Feb birthdays show on 28 Feb in common years.
    cfg.personalEvents[0] = b;
    cfg.personalEvents[0].month = 2;
    cfg.personalEvents[0].day = 29;
    CHECK(at(2027, 2, 28, 9).themeId == "me-birthday");
    CHECK(at(2028, 2, 28, 9).themeId != "me-birthday");
    // Countdown: on from 24 h before until 1 h after.
    PersonalEvent cd;
    cd.id = "c1";
    cd.kind = PersonalEventKind::Countdown;
    cd.year = 2027;
    cd.month = 6;
    cd.day = 1;
    cd.hour = 9;
    cfg.personalEvents = {cd};
    CHECK(at(2027, 5, 31, 8).themeId != "me-countdown");
    {
        const auto ev = at(2027, 5, 31, 10);
        CHECK(ev.themeId == "me-countdown" && ev.countdownTargetSec == localSeconds({2027, 6, 1, 9, 0, 0}));
    }
    CHECK(at(2027, 6, 1, 9, 59).themeId == "me-countdown");
    CHECK(at(2027, 6, 1, 10, 0).themeId != "me-countdown");
    cfg.personalEvents.clear();
    // First-launch anniversary, bedtime, morning greeting.
    cfg.firstRunDate = "2026-07-10";
    CHECK(at(2026, 7, 10, 12).themeId != "me-first-launch");
    CHECK(at(2027, 7, 10, 12).themeId == "me-first-launch");
    CHECK(at(2029, 7, 10, 12).bannerText.find("3") != std::string::npos);
    cfg.bedtimeHour = 23;
    CHECK(at(2026, 7, 11, 23, 30).themeId == "weather-midnight");
    CHECK(at(2026, 7, 11, 22).themeId != "weather-midnight");
    cfg.bedtimeHour = 1;
    CHECK(at(2026, 7, 11, 2).themeId == "weather-midnight" && at(2026, 7, 11, 23).themeId != "weather-midnight");
    cfg.morningGreeting = true;
    ctx.morningGreetingDue = true;
    CHECK(at(2026, 7, 11, 8).themeId == "me-morning");
    ctx.morningGreetingDue = false;
    // Master off and manual override still win.
    cfg.masterEnabled = false;
    {
        const auto ev = at(2026, 2, 17, 20);
        CHECK(ev.suppressed && ev.themeId.empty());
    }
    cfg.masterEnabled = true;
    cfg.manualOverride = true;
    CHECK(at(2026, 2, 17, 20).themeId.empty());
    cfg.manualOverride = false;

    // Next dates for the theme cards.
    CHECK(themeNextDate(*themeById("vn-tet"), {2026, 12, 19}) == SD(2027, 2, 4));
    CHECK(themeNextDate(*themeById("int-christmas"), {2026, 12, 25}) == SD(2026, 12, 25));
    CHECK(!themeNextDate(*themeById("sky-aurora"), {2026, 12, 19}));
    CHECK(themeNextDate(*themeById("int-easter"), {2027, 1, 1}) == SD(2027, 3, 26));
    CHECK(themeNextDate(*themeById("int-thanksgiving"), {2026, 1, 1}) == SD(2026, 11, 26));
}

TEST(effects_compose_theme_layers) {
    using namespace mc::effects;
    EffectsConfig cfg = defaultEffectsConfig();
    RuleEvaluation ev;
    ev.ruleMatched = true;
    ev.themeId = "vn-tet";
    auto out = composeEffectiveLayers(cfg, ev);
    CHECK(out.size() == themeById("vn-tet")->layers.size());
    CHECK(out[0].effectId == EffectId::E02_GoldenMai);
    RuleEvaluation none;
    cfg.manualThemeIds = {"sky-aurora"};
    out = composeEffectiveLayers(cfg, none);
    CHECK(out.size() == 2 && out[0].effectId == EffectId::E15_Aurora && out[1].effectId == EffectId::E14_Stardust);
    // Several themes stack: the calendar's first, then the picked ones; a repeated layer is drawn once.
    cfg.manualThemeIds = {"sky-aurora", "vn-mid-autumn", "sky-aurora"};
    out = composeEffectiveLayers(cfg, ev);
    const std::size_t want = themeById("vn-tet")->layers.size() + 2 + themeById("vn-mid-autumn")->layers.size();
    CHECK(out.size() == want);
    CHECK(out[0].effectId == EffectId::E02_GoldenMai);
    CHECK(activeThemes(cfg, ev).size() == 3);
    cfg.manualThemeIds = {"vn-tet"};
    CHECK(composeEffectiveLayers(cfg, ev).size() == themeById("vn-tet")->layers.size());
    // Four big themes stay under the cap.
    cfg.manualThemeIds = {"vn-tet", "vn-tet-eve", "vn-mid-autumn", "vn-doan-ngo"};
    CHECK(composeEffectiveLayers(cfg, ev).size() <= kMaxEffectiveLayers);
    cfg.manualThemeIds.clear();
    out = composeEffectiveLayers(cfg, none);
    CHECK(out.size() == 1 && out[0].effectId == EffectId::E01_WinterSnow);
    // Cap: the user's layers plus cursor layers stay within kMaxEffectiveLayers.
    cfg.cursorLayers = {{EffectId::E42_CursorTrail, true, descriptorOf(EffectId::E42_CursorTrail).defaults},
                        {EffectId::E43_ClickRipple, true, descriptorOf(EffectId::E43_ClickRipple).defaults}};
    cfg.layers.clear();
    for (int i = 0; i < 8; ++i) cfg.layers.push_back({EffectId::E01_WinterSnow, true, descriptorOf(EffectId::E01_WinterSnow).defaults});
    CHECK(composeEffectiveLayers(cfg, none).size() == kMaxPresetLayers + 2);
    // A rule's single effect still works when no theme matched.
    RuleEvaluation rule;
    rule.ruleMatched = true;
    rule.automatedEffect = EffectId::E13_Fireflies;
    cfg.cursorLayers.clear();
    out = composeEffectiveLayers(cfg, rule);
    CHECK(out.size() == 1 && out[0].effectId == EffectId::E13_Fireflies);
}

TEST(control_center_layout_and_feel_presets) {
    using namespace mc::ui;
    const auto darkMica = makeThemePalette(true, true);
    CHECK(darkMica.dark && darkMica.mica && darkMica.windowBg.a == 0.0f);
    const auto lightSolid = makeThemePalette(false, false);
    CHECK(!lightSolid.dark && !lightSolid.mica && lightSolid.windowBg.a == 1.0f);

    const auto shell = layoutControlCenterShell(1380.0, 960.0, 1.5);
    CHECK(shell.sidebar.w > 250.0 && shell.sidebar.h == 960.0);
    CHECK(shell.viewport.x == shell.sidebar.right());
    CHECK(shell.contentColumn.x >= shell.viewport.x);
    CHECK(shell.contentColumn.right() <= shell.viewport.right());

    for (int i = 0; i < kControlCenterPageCount; ++i) {
        const Rect& r = shell.navItems[std::size_t(i)];
        CHECK(hitSidebarItem(shell, r.x + r.w * 0.5, r.y + r.h * 0.5) == i);
    }
    CHECK(hitSidebarItem(shell, shell.viewport.x + 20.0, shell.viewport.y + 20.0) == -1);

    CHECK_NEAR(clampScrollOffset(-50.0, 1200.0, 500.0), 0.0, 1e-9);
    CHECK_NEAR(clampScrollOffset(900.0, 1200.0, 500.0), 700.0, 1e-9);
    CHECK_NEAR(clampScrollOffset(100.0, 300.0, 500.0), 0.0, 1e-9);

    const Rect trk{100.0, 10.0, 200.0, 24.0};
    CHECK_NEAR(sliderValueFromX(trk, 50.0), 0.0, 1e-9);
    CHECK_NEAR(sliderValueFromX(trk, 200.0), 0.5, 1e-9);
    CHECK_NEAR(sliderValueFromX(trk, 400.0), 1.0, 1e-9);

    for (FeelPreset p : {FeelPreset::Snappy, FeelPreset::Balanced, FeelPreset::MacSmooth}) {
        const auto s = springsForFeel(p);
        CHECK(detectFeelPreset(s.entrance, s.exit) == p);
    }
    CHECK(detectFeelPreset({123.0, 0.5, 1.0, 0.0}, {456.0, 0.5, 1.0, 0.0}) == FeelPreset::Custom);
}

TEST(animation_config_serialize_roundtrip) {
    AnimationConfig a;
    a.dimOpacity = 0.42;
    a.blurEnabled = true;
    a.blurIntensity = 0.65;
    a.hoverScale = 1.06;
    a.takeoverWinTab = false;
    a.winKeyAlone = true;
    a.slideDesktopKeys = true;
    a.search = true;
    a.searchWithWinKey = true;
    a.capsLockOverview = true;
    a.touchpadGestures = true;
    a.appSwitcher = true;
    a.trafficLights = false;
    a.moveBetweenDesktops = false;
    a.entranceSpring = ui::springsForFeel(ui::FeelPreset::Snappy).entrance;
    a.exitSpring = ui::springsForFeel(ui::FeelPreset::Snappy).exit;
    a.hotkey = "Ctrl+Alt+M";
    a.appExposeHotkey = "Ctrl+Shift+Alt+Up";
    a.language = "vi";
    a.tilingHotkeys = true;
    a.sameAppCycleHotkey = true;
    a.hotCornerTopLeft = "overview";
    a.hotCornerTopRight = "appExpose";
    a.hotCornerBottomLeft = "showDesktop";
    a.hotCornerBottomRight = "off";
    a.focusDimmerEnabled = true;
    a.focusDimmerOpacity = 0.35;

    const std::string text = serializeAnimationConfig(a);
    AnimationConfig b;
    const auto errs = loadAnimationConfig(text, b);
    CHECK(errs.empty());
    CHECK_NEAR(b.dimOpacity, a.dimOpacity, 1e-6);
    CHECK(b.blurEnabled == a.blurEnabled);
    CHECK_NEAR(b.blurIntensity, a.blurIntensity, 1e-6);
    CHECK_NEAR(b.hoverScale, a.hoverScale, 1e-6);
    CHECK(b.takeoverWinTab == a.takeoverWinTab);
    CHECK(b.winKeyAlone == a.winKeyAlone);
    CHECK(b.slideDesktopKeys == a.slideDesktopKeys && b.search == a.search && b.searchWithWinKey == a.searchWithWinKey && b.capsLockOverview == a.capsLockOverview && b.touchpadGestures == a.touchpadGestures && b.appSwitcher == a.appSwitcher);
    CHECK(b.trafficLights == a.trafficLights);
    CHECK(b.moveBetweenDesktops == a.moveBetweenDesktops);
    CHECK_NEAR(b.entranceSpring.stiffness, a.entranceSpring.stiffness, 1e-6);
    CHECK_NEAR(b.exitSpring.stiffness, a.exitSpring.stiffness, 1e-6);
    CHECK(b.hotkey == a.hotkey);
    CHECK(b.appExposeHotkey == a.appExposeHotkey);
    CHECK(b.language == "vi");
    CHECK(b.tilingHotkeys == true);
    CHECK(b.sameAppCycleHotkey == true);
    CHECK(b.hotCornerTopLeft == "overview");
    CHECK(b.hotCornerTopRight == "appExpose");
    CHECK(b.hotCornerBottomLeft == "showDesktop");
    CHECK(b.hotCornerBottomRight == "off");
    CHECK(b.focusDimmerEnabled == true);
    CHECK_NEAR(b.focusDimmerOpacity, 0.35, 1e-6);

    // Semver check for manual GitHub update checker
    CHECK(ui::isNewerVersion("0.9.6", "v0.9.7"));
    CHECK(ui::isNewerVersion("0.9.6", "v0.10.0"));
    CHECK(ui::isNewerVersion("0.9.6", "1.0.0"));
    CHECK(!ui::isNewerVersion("0.9.6", "v0.9.6"));
    CHECK(!ui::isNewerVersion("1.0.0", "v0.9.9"));

    // Center tiling layout geometry
    const Rect work{0.0, 0.0, 2000.0, 1000.0};
    const Rect centered = layoutRect(TileLayout::Center, work);
    CHECK(std::string(tileLayoutName(TileLayout::Center)) == "Center");
    CHECK(centered.x > work.x && centered.right() < work.right());
    CHECK_NEAR(centered.cx(), work.cx(), 1.0);
    CHECK_NEAR(centered.cy(), work.cy(), 1.0);

    // Hotkey format round-trip
    Hotkey parsed;
    CHECK(parseHotkey("Ctrl+Shift+Alt+Down", parsed));
    CHECK(formatHotkey(parsed) == "Ctrl+Shift+Alt+Down");
    CHECK(parseHotkey("Win+Alt+F12", parsed));
    CHECK(formatHotkey(parsed) == "Alt+Win+F12");
    CHECK(formatHotkey({0, 'A'}).empty());
    CHECK(formatHotkey({0, 0x13}) == "Pause" && formatHotkey({1, 0x13}) == "Alt+Pause");

    // Type-to-Filter multi-token matching
    CHECK(ui::matchesWindowSearch(L"Visual Studio Code - app.cpp", L""));
    CHECK(ui::matchesWindowSearch(L"Visual Studio Code - app.cpp", L"code"));
    CHECK(ui::matchesWindowSearch(L"Visual Studio Code - app.cpp", L"CODE app"));
    CHECK(!ui::matchesWindowSearch(L"Visual Studio Code - app.cpp", L"chrome"));
    CHECK(isValidHotCornerAction("overview") && isValidHotCornerAction("showDesktop") && !isValidHotCornerAction("invalid"));

    // Same-app circular cycling & multi-monitor window projection
    CHECK(ui::nextCycleIndex(0, 0, false) == 0);
    CHECK(ui::nextCycleIndex(3, 0, false) == 1);
    CHECK(ui::nextCycleIndex(3, 2, false) == 0);
    CHECK(ui::nextCycleIndex(3, 0, true) == 2);
    const Rect fromMon{0.0, 0.0, 1920.0, 1040.0};
    const Rect toMon{1920.0, 0.0, 2560.0, 1400.0};
    const Rect projected = projectToMonitor({100.0, 100.0, 960.0, 520.0}, fromMon, toMon);
    CHECK(projected.x >= toMon.x && projected.right() <= toMon.right());
    CHECK(projected.y >= toMon.y && projected.bottom() <= toMon.bottom());
    CHECK_NEAR(projected.w, 1280.0, 2.0);
    CHECK_NEAR(projected.h, 700.0, 2.0);
}

// ---------- Search panel (ADR-021) ----------
TEST(search_key_is_taken_only_as_win_s) {
    using A = WinTabDetector::Action;
    constexpr std::uint32_t win = 0x5B, s = 0x53, shift = 0xA0, ctrl = 0xA2, alt = 0xA4;
    WinTabDetector d;
    const auto key = [&](std::uint32_t vk, bool down, bool on = true) { return d.onKey({vk, down}, false, on); };
    CHECK(key(s, true) == A::Pass && key(s, false) == A::Pass);
    CHECK(key(win, true) == A::Pass && key(s, true) == A::Search && key(s, true) == A::Swallow && key(s, false) == A::Swallow);
    CHECK(key(s, true) == A::Search);  // again while Win is still held
    CHECK(key(win, false) == A::Pass && key(s, true) == A::Swallow && key(s, false) == A::Swallow && key(s, true) == A::Pass && key(s, false) == A::Pass);
    for (const std::uint32_t m : {shift, ctrl, alt}) {
        CHECK(key(win, true) == A::Pass && key(m, true) == A::Pass && key(s, true) == A::Pass && key(s, false) == A::Pass);
        CHECK(key(m, false) == A::Pass && key(win, false) == A::Pass);
    }
    CHECK(key(win, true, false) == A::Pass && key(s, true, false) == A::Pass && key(s, false, false) == A::Pass);
    CHECK(d.onKey({s, true, true}, false, true) == A::Pass);  // synthetic
}

TEST(search_opens_on_a_lone_win_tap) {
    using A = WinTabDetector::Action;
    constexpr std::uint32_t win = 0x5B, s = 0x53, e = 0x45;
    WinTabDetector d(false, true);  // winKeyAlone is on as well: search goes first
    const auto key = [&](std::uint32_t vk, bool down, bool tap = true) { return d.onKey({vk, down}, false, true, tap); };
    CHECK(key(win, true) == A::Pass && key(win, true) == A::Pass && key(win, false) == A::SearchWinUp);
    CHECK(key(win, true) == A::Pass && key(e, true) == A::Pass && key(e, false) == A::Pass && key(win, false) == A::Pass);  // Win+E
    CHECK(key(win, true) == A::Pass && key(s, true) == A::Search && key(s, false) == A::Swallow && key(win, false) == A::Pass);  // once
    CHECK(key(win, true, false) == A::Pass && key(win, false, false) == A::TriggerWinUp);
    // Win+L, and the Win key-up goes to the lock screen.
    CHECK(key(win, true) == A::Pass && key(0x4C, true) == A::Pass);
    d.forgetKeys();
    CHECK(key(s, true) == A::Pass && key(s, false) == A::Pass);  // a plain S
    CHECK(key(win, true) == A::Pass && key(win, false) == A::SearchWinUp);
}

// ---------- open prev (ADR-022) ----------

TEST(session_file_round_trips_and_rejects_damage) {
    using namespace session;
    Snapshot s;
    s.savedAt = 1766700000;
    s.apps.push_back({"brave.x", "C:\\b\\brave.exe", "C:\\b\\brave.exe", "--profile-directory=Default --restore-last-session", 2453,
                      {{0xFEDCBA9876543210ull, {-2893, 47, 2906, 1766}, {-2165, 0, 1948, 1751}, false, true, "00ff"}, {7, {0, 0, 5, 5}, {0, 0, 5, 5}, true, false, ""}}});
    s.apps.push_back({"zalo", "C:\\Zalo \u1ec7.exe", "C:\\Zalo \u1ec7.exe", "", 0, {}});
    const std::string json = toJson(s);
    const auto r = fromJson(json);
    CHECK(r && r->savedAt == s.savedAt && r->apps.size() == 2);
    if (r) {
        const App& a = r->apps[0];
        CHECK(a.key == s.apps[0].key && a.exe == s.apps[0].exe && a.file == s.apps[0].file && a.args == s.apps[0].args && a.memoryMb == 2453);
        CHECK(a.windows.size() == 2 && a.windows[0].title == 0xFEDCBA9876543210ull && a.windows[0].rect == s.apps[0].windows[0].rect);
        CHECK(a.windows[0].restored == s.apps[0].windows[0].restored && a.windows[0].maximized && !a.windows[0].minimized && a.windows[0].desktop == "00ff");
        CHECK(a.windows[1].minimized && !a.windows[1].maximized && r->apps[1].windows.empty() && r->apps[1].exe == s.apps[1].exe);
    }
    CHECK(!fromJson("") && !fromJson("[]") && !fromJson("{\"version\":2,\"savedAt\":1,\"apps\":[]}"));
    CHECK(!fromJson(json.substr(0, json.size() / 2)));
    CHECK(!fromJson("{\"version\":1,\"savedAt\":1,\"apps\":[{\"key\":\"a\",\"exe\":\"a\",\"file\":\"\",\"args\":\"\",\"windows\":[]}]}"));  // nothing to start
    CHECK(!fromJson("{\"version\":1,\"savedAt\":1,\"apps\":[{\"key\":\"a\",\"exe\":\"a\",\"file\":\"a\",\"args\":\"\",\"windows\":[{\"title\":\"1\",\"rect\":[1,2,3],\"restored\":[1,2,3,4]}]}]}"));
    CHECK(titleHash(L"a") != titleHash(L"b") && titleHash(L"Đồ án") == titleHash(L"Đồ án"));
}

TEST(session_starts_browsers_first_and_heavy_apps_last) {
    using namespace session;
    std::vector<App> a{{"", "D:\\VS\\Code.exe", "x", "", 300, {}}, {"", "C:\\big\\tool.exe", "x", "", 4000, {}}, {"", "C:\\t\\Telegram.exe", "x", "", 200, {}},
                       {"", "C:\\e\\msedge.exe", "shell:AppsFolder\\music!App", "", 1900, {}}, {"", "C:\\b\\brave.exe", "C:\\b\\brave.exe", "", 2453, {}},
                       {"", "C:\\d\\Docker Desktop.exe", "x", "", 100, {}}, {"", "C:\\n\\notepad.exe", "x", "", 20, {}}};
    CHECK(isBrowser(a[4]) && !isBrowser(a[3]) && weightOf(a[3]) == Weight::Normal);  // YouTube Music, not Edge
    sortForStart(a);
    const char* order[] = {"C:\\b\\brave.exe", "C:\\n\\notepad.exe", "C:\\t\\Telegram.exe", "C:\\e\\msedge.exe", "C:\\d\\Docker Desktop.exe", "D:\\VS\\Code.exe", "C:\\big\\tool.exe"};
    for (std::size_t i = 0; i < a.size(); ++i) CHECK(a[i].exe == order[i]);
}

TEST(session_matches_windows_by_title_then_in_order) {
    using V = std::vector<std::uint64_t>;
    CHECK(session::matchWindows(V{1, 2, 3}, V{3, 9, 1}) == (std::vector<int>{2, 1, 0}));
    CHECK(session::matchWindows(V{1, 2}, V{5}) == (std::vector<int>{0, -1}));
    CHECK(session::matchWindows(V{1, 2}, V{2}) == (std::vector<int>{-1, 0}));
    CHECK(session::matchWindows(V{4, 4}, V{4, 4, 4}) == (std::vector<int>{0, 1}));
    CHECK(session::matchWindows({}, V{1}).empty());
    for (const wchar_t* yes : {L"open p", L"open prev", L"open previous session", L"open prev session"}) CHECK(session::isOpenPrevious(yes));
    for (const wchar_t* no : {L"", L"open", L"open ", L"open pr0", L"prev", L"open previous sessions"}) CHECK(!session::isOpenPrevious(no));
}

// ---------- three and four fingers (ADR-023) ----------

TEST(three_fingers_swipe_and_tap) {
    using K = TouchEvent::Kind;
    const auto at = [](int n, double x, double y) {
        std::vector<TouchContact> c;
        for (int i = 0; i < n; ++i) c.push_back({unsigned(i), x + i * 15.0, y});
        return c;
    };
    TouchpadGesture g;
    // up: begin once, moves carry the travel, one finger up ends it, the rest says nothing
    CHECK(g.feed(0.00, at(1, 10, 50)).kind == K::None && g.feed(0.01, at(3, 10, 50)).kind == K::None && g.feed(0.02, at(3, 10, 49)).kind == K::None);
    auto e = g.feed(0.03, at(3, 10, 47));
    CHECK(e.kind == K::SwipeBegin && std::abs(e.dy + 3) < 1e-9);
    e = g.feed(0.04, at(3, 10, 40));
    CHECK(e.kind == K::SwipeMove && std::abs(e.dy + 10) < 1e-9);
    CHECK(g.feed(0.05, at(2, 10, 38)).kind == K::SwipeEnd && g.feed(0.06, at(3, 10, 20)).kind == K::None && g.feed(0.07, {}).kind == K::None);
    // down
    g.feed(1.00, at(3, 10, 10));
    CHECK(g.feed(1.02, at(3, 10, 14)).kind == K::SwipeBegin && g.feed(1.03, {}).kind == K::SwipeEnd);
    // tap: fingers come and go one by one
    g.feed(2.00, at(1, 10, 10)); g.feed(2.02, at(2, 10, 10)); g.feed(2.04, at(3, 10, 10.5)); g.feed(2.10, at(3, 10, 10.6)); g.feed(2.12, at(1, 10, 10.6));
    CHECK(g.feed(2.14, {}).kind == K::Tap);
    // no tap: too long, moved, two or four fingers
    g.feed(3.00, at(3, 10, 10)); CHECK(g.feed(3.40, {}).kind == K::None);
    g.feed(4.00, at(3, 10, 10)); g.feed(4.05, at(3, 12.1, 10)); CHECK(g.feed(4.10, {}).kind == K::None);
    g.feed(5.00, at(2, 10, 10)); CHECK(g.feed(5.10, {}).kind == K::None);
    g.feed(6.00, at(3, 10, 10)); g.feed(6.02, at(4, 10, 10)); g.feed(6.04, at(3, 10, 10)); CHECK(g.feed(6.10, {}).kind == K::None);
    // sideways belongs to nobody, and a third finger late in a two-finger scroll does not count
    g.feed(7.00, at(3, 10, 30)); g.feed(7.05, at(3, 15, 30)); CHECK(g.feed(7.10, at(3, 15, 10)).kind == K::None); g.feed(7.2, {});
    g.feed(8.00, at(2, 10, 30)); g.feed(8.50, at(3, 10, 30)); CHECK(g.feed(8.60, at(3, 10, 10)).kind == K::None && g.feed(8.70, {}).kind == K::None);
    // a fourth finger in a swipe ends it
    g.feed(9.00, at(3, 10, 30)); g.feed(9.05, at(3, 10, 20)); CHECK(g.swiping() && g.feed(9.06, at(4, 10, 18)).kind == K::SwipeEnd && !g.swiping());
    g.reset();
    // four fingers: one step per swipe, in the direction of the fingers, however they came down
    g.feed(10.00, at(3, 40, 30)); g.feed(10.02, at(4, 40, 30)); CHECK(g.feed(10.05, at(4, 35, 30)).kind == K::None);
    CHECK(g.feed(10.06, at(4, 33, 30)).kind == K::FourLeft && g.feed(10.10, at(4, 10, 30)).kind == K::None);
    CHECK(g.feed(10.12, at(3, 10, 10)).kind == K::None && g.feed(10.14, {}).kind == K::None);
    g.feed(11.00, at(4, 10, 30)); CHECK(g.feed(11.05, at(4, 17, 32)).kind == K::FourRight); g.feed(11.1, {});
    // up, slanted, a tap, a fourth finger too late, a fifth, or one that left
    g.feed(12.00, at(4, 10, 30)); CHECK(g.feed(12.05, at(4, 10, 20)).kind == K::None && g.feed(12.06, at(4, 40, 20)).kind == K::None); g.feed(12.1, {});
    g.feed(13.00, at(4, 10, 30)); CHECK(g.feed(13.05, at(4, 17, 36)).kind == K::None); g.feed(13.1, {});
    g.feed(14.00, at(4, 10, 30)); CHECK(g.feed(14.05, {}).kind == K::None);
    g.feed(15.00, at(3, 10, 30)); g.feed(15.50, at(4, 10, 30)); CHECK(g.feed(15.55, at(4, 20, 30)).kind == K::None); g.feed(15.6, {});
    g.feed(16.00, at(4, 10, 30)); g.feed(16.01, at(5, 10, 30)); CHECK(g.feed(16.05, at(4, 20, 30)).kind == K::None); g.feed(16.1, {});
    g.feed(17.00, at(4, 10, 30)); g.feed(17.01, at(3, 10, 30)); CHECK(g.feed(17.05, at(3, 10, 20)).kind == K::None && g.feed(17.1, {}).kind == K::None);
}

// ---------- app switcher (ADR-024) ----------

TEST(alt_tab_goes_to_the_switcher_until_alt_is_let_go) {
    using A = WinTabDetector::Action;
    constexpr std::uint32_t tab = 0x09, lalt = 0xA4, ralt = 0xA5, shift = 0xA0, ctrl = 0xA2, win = 0x5B, esc = 0x1B, left = 0x25, up = 0x26, right = 0x27,
                            down = 0x28, q = 0x51, w = 0x57, f4 = 0x73;
    WinTabDetector d;
    const auto key = [&](std::uint32_t vk, bool isDown, bool on = true) { return d.onKey({vk, isDown}, false, false, false, false, on); };
    // off: Windows' keys
    CHECK(key(lalt, true, false) == A::Pass && key(tab, true, false) == A::Pass && key(tab, false, false) == A::Pass && key(lalt, false, false) == A::Pass);
    CHECK(key(lalt, true) == A::Pass && key(tab, true) == A::SwitchNext && key(tab, true) == A::SwitchNext && key(tab, false) == A::Swallow);
    CHECK(key(shift, true) == A::Pass && key(tab, true) == A::SwitchPrev && key(tab, false) == A::Swallow && key(shift, false) == A::Pass);
    CHECK(key(left, true) == A::SwitchLeft && key(left, false) == A::Swallow && key(right, true) == A::SwitchRight && key(up, true) == A::SwitchUp && key(down, true) == A::SwitchDown);
    CHECK(key(w, true) == A::SwitchClose && key(w, false) == A::Swallow && key(q, true) == A::SwitchQuit && key(q, false) == A::Swallow && key(f4, true) == A::Swallow && key(esc, true) == A::SwitchCancel && key(esc, false) == A::Swallow);
    CHECK(key(tab, true) == A::SwitchNext);  // again after Esc, Alt still down
    CHECK(key(lalt, false) == A::SwitchCommit && key(tab, true) == A::Swallow && key(tab, false) == A::Swallow && key(right, false) == A::Swallow);  // no lone key-up for the next app
    CHECK(key(tab, true) == A::Pass && key(w, true) == A::Pass && key(w, false) == A::Pass && key(right, false) == A::Pass);
    CHECK(key(ralt, true) == A::Pass && key(tab, true) == A::SwitchNext && key(ralt, false) == A::SwitchCommit && key(tab, false) == A::Swallow);
    // Alt alone, Ctrl+Alt+Tab, Win+Alt+Tab stay with Windows
    CHECK(key(lalt, true) == A::Pass && key(lalt, false) == A::Pass);
    for (const std::uint32_t mod : {ctrl, win})
        CHECK(key(mod, true) == A::Pass && key(lalt, true) == A::Pass && key(tab, true) == A::Pass && key(tab, false) == A::Pass && key(lalt, false) == A::Pass && key(mod, false) == A::Pass);
    // a key held before Alt+Tab keeps its key-up
    CHECK(key(q, true) == A::Pass && key(lalt, true) == A::Pass && key(tab, true) == A::SwitchNext && key(q, false) == A::Pass);
    // Tab's key-up went to an elevated window: the next Alt+Tab works at once, and so does Tab
    key(lalt, false);
    CHECK(key(lalt, true) == A::Pass && key(tab, true) == A::SwitchNext && key(lalt, false) == A::SwitchCommit);
    CHECK(key(lalt, true) == A::Pass && key(tab, true) == A::SwitchNext && key(lalt, false) == A::SwitchCommit);
    CHECK(key(q, true) == A::Pass && key(q, false) == A::Pass && key(tab, true) == A::Pass && key(tab, false) == A::Pass);
    // Alt and Tab went to an elevated window, and the switcher takes over from Windows'
    d.joinSwitch();
    CHECK(key(tab, false) == A::Pass && key(tab, true) == A::SwitchNext && key(tab, false) == A::Swallow && key(lalt, false) == A::SwitchCommit);
    // Alt let go in front of an elevated window: no key is taken any more
    CHECK(key(lalt, true) == A::Pass && key(tab, true) == A::SwitchNext);
    d.syncModifiers(false, false, false, false);
    CHECK(key(tab, false) == A::Swallow && key(q, true) == A::Pass && key(tab, true) == A::Pass);
}

TEST(switcher_choice) {
    ui::SwitcherPick p;
    p.begin({1, 3, 2}, true, false);
    CHECK(p.app == 1 && p.window == 0 && !p.inWindows);  // the app before the one in front
    p.side(1); CHECK(p.app == 2);
    p.tab(false); CHECK(p.app == 0);
    p.down(); CHECK(!p.inWindows);  // one window
    p.tab(true); p.down(); CHECK(p.app == 2 && p.inWindows && p.window == 0);
    p.side(1); p.side(1); CHECK(p.window == 0); p.side(-1); CHECK(p.window == 1);
    p.up(); CHECK(!p.inWindows && p.window == 0);
    p.begin({2, 1}, true, false); p.tab(true); p.down(); CHECK(p.app == 0 && p.window == 1);  // of the app in front: the other window
    p.begin({1, 1, 1}, true, true); CHECK(p.app == 2);
    p.begin({1, 1}, false, false); CHECK(p.app == 0);  // the desktop is in front
    p.begin({4}, true, false); CHECK(p.app == 0);
    p.begin({}, false, false); CHECK(p.empty()); p.tab(false); p.side(1); p.down(); p.remove(0, 0); CHECK(p.empty());
    // windows that close
    p.begin({1, 3, 1}, true, false); p.down(); p.side(-1); CHECK(p.window == 2);
    p.remove(1, 0); CHECK(p.window == 1 && p.windows[1] == 2);
    p.remove(1, 1); CHECK(p.window == 0 && !p.inWindows);
    p.remove(0, 0); CHECK(p.app == 0 && !p.frontFirst && p.windows.size() == 2);
    p.tab(false); p.remove(1, 0); CHECK(p.app == 0 && p.windows.size() == 1);
    p.remove(0, 0); CHECK(p.empty());
}

TEST(switcher_layout_fits_and_keeps_its_middle) {
    for (const double scale : {1.0, 1.5, 2.0})
        for (const int apps : {1, 2, 7, 25, 80}) {
            const double maxW = 1840 * scale;
            const auto one = ui::layoutSwitcher(apps, {1.6}, maxW, scale);
            CHECK(one.tiles.empty() && one.w <= maxW + 2);
            CHECK(!one.cells.empty() && one.cells.size() == one.icons.size() && int(one.cells.size()) <= apps);
            CHECK(std::abs(one.cells.front().x + one.cells.back().right()) < 1e-6);
            for (const double width : {10.0, 150.0, 5000.0})
                for (const Rect& c : one.cells) {
                    const Rect n = ui::switcherName(one.name, c.cx(), width);
                    CHECK(n.x >= -one.w / 2 && n.right() <= one.w / 2 && n.bottom() <= one.h && n.w >= std::min(width, one.name.w));
                }
            for (const std::size_t n : {2u, 3u, 9u, 60u}) {
                const auto l = ui::layoutSwitcher(apps, std::vector<double>(n, 1.78), maxW, scale);
                CHECK(l.cells == one.cells && l.h > one.h && l.w >= one.w && l.w <= maxW + 2);
                CHECK(l.tiles.size() >= 2 && l.tiles.size() <= n && l.shots.size() == l.tiles.size() && l.titles.size() == l.tiles.size());
                CHECK(std::abs(l.tiles.front().x + l.tiles.back().right()) <= 2 && l.tiles.back().bottom() < l.h && l.tiles.front().y > l.name.y);
                for (std::size_t i = 1; i < l.tiles.size(); ++i) CHECK(l.tiles[i].x > l.tiles[i - 1].right());
            }
        }
    CHECK(ui::layoutSwitcher(7, {}, 1840, 1).cells.size() == 7 && ui::layoutSwitcher(7, {}, 1840, 1).cells[0].w == 92);
}

TEST(caps_lock_opens_the_overview) {
    using A = WinTabDetector::Action;
    constexpr std::uint32_t caps = 0x14, win = 0x5B, a = 0x41;
    WinTabDetector d;
    const auto key = [&](std::uint32_t vk, bool down, bool on = true) { return d.onKey({vk, down}, false, false, false, on); };
    CHECK(key(caps, true, false) == A::Pass && key(caps, false, false) == A::Pass);  // off: Windows' key
    CHECK(key(caps, true) == A::Trigger && key(caps, true) == A::Swallow && key(caps, false) == A::Swallow);  // one per press
    CHECK(key(a, true) == A::Pass && key(a, false) == A::Pass);
    for (const std::uint32_t mod : {0xA0u, 0xA2u, 0xA4u, win}) {
        CHECK(key(mod, true) == A::Pass && key(caps, true) == A::Pass && key(caps, false) == A::Pass && key(mod, false) == A::Pass);
    }
    CHECK(key(caps, true) == A::Trigger && key(caps, false, false) == A::Swallow);  // switched off while held: no lone key-up
    CHECK(d.onKey({caps, true, true}, false, false, false, true) == A::Pass);  // synthetic input
}

// Alt+Tab or Win+1 to an elevated window: the hook sees the modifier go down and never come up.
TEST(modifiers_let_go_out_of_sight_do_not_count_as_held) {
    using A = WinTabDetector::Action;
    constexpr std::uint32_t caps = 0x14, win = 0x5B, tab = 0x09, s = 0x53;
    WinTabDetector d;
    const auto key = [&](std::uint32_t vk, bool down) { return d.onKey({vk, down}, false, true, false, true); };
    for (const std::uint32_t mod : {0xA0u, 0xA2u, 0xA4u, win}) {
        CHECK(key(mod, true) == A::Pass && key(caps, true) == A::Pass && key(caps, false) == A::Pass);
        d.syncModifiers(false, false, false, false);
        CHECK(key(caps, true) == A::Trigger && key(caps, false) == A::Swallow);
        CHECK(key(s, true) == A::Pass && key(s, false) == A::Pass && key(tab, true) == A::Pass && key(tab, false) == A::Pass);
    }
    CHECK(key(win, true) == A::Pass);
    d.syncModifiers(true, true, true, true);  // never makes one held
    CHECK(key(tab, true) == A::Trigger && key(tab, false) == A::Swallow && key(win, false) == A::Pass);
}

TEST(search_folds_vietnamese) {
    using search::fold;
    CHECK(fold(L"Báo Cáo ĐỒ ÁN Ưu Tiên Ơn") == L"bao cao do an uu tien on");
    CHECK(fold(L"Ba\u0301o") == L"bao");
    CHECK(fold(L"Résumé_2024.PDF") == L"resume_2024.pdf");
    CHECK(fold(L"\u5831\u544A") == L"\u5831\u544A");
}

TEST(search_opens_folders_in_arke) {
    using search::arkeArguments;
    CHECK(arkeArguments(L"D:\\My Work", false) == L"\"D:\\My Work\"");
    CHECK(arkeArguments(L"D:", false) == L"\"D:\\\\\"");  // a backslash before the closing quote counts double
    CHECK(arkeArguments(L"D:", true) == L"\"D:\\\\\"");   // a drive is in no folder
    CHECK(arkeArguments(L"D:\\a\\b c.txt", true) ==
          LR"(--api "{\"v\":1,\"cmd\":\"open\",\"new_tab\":true,\"path\":\"D:\\a\",\"select\":[\"b c.txt\"]}")");
    CHECK(arkeArguments(L"D:\\b.txt", true) ==
          LR"(--api "{\"v\":1,\"cmd\":\"open\",\"new_tab\":true,\"path\":\"D:\\\\\",\"select\":[\"b.txt\"]}")");
}

TEST(search_calculates) {
    using search::calculate;
    const auto is = [](const wchar_t* s, double v) { const auto r = calculate(s); return r && std::abs(*r - v) < 1e-9; };
    CHECK(is(L"248 * 4", 992) && is(L"248*4 =", 992) && is(L"2+3*4", 14) && is(L"(2+3)*4", 20) && is(L"2(3+4)", 14));
    CHECK(is(L"10-2-3", 5) && is(L"2^3^2", 512) && is(L"-2^2", -4) && is(L"-3 + 5", 2) && is(L"8/4/2", 1) && is(L"2^-1", 0.5));
    CHECK(is(L"200 + 10%", 220) && is(L"50% * 80", 40) && is(L"200 * 10%", 20) && is(L"100 - 25%", 75) && is(L"200 + (10%)", 200.1));
    CHECK(is(L"1,000 * 2", 2000) && is(L"3,5 + 1", 4.5) && is(L"1.5\u00D72", 3) && is(L"9\u00F73", 3) && is(L"1920x1080", 2073600));
    for (const wchar_t* s : {L"", L"2024", L"-5", L"248 *", L"1/0", L"(2+3", L"2+3)", L"abc", L"1..2+1", L"2 3 + 1", L"x", L"*", L"10%%", L"9^9^9^9"})
        CHECK(!calculate(s));
    CHECK(!calculate(std::wstring(200, L'(') + L"1+1"));
    CHECK(!calculate(std::wstring(200, L'-') + L"1+1"));
    CHECK(search::formatNumber(992) == L"992" && search::formatNumber(0.1 + 0.2) == L"0.3" && search::formatNumber(-0.0) == L"0");
    CHECK(search::formatNumber(123456789012345.0) == L"123456789012345");
}

TEST(search_understands_the_query) {
    using search::parseQuery;
    const auto q = parseQuery(L"  Báo  cáo ");
    CHECK(q.text == L"Báo  cáo" && q.tokens.size() == 2 && q.tokens[0] == L"bao" && !q.raw && !q.math);
    CHECK(parseQuery(L"*.docx").raw && parseQuery(L"ext:pdf").raw && parseQuery(L"C:\\Users").raw);
    CHECK(parseQuery(L"248 * 4").math && parseQuery(L"248 *").math && !parseQuery(L"248 *").raw);
    CHECK(!parseQuery(L"2024-10").math && !parseQuery(L"1920x1080").math && !parseQuery(L"r").math);
    CHECK(parseQuery(L"   ").tokens.empty());

    using search::weatherPlace;
    CHECK(weatherPlace(L"weather in Tokyo") == L"Tokyo" && weatherPlace(L"Weather Paris ") == L"Paris" && weatherPlace(L"tokyo weather") == L"tokyo");
    CHECK(weatherPlace(L"thời tiết ở Hà Nội") == L"Hà Nội" && weatherPlace(L"thoi tiet Da Nang") == L"Da Nang" && weatherPlace(L"thời tiết tại Huế") == L"Huế");
    CHECK(!weatherPlace(L"weather") && !weatherPlace(L"weather ") && !weatherPlace(L"weather in ") && !weatherPlace(L"weatherman") && !weatherPlace(L"thời tiết"));
}

TEST(search_ranks_names) {
    using namespace search;
    const auto score = [](const wchar_t* query, const wchar_t* name, bool app = false) { return matchScore(parseQuery(query), fold(name), app); };
    CHECK(score(L"báo cáo", L"Bao cao.docx") == 100);
    CHECK(score(L"calendar", L"Calendar") > score(L"calendar", L"Calendar Settings"));
    CHECK(score(L"project", L"Project Brief.pdf") > score(L"project", L"Projection.pdf"));
    CHECK(score(L"project", L"Projection.pdf") > score(L"project", L"My Project.pdf"));
    CHECK(score(L"brief project", L"Project Brief.pdf") > score(L"rief project", L"Project Brief.pdf"));
    CHECK(score(L"port", L"report.txt") > 0 && score(L"port", L"park.txt") == 0 && score(L"project x", L"Project.pdf") == 0);
    CHECK(score(L"vsc", L"Visual Studio Code", true) > 0 && score(L"vsc", L"Visual Studio Code") == 0 && score(L"vsx", L"Visual Studio Code", true) == 0);
    CHECK(score(L"", L"a") == 0);

    const Places p{L"c:\\users\\me\\", L"c:\\windows\\", {L"c:\\users\\me\\documents\\"}};
    const auto place = [&](const wchar_t* dir, const wchar_t* name = L"a.pdf") { return placeScore(p, dir, name, false); };
    CHECK(place(L"c:\\users\\me\\documents\\") > place(L"c:\\users\\me\\other\\"));
    CHECK(place(L"c:\\users\\me\\other\\") > place(L"d:\\work\\things\\x\\"));
    CHECK(place(L"d:\\work\\") > place(L"c:\\program files\\"));
    CHECK(place(L"c:\\program files\\") > place(L"c:\\users\\me\\appdata\\local\\") && place(L"d:\\a\\") > place(L"d:\\a\\.git\\"));
    CHECK(place(L"d:\\a\\") > place(L"d:\\a\\", L"a.dll") && place(L"d:\\a\\src\\deep\\er\\") > place(L"d:\\a\\build-x\\"));
    CHECK(recencyScore(0.1) > recencyScore(3) && recencyScore(3) > recencyScore(20) && recencyScore(4000) == 0);
    CHECK(prefixSearch(parseQuery(L"project brief")) == L"startwith:\"project brief\"");
}

TEST(search_remembers_what_was_opened) {
    search::History h;
    CHECK(h.bonus(L"a", 100) == 0);
    h.add(L"C:\\Báo cáo.docx", 100);
    const int once = h.bonus(L"C:\\Báo cáo.docx", 100);
    h.add(L"C:\\Báo cáo.docx", 100);
    CHECK(once > 0 && h.bonus(L"C:\\Báo cáo.docx", 100) > once && h.bonus(L"C:\\Báo cáo.docx", 160) < once);
    search::History again;
    again.load(h.save() + L"junk\nx\ty\n-1\t5\tz\n3\t7\t\n");
    CHECK(again.save() == h.save());
    for (int i = 0; i < 1000; ++i) h.add(L"f" + std::to_wstring(i), 101);
    CHECK(h.bonus(L"f999", 101) > 0 && h.bonus(L"C:\\Báo cáo.docx", 101) == 0);
    h.add(L"bad\nname", 101);
    CHECK(h.save().find(L"bad") == std::wstring::npos);
}

TEST(search_panel_layout) {
    using ui::layoutSearch;
    for (const double s : {1.0, 1.25, 1.5, 2.0}) {
        const auto empty = layoutSearch({}, s);
        CHECK(empty.h == empty.barH && empty.rows.empty() && !empty.wide);
        const auto apps = layoutSearch({20, 0}, s);
        CHECK(apps.apps == 6 && !apps.wide && apps.h > apps.rows.back().bottom());
        const auto calc = layoutSearch({1, 0, true}, s);
        CHECK(!calc.calc.empty() && calc.rows.size() == 1 && calc.rows[0].y >= calc.calc.bottom());
        const auto weather = layoutSearch({3, 9, false, true}, s);
        CHECK(!weather.wide && weather.rows.empty() && weather.h > weather.weatherGo.bottom());
        const auto message = layoutSearch({0, 0, false, false, true}, s);
        CHECK(!message.message.empty() && message.h > message.message.bottom());
        for (int a = 0; a < 6; ++a)
            for (int f = 1; f < 40; f += 3)
                for (const bool c : {false, true}) {
                    const auto l = layoutSearch({a, f, c}, s);
                    CHECK(l.wide && l.files >= 1 && l.files <= f && l.apps == std::min(a, 3) && int(l.rows.size()) == l.apps + l.files);
                    CHECK(l.h == layoutSearch({0, 1}, s).h && l.rows.back().bottom() < l.h && l.rows[0].right() < l.paneX);
                    for (std::size_t i = 1; i < l.rows.size(); ++i) CHECK(l.rows[i].y >= l.rows[i - 1].bottom());
                    CHECK(l.thumb.h > 80 * s && l.thumb.bottom() < l.open.y && l.reveal.w > 60 * s && l.reveal.right() < l.more.x && l.more.right() < l.w);
                }
        CHECK(layoutSearch({0, 40}, s).files >= 6);
    }
}

int main() {
    for (auto& c : mctest::registry()) {
        const int before = mctest::failures();
        c.fn();
        std::printf("%s %s\n", mctest::failures() == before ? "[ OK ]" : "[FAIL]", c.name);
    }
    std::printf("%zu tests, %d failed checks\n", mctest::registry().size(), mctest::failures());
    return mctest::failures() == 0 ? 0 : 1;
}
