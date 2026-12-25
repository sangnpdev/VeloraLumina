#pragma once
#include <windows.h>

#include <cstdio>
#include <optional>
#include <string>
#include <vector>

#include "animation/gesture.h"
#include "config/animation_config.h"
#include "desktop/virtual_desktop_provider.h"
#include "desktop/window_mover.h"
#include "app/tray.h"
#include "input/keyboard_hook.h"
#include "input/touchpad.h"
#include "rendering/compositor_thread.h"
#include <map>
#include <set>

#include "app/edge_poc.h"
#include "app/control_center_window.h"
#include "app/decorate_window.h"
#include "app/focus_dimmer.h"
#include "app/hot_corners.h"
#include "app/search_panel.h"
#include "app/tray_flyout.h"
#include "app/update_checker.h"
#include "app/window_pin.h"
#include "app/app_switcher.h"
#include "app/window_tiler.h"
#include "effects/effects_manager.h"
#include "session/session.h"
#include "ui/layout.h"
#include "ui/traffic_lights.h"
#include "window/window_filter.h"
#include "window/window_manager.h"

namespace mc {

struct Options {
    bool show = false;          // open once at startup
    int benchCycles = 0;        // >0: benchmark mode
    int benchDelayMs = 0;       // >0: the first bench open waits this long after startup (cold open, settled)
    std::wstring benchCsv;
    std::wstring benchClass;    // restrict overview to this window class
    bool noTrim = false;        // diagnostics: keep the working set when idle
    std::wstring configPath;    // empty = %LOCALAPPDATA%\MissionControl\config.json
    bool benchDesktops = false;   // benchmark: switch to the next desktop and back, then leave on it, in every cycle
    bool benchRearrange = false;  // benchmark: drag a card over the others in every cycle
    int benchSeconds = 0;       // >0: stop the benchmark after this many seconds (soak)
    bool noTakeover = false;    // leave Win+Tab to Windows regardless of config
    bool settings = false;      // open the settings window at startup
    bool effectsSettings = false;  // open the Velora Effects Settings & Studio window at startup
    bool controlCenter = false;    // open the unified Control Center window at startup
    bool hookAcceptInjected = false;  // tests only: let synthetic Win+Tab trigger the hook
};

class App {
public:
    // Sent by a second instance (`--desktop ...`) to the running one. wParam: kDesktopNext,
    // kDesktopPrev, kDesktopNew, or a 1-based desktop number.
    static constexpr UINT kMsgDesktopCommand = WM_APP + 11;
    static constexpr UINT kMsgOpenSettings = WM_APP + 12;  // `VeloraLumina.exe --settings` on a running instance
    static constexpr UINT kMsgMoveDone = WM_APP + 13;  // from the move worker. wParam: MoveResult, lParam: moveToken_
    static constexpr UINT kMsgOpenEffectsSettings = WM_APP + 14;  // `VeloraLumina.exe --effects-settings`
    static constexpr UINT kMsgOpenControlCenter = WM_APP + 15;    // `VeloraLumina.exe --control-center`
    static constexpr UINT kMsgSearch = WM_APP + 16;               // `VeloraLumina.exe --search`
    static constexpr WPARAM kDesktopNext = 1000, kDesktopPrev = 1001, kDesktopNew = 1002;

    int run(HINSTANCE inst, const Options& opt);

private:
    enum class State { Idle, Opening, Open, Closing };

    static LRESULT CALLBACK wndProc(HWND, UINT, WPARAM, LPARAM);
    static void CALLBACK winEventProc(HWINEVENTHOOK, DWORD, HWND, LONG, LONG, DWORD, DWORD);
    LRESULT onMessage(UINT msg, WPARAM wp, LPARAM lp);

    // keepSlots: every card returns to the slot it had. still: no overview, the cards stay on their windows (slideDesktop).
    void open(bool keepSlots = false, bool still = false);
    void close(HWND selected, const char* reason, bool fromGesture = false);
    Rect toOverlay(Rect screenRect) const;
    StripContent stripContent();             // also updates stripLayout_ (hit-testing, layout area)
    std::vector<BackdropSpec> backdrops() const;
    void updateBackdrops(bool force);  // asks Windows for the wallpapers; hands them to the compositor when changed (or forced)
    std::vector<BackdropSpec> backdropCache_;  // asking takes several ms: not while opening
    bool backdropsDue_ = false;                // to ask once the overview is closed
    void setFocus(HWND hwnd);
    int cardAt(double x, double y) const;
    HWND topWindow(HWND except = nullptr) const;  // top window that is not minimized, or null
    // Dragging a card over the others rearranges them (ADR-012), onto a desktop tile moves its window there (ADR-010).
    bool desktopDropAvailable() const;
    void beginRearrange();       // remembers the slots the dragged card starts from
    void applyPlace(int place);  // index in arrange_.members, -1 = as it was before the drag
    void sendDrag(double x, double y);
    void dragTo(double x, double y);
    void endDrag(bool drop);
    void startMove(HWND card, const DesktopId& from, const DesktopId& target, const DesktopState& state);
    void moveDone(MoveResult r);
    void finishNewDesktop();
    void quickLook(HWND hwnd);                      // enlarges that card; null ends it
    int focusIndex() const;                         // index in windows_ of focus_, or -1
    TrafficLights trafficFor(std::size_t i) const;  // buttons under card i (empty if disabled or too narrow)
    void setTrafficHot(int button);
    void trafficAction(std::size_t i, int button);
    void removeCard(std::size_t i);  // its card shrinks away, the others close the gap
    void sendCloses();               // to the windows whose card is gone
    void settleCloses(bool all);     // gives up on those that ask something first (all: on every one that is still there)
    void onScroll(int delta);
    void beginScrub(double from);  // the cards follow the fingers from there on (0 overview, 1 their windows)
    void scrubTo(double raw, bool grab);
    void endScroll();
    void configureTouchpad();
    void configureSwitcher();
    void onTouchpad(const TouchEvent& e);  // three and four fingers (ADR-023)
    void openPrevious();        // "open prev": starts the apps of the last session, or stops doing so (ADR-022)
    void saveSession();
    void onHScroll(int delta);
    void showTrayMenu(int x, int y);
    void hookWindowEvents();    // only while the overview is open
    void unhookWindowEvents();
    // Re-enumerate; relayout if the set of windows changed. slideDir != 0: another desktop slides in from that side.
    // land: its cards arrive at the real places of their windows, not in the overview's layout.
    void refreshWindows(int slideDir = 0, bool land = false);
    std::vector<WindowInfo> desktopWindows() const;  // of the current desktop, or of the one being switched to
    int shownDesktop() const { return pendingDesktop_ >= 0 ? pendingDesktop_ : desktopState_->current; }
    void finishLanding();       // the switch is done: the real windows take over
    void warmUp();              // once the compositor is ready: what the first open would pay, done while nothing shows
    void onDesktopChanged();
    // The overview shows the other desktop at once, long before the shell reports the switch. land: and leaves on it.
    void requestDesktop(int index, bool land = false);
    void slideDesktop(int direction);  // Ctrl+Win+Left/Right, in the overview or not (ADR-020)
    void startSlide(int to);           // its switch and its end, once the pictures are on screen
    void startTakeover();
    void updateDesktopKeys();
    void toggleSearch();         // the search panel (ADR-021); an open overview closes first
    void configureSearch();
    void useRealSlots();  // every card at the place of its window
    bool goToward(int index);  // straight there if possible, else one step
    void removeDesktop(int index);  // switches to it first when it is not current (the shell removes only the current one)
    int stripTileAt(double x, double y) const;  // tile (or its close button) under the point, or -1
    // App Expose: the overview with only the windows of the app (exe path) of the foreground window.
    void openAppExpose();
    void applyAppFilter(std::vector<WindowInfo>& windows) const;
    void updateCardClose(double x, double y);  // shows the close button of the focused card at (x, y)
    LayoutParams layoutFor(const WindowInfo& w, Rect& area) const;  // of its monitor; area in screen coordinates
    std::vector<CardTarget> cards() const;                          // windows_ at slots_
    std::vector<Rect> workAreas() const;                            // of every monitor, overlay coordinates
    std::vector<CardTarget> plan();  // layout of windows_ into slots_, in overlay coordinates
    void startCompositor();
    void trimWorkingSet();
    void loadConfig();
    bool saveConfig() const;
    void applyConfigChanges(const AnimationConfig& next);
    void registerPrimaryHotkeys();
    void registerTilingHotkeys();
    void applyHotCorners();
    void toggleShowDesktop();
    void cycleSameAppWindow(bool reverse);
    void updateSearchFilter();
    EdgePoc::Rules overlayRules() const;  // config + the user's own settings (apps.json)
    void loadUserApps();
    bool saveUserApps() const;
    void openSettings();
    void openControlCenter(ui::ControlCenterPage page = ui::ControlCenterPage::Home);
    void setOverlaysRunning(bool on);
    void collectBenchSamples();
    void writeBenchCsv();
    void benchDrag();
    void benchDesktops();

    HWND overlay_ = nullptr;
    POINT origin_{};  // virtual-screen origin = overlay client (0,0)
    State state_ = State::Idle;
    HWND previous_ = nullptr;
    HWND focus_ = nullptr;          // hovered or keyboard-selected card
    HWND quickLook_ = nullptr;      // card in Quick Look (Space)
    Rect quickLookRect_;            // overlay coordinates
    HWND pressed_ = nullptr;        // card under the pressed left button: a drag candidate
    POINT pressAt_{};
    HWND drag_ = nullptr;           // card being dragged
    struct Rearrange {
        std::vector<std::size_t> members;   // indices in windows_: the cards on the same monitor
        std::vector<Rect> slots, places;    // before the drag, overlay coordinates, parallel to members
        LayoutParams params;
        std::size_t from = 0;               // the dragged card in members
        int wanted = -1, applied = -1;      // place under the mouse; place the cards made room for
    } arrange_;
    std::map<HWND, Rect> userSlots_;  // screen coordinates after the last rearranging, kept for later opens
    int dropTile_ = -1;             // desktop tile it would go to, number of tiles = the "+" button, -1 none
    HWND moving_ = nullptr;         // dropped; the worker is moving its window
    // A drop on "+": Ctrl+Win+D creates a desktop but also switches to it, so the window is moved from there and the
    // user is taken back. The overview does not follow these switches: it keeps its picture until the end.
    enum class NewDesktop { None, Creating, Moving, Returning } newDesktop_ = NewDesktop::None;
    DesktopState beforeNew_;        // when it was dropped
    DesktopId newHome_;             // desktop to come back to
    LPARAM moveToken_ = 0;          // a late answer of a worker we gave up on is ignored
    bool moveBroken_ = false;       // the shell interfaces misbehaved: no dragging until the app restarts
    POINT lastMouse_{-1, -1};
    int trafficHot_ = -1;           // hovered traffic-light button of the focused card
    std::wstring appFilter_;        // App Expose: lower-case exe path whose windows are shown; empty = all (normal overview)
    Rect cardClose_;                // close button shown on the focused card (overlay coordinates), empty = none
    bool cardCloseOver_ = false;
    std::set<HWND> dismissed_;      // minimized from the overview: hidden until the next open
    std::set<HWND> closing_;        // closed from the overview: hidden unless the window turns out to stay
    std::vector<HWND> closeQueue_;  // of those, not asked to close yet
    ULONGLONG stayOnTopUntil_ = 0;  // after a close or minimize: other programs animate that above us
    StripLayout stripLayout_;       // overlay coordinates
    bool scrubbing_ = false;
    double scrubAccum_ = 0;
    double scrubHeading_ = 0;      // where the cards were going when the gesture began: 0 overview, 1 their windows
    Touchpad touchpad_;
    bool fingersDown_ = false;     // a three-finger swipe goes on
    bool swipeOpens_ = false;      // our own chord is on its way: the overview opens under the fingers
    double scrubFrom_ = 0, swipeFrom_ = 0;  // progress and mm where they took hold
    double swipeDy_ = 0;
    session::Restorer restorer_;
    bool sessionSaved_ = false;    // Windows is ending the session
    bool closedByScroll_ = false;  // only such a close can be pulled back by scrolling
    bool veilable_ = false;     // this open: the overview can stand in for the Focus Dimmer (CompositorThread::enter)
    HWND exitVeil_ = nullptr;   // this close: the overview ends dimmed like the Focus Dimmer behind this window
    anim::GestureTracker tracker_;
    int hAccum_ = 0;
    bool swipeLocked_ = false;
    std::vector<HWINEVENTHOOK> hooks_;

    KeyboardHook hook_;
    bool desktopKeys_ = false;  // the chords for Ctrl+Win+Left/Right are ours
    AppSwitcher switcher_;         // Alt+Tab (ADR-024)
    bool switchKey_ = false;       // its chord is ours
    bool searchKey_ = false;    // the chord for Win+S is ours
    bool searchDue_ = false;    // to open once the overview is closed
    int slideTo_ = -1;  // desktop to slide to once the pictures are on screen
    LPARAM exitId_ = 0;  // of the last close; an older one's kMsgExitDone does not count
    Tray tray_;
    bool rebuildPending_ = false;   // display changed / resumed while open: rebuild the scene after the exit
    ULONGLONG benchStart_ = 0;
    VirtualDesktopProvider desktops_;
    std::optional<DesktopState> desktopState_;
    int pendingDesktop_ = -1;      // switching to it, not there yet; -1 = none
    bool jumping_ = false;         // the switch under way is a jump, not a shortcut
    bool jumpBroken_ = false;      // a jump was not reported: shortcuts only until the app restarts
    ULONGLONG shellSlideUntil_ = 0;  // the shell's own switch animation, which carries the overview with it
    bool exitAfterSwitch_ = false; // leave the overview (Closing: let it finish) once the switch is done
    HWND landing_ = nullptr;       // window to activate then
    DesktopId removeId_;           // desktop to remove once it is current; null = none
    DesktopId returnId_;           // desktop to go back to after that removal
    int stripHot_ = -1;            // strip tile under the mouse (shows its close button)

    AnimationConfig cfg_;
    bool configExisted_ = false;
    std::wstring searchQuery_;
    WindowFilterRules rules_;
    LayoutParams layout_;
    RegistryData userApps_;           // changed from the tray menu, saved to %LOCALAPPDATA%\MissionControl\apps.json
    ControlCenterWindow controlCenter_;
    DecorateWindow decorate_;
    void openDecorate(const std::string& themeId);
    TrayFlyout trayFlyout_;
    SearchPanel search_;
    HotCorners hotCorners_;
    FocusDimmer focusDimmer_;
    WindowPin windowPin_;
    UpdateChecker updater_;
    WindowTiler kbTiler_;
    HWND lastTileHwnd_ = nullptr;
    int lastTileDir_ = 0;
    int lastTileStep_ = 0;
    ULONGLONG lastTileTick_ = 0;
    EdgeOverlays edgeOverlays_;       // experimental, off unless enabled in config or the tray menu
    effects::EffectsManager effects_; // Velora Effects (opt-in, off by default; zero idle cost when disabled)
    std::uint64_t overviewGen_ = 0;   // generation token for Mission Control <-> Effects suppression handshake
    std::map<HWND, Rect> lastSlots_;  // screen coordinates; keeps cards in place when windows come and go
    WindowManager wm_;
    CompositorThread comp_;
    std::vector<WindowInfo> windows_;
    std::vector<Rect> slots_;  // overlay coordinates, parallel to windows_

    Options opt_;
    int benchCycle_ = 0;
    FILE* benchFile_ = nullptr;
    double refreshMs_ = 0;
    std::size_t benchFrames_ = 0;
};

}  // namespace mc
