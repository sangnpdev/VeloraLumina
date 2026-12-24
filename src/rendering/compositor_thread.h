#pragma once
#include <windows.h>

#include <atomic>
#include <array>
#include <deque>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

#include "animation/animation.h"
#include "animation/visual_motion.h"
#include "config/animation_config.h"
#include "core/geometry.h"
#include "diagnostics/present_stats.h"
#include "preview/thumbnail.h"
#include "rendering/scene_renderer.h"

namespace mc {

// One window card as planned by the UI thread. Rects are in overlay client coordinates.
struct CardTarget {
    HWND hwnd = nullptr;
    RECT sourceInWindow{};
    Rect real;      // where the window really is (restored rect when minimized)
    Rect overview;  // slot in the overview
    Rect monitor;   // work area of the card's monitor (desktop slides move by its width)
    bool minimized = false;
    std::wstring title;
    HICON icon = nullptr;  // owned by the window's process; may become invalid (then no icon)
    float dpiScale = 1.0f; // of the card's monitor
    float labelHeight = 0; // physical px reserved under the card
};

enum class TransitionKind : int { None = 0, Enter = 1, Exit = 2, Relayout = 3, Interaction = 4 };

struct FrameSample {
    int kind;           // TransitionKind
    int cards;
    double tMs;         // time since transition start
    double intervalMs;  // since previous frame of the same transition (0 for the first)
    double workMs;      // CPU time spent evaluating + applying this frame
    double latencyMs;   // first frame only: from the UI thread's command to this frame being applied
    PresentStats::Result shown{};  // last frame only: what DWM showed during the whole transition
};

// Owns every window thumbnail, the D2D/DComp scene and the frame loop. Idle = blocked on an event.
class CompositorThread {
public:
    static constexpr UINT kMsgEnterDone = WM_APP + 1;  // posted to `notify`
    static constexpr UINT kMsgExitDone = WM_APP + 2;   // wParam = selected HWND (may be null), lParam = what exit() returned
    static constexpr UINT kMsgReady = WM_APP + 3;      // devices created, thread idle

    ~CompositorThread() { stop(); }
    void start(HWND overlay, int width, int height, const AnimationConfig& cfg, HWND notify);
    void stop();

    // Builds the wallpaper backdrops and the desktop strip ahead of time so the first open does not decode images.
    void prepare(std::vector<BackdropSpec> backdrops, StripContent strip);
    void warm(std::vector<CardTarget> cards);  // once after startup: previews and labels for the first open, invisible
    // reducedMotion: until the exit, cards fade in place instead of moving (Windows "Animation effects" off).
    // bareAreas: parts of the screen where every window has a card. The wallpaper hides the windows there, so none is seen in
    // its old place while its card flies.
    // veil: opacity of the Focus Dimmer that is up now, behind `veilBelow`. The first frame shows the screen just as dimmed
    // and the veil goes as the backdrop comes (with bare areas and thumbnail visuals only; 0 = none).
    // still: no overview comes up. The cards stay on their windows, for a desktop slide that follows at once (ADR-020).
    void enter(std::vector<CardTarget> cards, std::vector<BackdropSpec> backdrops, StripContent strip, bool reducedMotion = false,
               std::vector<Rect> bareAreas = {}, HWND veilBelow = nullptr, double veil = 0, bool still = false);
    // fromGesture: continue a scrub with the gesture spring instead of the exit spring.
    // veil: the Focus Dimmer comes back behind `selected` at this opacity; the last frame shows it, and the overview stays
    // up with it until clearVeil() (the dimmer must be up first, or the screen would brighten for a moment).
    // hold: the shell is still switching desktops. The overview ends as always, but its last picture (the cards on
    // their windows, the bare wallpaper) stays until release().
    LPARAM exit(HWND selected, bool fromGesture = false, double veil = 0, bool hold = false);
    void release();
    void clearVeil();  // after the overlay was hidden: veil off, kept thumbnails hidden
    // slideDir != 0: a desktop switch. The cards that left and the new ones slide toward -slideDir as one picture, the
    // backdrop crossfades with parallax (desktopTransition config). Another switch on the way continues from there.
    // gentle: cards making room for a dragged one; slower than the reaction to a closed window.
    // vanish: the card of this window, no longer in `cards`, shrinks and fades instead of disappearing.
    void relayout(std::vector<CardTarget> cards, int slideDir = 0, bool gentle = false, HWND vanish = nullptr);
    void setStrip(StripContent strip);
    void focus(HWND card);  // hover / keyboard selection; null clears
    void quickLook(HWND card, const Rect& r);  // enlarges the card to r and fades the others; null ends it
    void setFilter(std::vector<HWND> matches, bool active, std::wstring pillText = {});  // Type-to-Filter: dims non-matching cards + shows search pill
    // The card follows the mouse (at x, y, a point inside r) on top of the others and grows or shrinks to r's size;
    // null lets it spring to its slot with the speed of the mouse.
    void drag(HWND card, const Rect& r, double x = 0, double y = 0);
    void trafficHot(int button);  // hovered traffic-light button of the focused card, -1 none
    void cardClose(const Rect& r, float dpiScale, bool over);  // close button of the hovered card; empty rect = hidden
    // Gesture: p = 0 overview, 1 windows back in place; velocity in p per second. `grab`, with the first call of a gesture:
    // the progress it starts from (see exitProgress). Cards that are elsewhere join the line as the fingers move.
    void scrub(double p, double velocity, std::optional<double> grab = {});
    double exitProgress() const { return exitProgress_; }  // any thread: where the cards were in the last frame, as p of scrub()
    void cancelScrub();     // spring back to the overview

    bool recordSamples = false;  // set before start(); only bench runs drain takeSamples()
    std::vector<FrameSample> takeSamples();
    void simulateDeviceLoss() { loseDevice_ = true; }  // tests only: the next frame acts as if the GPU device was removed

private:
    enum class Cmd { Prepare, Warm, Enter, Exit, Relayout, Strip, Focus, QuickLook, Filter, Drag, TrafficHot, CardClose, Scrub, CancelScrub, ClearVeil, Release };
    struct Command {
        Cmd cmd;
        double postedAt = 0;
        std::vector<CardTarget> cards;
        std::vector<BackdropSpec> backdrops;
        std::vector<Rect> areas;  // Enter
        std::vector<HWND> hwnds;  // Filter matches
        std::wstring text;        // Search pill text
        StripContent strip;
        HWND hwnd = nullptr;  // Exit: selected; Relayout: vanishing; Focus, QuickLook, Drag: card
        int slideDir = 0;
        bool flag = false;    // Exit: from gesture; Enter: reduced motion; Relayout: gentle
        double p = 0, v = 0;  // Scrub; Drag: mouse x, y
        std::optional<double> grab;  // Scrub
        int hot = -1;         // TrafficHot
        Rect rect;            // QuickLook, Drag; CardClose (p: dpi scale, flag: mouse on the button)
        HWND veilHwnd = nullptr;  // Enter
        double veil = 0;          // Enter, Exit
        bool hold = false;        // Exit; Enter: still
        LPARAM exitId = 0;        // Exit
    };
    struct Card {
        CardTarget target;
        Thumbnail thumb;
        anim::VisualMotion motion;
        SceneRenderer::Label label;
        bool leaving = false;  // its desktop or window is gone from the overview; dropped once out of sight
        double page = 0;       // the desktop it is on, on the scale of deskPage_
    };

    void post(Command c);
    void veilBelow(HWND hwnd);
    void run();
    void handle(Command& cmd, double now);
    void applyFrame(double now);
    void dropCard(Card& c);
    Rect restRect(const Card& c) const;  // overview slot, enlarged when focused; the Quick Look or drag rect
    double restOpacity(const Card& c) const;
    Rect exitRect(const Card& c) const;  // where a gesture takes it at p = 1
    double measureExit(double now) const;
    double slideOffset(const Card& c, double now) const;  // px: how far its desktop is from the one shown
    anim::SpringParams slideSpring() const;
    void settle(Card& c, double now, const anim::SpringParams& spring);  // to its rest state; only fades under reduced motion
    void raiseCard(HWND hwnd, double now);
    bool createThumb(Card& c);
    void dropCards();
    void makeLabel(Card& c);          // from the last open if nothing changed, else drawn
    void placeLabel(Card& c, const Rect& r, double opacity);
    void placeDragged(Card& c, double now);
    void rebuildScene();              // after the GPU device was lost
    void retargetFocus(double now);
    void updateTraffic(const Card* card);  // geometry + raster for the focused card
    double nowSec() const;
    double frameTime() const;

    HWND overlay_ = nullptr, notify_ = nullptr;
    int width_ = 0, height_ = 0;
    AnimationConfig cfg_;
    std::thread thread_;
    HANDLE wake_ = nullptr;
    std::atomic<bool> running_{false};
    std::mutex mutex_;
    std::deque<Command> queue_;
    std::vector<FrameSample> samples_;  // guarded by mutex_

    // Compositor-thread state.
    SceneRenderer scene_;
    PresentStats presents_;  // bench only
    std::array<double, 4> prep_{};  // last open, ms: scene, new previews, labels, DWM taking them in
    int prepNew_ = 0;               // previews the last open had to make
    std::vector<Card> cards_;
    TransitionKind kind_ = TransitionKind::None;
    bool enterPending_ = false;  // an Enter is in flight; a Relayout must not swallow its EnterDone
    LPARAM exits_ = 0;      // UI thread: exits asked for
    LPARAM exitId_ = 0;     // the one running
    HWND selected_ = nullptr, focus_ = nullptr, zoom_ = nullptr;  // zoom_: card in Quick Look
    Rect zoomRect_;
    bool filterActive_ = false;
    std::vector<HWND> filterMatches_;
    HWND drag_ = nullptr;  // card under the mouse
    Rect dragRect_;
    double dragX_ = 0, dragY_ = 0, dragGx_ = 0, dragGy_ = 0;  // mouse; the grabbed point as a fraction of the card
    anim::AnimatedValue dragW_, dragAlpha_, dragDx_, dragDy_;  // width, opacity, distance still to catch up with the mouse
    double dragVx_ = 0, dragVy_ = 0, dragFrame_ = 0;           // speed of the card, handed to the spring on release
    Rect dragLast_;
    bool reduced_ = false;  // reduced motion, asked on every open
    double start_ = 0, lastFrame_ = 0, posted_ = 0;
    anim::AnimatedValue presence_;    // backdrop, strip and labels: 0 hidden, 1 shown
    anim::AnimatedValue bare_;        // wallpaper over the real windows while their cards are elsewhere
    std::vector<Rect> bareAreas_;
    double veil_ = 0;  // Focus Dimmer stand-in: veil_ * (1 - presence)
    std::atomic<double> exitProgress_{0.0};
    double grabP_ = 0, grabPresence_ = 0;  // the gesture started here; how far presence_ was from it
    bool regrab_ = false;                  // the cards were moved by something else in the middle of a gesture
    anim::AnimatedValue closeAlpha_, closeHot_;  // close button of the hovered card: shown, under the mouse
    Rect closeRect_;
    float closeDpi_ = 1.f;
    anim::AnimatedValue focusAlpha_;  // focus ring + shadow
    anim::AnimatedValue deskPage_;    // the desktop shown, counted in desktops from the last rest; moves everything of a slide
    bool hold_ = false;               // exit(): not finished before release()
    anim::AnimatedValue stripRingX_, stripShift_;
    StripContent strip_;
    std::vector<BackdropSpec> backdrops_;  // to rebuild the scene with
    struct ParkedLabel { HWND hwnd; SceneRenderer::Label label; };
    std::vector<ParkedLabel> parked_;      // of the last open: drawing text costs frames
    std::vector<Thumbnail> kept_;          // of the last open, invisible: creating them costs frames
    std::atomic<bool> loseDevice_{false};
    Rect lastFocusRect_;
    TrafficLights traffic_;  // of the focused card (kept while it fades out)
    int trafficHot_ = -1;
    LARGE_INTEGER qpcFreq_{};
};

}  // namespace mc
