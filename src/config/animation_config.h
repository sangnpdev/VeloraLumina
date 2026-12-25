#pragma once
#include <string>
#include <string_view>
#include <vector>

#include "animation/animation.h"
#include "window/app_registry.h"

namespace mc {

// Tunable animation parameters. Loaded from JSON (see resources/config.default.json).
struct AnimationConfig {
    // Entrance: real position -> overview slot.
    anim::SpringParams entranceSpring{420.0, 0.94, 1.0, 0.0};
    double staggerStep = 0.0;        // s between consecutive cards; 0 = all move together, like macOS
    double staggerMax = 0.08;        // s, cap on the whole stagger span
    double minimizedStartScale = 0.85;
    // Exit and relayout.
    anim::SpringParams exitSpring{700.0, 0.94, 1.0, 0.0};
    // Background dim.
    double dimOpacity = 0.55;        // 0..1 at rest
    double dimInDuration = 0.28;     // s
    double dimOutDuration = 0.22;    // s
    anim::CubicBezier dimInEasing = anim::easing::emphasized;
    anim::CubicBezier dimOutEasing = anim::easing::easeInOut;
    // Hover (Phase 4 UI; used by the demo now).
    double hoverScale = 1.03;
    anim::SpringParams hoverSpring{420.0, 0.8, 1.0, 0.0};
    // Close / minimize / zoom circles under the hovered card.
    bool trafficLights = true;
    double trafficDiameter = 12.0;   // 96-dpi px
    double trafficSpacing = 20.0;    // between circle centers
    // Experimental: traffic lights over every Microsoft Edge window (only Edge, never other apps).
    // Off by default. `edgePocTitle` empty = all Edge windows; otherwise only windows whose title
    // contains it when first seen (test aid). See docs/compatibility/edge.md.
    bool edgePocEnabled = false;
    std::string edgePocTitle;
    std::vector<std::string> edgePocExtraApps;    // exe names with a Windows-drawn frame to opt in (e.g. "mspaint.exe")
    std::vector<std::string> edgePocExcludeApps;  // exe names never covered
    RegistryData edgePocRegistry;                 // mode, per-app and per-window settings (see app_registry.h)
    // Desktop switch (Phase 3 UI; used by the demo now).
    double desktopDuration = 0.45;   // s
    anim::CubicBezier desktopEasing = anim::easing::emphasized;
    double desktopParallax = 0.25;   // background layer depth, 0 = still, 1 = moves with content
    // Gesture-driven transitions.
    double gestureRubberBand = 0.15; // max overshoot past the ends, in progress units
    double gestureProjection = 0.15; // s of velocity projection when deciding commit vs cancel
    anim::SpringParams gestureSpring{300.0, 0.9, 1.0, 0.0};
    // Background blur of the wallpaper backdrop.
    bool blurEnabled = false;
    double blurIntensity = 0.0;      // 0..1
    // System integration (Phase 5). Win+Tab opens this overview instead of Task View; turning it
    // off (or quitting the app) gives Win+Tab back to Windows. The hotkey below, if set, always works.
    bool takeoverWinTab = true;
    // "integration.winKeyAlone": a lone Win tap also opens the overview (Start then opens by click or Ctrl+Esc).
    // Needs takeoverWinTab; off by default.
    bool winKeyAlone = false;
    // "integration.slideDesktopKeys": Ctrl+Win+Left/Right slide the windows themselves instead of Windows' own animation
    // (ADR-020). Needs takeoverWinTab; off by default. In the open overview the keys are always taken.
    bool slideDesktopKeys = false;
    // "integration.search": Win+S opens the search panel instead of Windows Search (ADR-021). Needs takeoverWinTab.
    bool search = false;
    // "integration.searchWithWinKey": a lone Win tap opens the search panel too, before winKeyAlone. Needs search.
    bool searchWithWinKey = false;
    // "integration.capsLockOverview": CapsLock opens the overview instead of switching capitals; Shift+CapsLock still does that.
    // Needs takeoverWinTab; off by default.
    bool capsLockOverview = false;
    // "integration.appSwitcher": Alt+Tab shows a row of apps instead of Windows' list of windows (ADR-024). Needs takeoverWinTab;
    // off by default.
    bool appSwitcher = false;
    // "integration.touchpadGestures": three fingers up / down on a touchpad open / close the overview under the fingers, a tap opens
    // the search panel, four fingers left / right switch the desktop (ADR-023). Needs takeoverWinTab; off by default.
    bool touchpadGestures = false;
    // "integration.moveBetweenDesktops": drag a card onto a desktop in the strip (ADR-010). Only on allow-listed builds.
    bool moveBetweenDesktops = true;
    // "integration.compositionThumbnails": window previews as composition visuals (ADR-011). Only on allow-listed builds;
    // off or elsewhere = plain DWM thumbnails.
    bool compositionThumbnails = true;
    // The always-on overview hotkey ("integration.hotkey", see parseHotkey). Registered with RegisterHotKey, so unlike
    // the Win+Tab hook it also answers synthetic input, e.g. a touchpad gesture set to a custom shortcut in Windows.
    // Empty (the default) = no hotkey: Win+Tab (and the lone Win key, if on) open the overview.
    std::string hotkey;
    // App Expose ("integration.appExposeHotkey"): the overview with only the windows of the foreground app (macOS:
    // three-finger swipe down). Also a RegisterHotKey, so a touchpad gesture set to this custom shortcut works.
    std::string appExposeHotkey = "Ctrl+Shift+Alt+Down";
    // UI language ("ui.language"): "en" or "vi".
    std::string language = "en";
    // Keyboard window tiling ("integration.tilingHotkeys"): Ctrl+Alt+Win+Arrows/C/T/M tile, pin, or move windows. Off by default.
    bool tilingHotkeys = false;
    // Same-app window cycling ("integration.sameAppCycleHotkey"): Alt+` (and Alt+Shift+`) cycles windows of the current app. Off by default.
    bool sameAppCycleHotkey = false;
    // Hot corners ("hotCorners.*"): "off", "overview", "appExpose", or "showDesktop". All off by default (zero idle windows).
    std::string hotCornerTopLeft = "off";
    std::string hotCornerTopRight = "off";
    std::string hotCornerBottomLeft = "off";
    std::string hotCornerBottomRight = "off";
    // Focus Dimmer ("focusDimmer.*"): HazeOver-style click-through dimming behind the active window. Off by default.
    bool focusDimmerEnabled = false;
    double focusDimmerOpacity = 0.28;  // 0.05..0.75
};

// A RegisterHotKey chord: `mods` uses the MOD_ALT (1) / MOD_CONTROL (2) / MOD_SHIFT (4) / MOD_WIN (8) bits, `vk` a virtual key.
struct Hotkey {
    unsigned mods = 0, vk = 0;
};
// "Ctrl+Alt+Space", "Ctrl+Shift+Alt+M", "Win+Alt+F12": modifiers Ctrl, Alt, Shift, Win (any order, case-insensitive) and
// exactly one key: A-Z, 0-9, F1-F24, Space, Up, Down, Left, Right, Pause. At least one modifier, except for Pause. False when malformed.
bool parseHotkey(std::string_view text, Hotkey& out);
// Formats a validated chord back into canonical text (e.g. "Ctrl+Alt+Space"). Empty if unsupported/invalid.
std::string formatHotkey(const Hotkey& hk);
// Valid hot-corner action name ("off", "overview", "appExpose", "showDesktop").
bool isValidHotCornerAction(std::string_view action);

// Returns human-readable errors; empty means valid.
std::vector<std::string> validate(const AnimationConfig& c);

// Parses JSON text over the defaults in `out`. Missing keys keep their default; unknown keys and
// wrong types are errors. Runs validate() too. On any error `out` is left unchanged.
std::vector<std::string> loadAnimationConfig(std::string_view jsonText, AnimationConfig& out);

// Serializes `c` to formatted JSON that round-trips cleanly through loadAnimationConfig().
std::string serializeAnimationConfig(const AnimationConfig& c);

}  // namespace mc
