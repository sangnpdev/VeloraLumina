#include "rendering/compositor_thread.h"

#include <windows.h>
#include <avrt.h>
#include <dcomp.h>
#include <dwmapi.h>
#include <objbase.h>

#include <algorithm>

#include "diagnostics/log.h"

namespace mc {

namespace {
constexpr double kJoinTravel = 0.25;  // gesture progress over which a caught card joins the line between its slot and its window
constexpr double kPositionEps = 0.5;          // px
constexpr double kAlphaEps = 1.0 / 512.0;
constexpr double kDragOpacity = 0.85;         // the desktop tile stays visible under the dragged card
constexpr double kMaxThrow = 4000.0;           // px/s a released card keeps at most
constexpr double kQuickLookOthers = 0.15;     // opacity of the other cards during Quick Look
constexpr double kVanishDuration = 0.2, kVanishScale = 0.82;  // a card whose window is being closed
constexpr double kBareOut = 0.09;             // s; the wallpaper gives way to the real windows
constexpr double kUnderVeil = 1.0 / 255.0;    // a card under the veil before it is up: unseen, but taken in by DWM
constexpr double kPageEps = 2.5e-4;            // of a desktop's width: half a pixel
constexpr double kLandedDistance = 12.0;      // px left to go: the real window can return without being seen twice
}  // namespace

void CompositorThread::start(HWND overlay, int width, int height, const AnimationConfig& cfg, HWND notify) {
    stop();
    overlay_ = overlay;
    notify_ = notify;
    width_ = width;
    height_ = height;
    cfg_ = cfg;
    QueryPerformanceFrequency(&qpcFreq_);
    wake_ = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    if (!wake_) { log::lastError("CreateEvent(compositor wake)"); return; }
    running_ = true;
    thread_ = std::thread([this] { run(); });
}

void CompositorThread::stop() {
    if (!thread_.joinable()) return;
    running_ = false;
    SetEvent(wake_);
    thread_.join();
    CloseHandle(wake_);
    wake_ = nullptr;
}

void CompositorThread::post(Command c) {
    c.postedAt = nowSec();
    { std::lock_guard l(mutex_); queue_.push_back(std::move(c)); }
    SetEvent(wake_);
}

void CompositorThread::prepare(std::vector<BackdropSpec> backdrops, StripContent strip) {
    Command c{Cmd::Prepare};
    c.backdrops = std::move(backdrops);
    c.strip = std::move(strip);
    post(std::move(c));
}
void CompositorThread::warm(std::vector<CardTarget> cards) {
    Command c{Cmd::Warm};
    c.cards = std::move(cards);
    post(std::move(c));
}
void CompositorThread::enter(std::vector<CardTarget> cards, std::vector<BackdropSpec> backdrops, StripContent strip, bool reducedMotion,
                             std::vector<Rect> bareAreas, HWND veilBelow, double veil, bool still) {
    Command c{Cmd::Enter};
    c.hold = still;
    c.areas = std::move(bareAreas);
    c.veilHwnd = veilBelow;
    c.veil = veil;
    c.flag = reducedMotion;
    c.cards = std::move(cards);
    c.backdrops = std::move(backdrops);
    c.strip = std::move(strip);
    post(std::move(c));
}
LPARAM CompositorThread::exit(HWND selected, bool fromGesture, double veil, bool hold) {
    Command c{Cmd::Exit};
    c.exitId = ++exits_;
    c.hold = hold;
    c.hwnd = selected;
    c.flag = fromGesture;
    c.veil = veil;
    post(std::move(c));
    return exits_;
}
void CompositorThread::release() { post(Command{Cmd::Release}); }
void CompositorThread::clearVeil() { post(Command{Cmd::ClearVeil}); }
void CompositorThread::relayout(std::vector<CardTarget> cards, int slideDir, bool gentle, HWND vanish) {
    Command c{Cmd::Relayout};
    c.hwnd = vanish;
    c.cards = std::move(cards);
    c.slideDir = slideDir;
    c.flag = gentle;
    post(std::move(c));
}
void CompositorThread::setStrip(StripContent strip) {
    Command c{Cmd::Strip};
    c.strip = std::move(strip);
    post(std::move(c));
}
void CompositorThread::focus(HWND card) {
    Command c{Cmd::Focus};
    c.hwnd = card;
    post(std::move(c));
}
void CompositorThread::quickLook(HWND card, const Rect& r) {
    Command c{Cmd::QuickLook};
    c.hwnd = card;
    c.rect = r;
    post(std::move(c));
}
void CompositorThread::setFilter(std::vector<HWND> matches, bool active, std::wstring pillText) {
    Command c{Cmd::Filter};
    c.hwnds = std::move(matches);
    c.flag = active;
    c.text = std::move(pillText);
    post(std::move(c));
}
void CompositorThread::drag(HWND card, const Rect& r, double x, double y) {
    Command c{Cmd::Drag};
    c.hwnd = card;
    c.rect = r;
    c.p = x;
    c.v = y;
    post(std::move(c));
}
void CompositorThread::trafficHot(int button) {
    Command c{Cmd::TrafficHot};
    c.hot = button;
    post(std::move(c));
}
void CompositorThread::cardClose(const Rect& r, float dpiScale, bool over) {
    Command c{Cmd::CardClose};
    c.rect = r;
    c.p = dpiScale;
    c.flag = over;
    post(std::move(c));
}
void CompositorThread::scrub(double p, double velocity, std::optional<double> grab) {
    Command c{Cmd::Scrub};
    c.grab = grab;
    c.p = p;
    c.v = velocity;
    post(std::move(c));
}
void CompositorThread::cancelScrub() { post(Command{Cmd::CancelScrub}); }

std::vector<FrameSample> CompositorThread::takeSamples() {
    std::lock_guard l(mutex_);
    return std::exchange(samples_, {});
}

double CompositorThread::nowSec() const {
    LARGE_INTEGER c;
    QueryPerformanceCounter(&c);
    return double(c.QuadPart) / double(qpcFreq_.QuadPart);
}

// The refresh this frame will be shown at, on the compositor's own grid. Our wake-up after the compositor clock varies
// from frame to frame; evaluated at wake-up, the animation stepped off the refresh grid by 0.8 to 4 ms at p99 (pace_err in
// benchmarks/run-phase1.ps1), so a fast card moved too far or not far enough for the time it was seen. On the grid: 0.002 ms.
double CompositorThread::frameTime() const {
    const double now = nowSec();
    DCOMPOSITION_FRAME_STATISTICS s{};
    if (!scene_.frameStatistics(s) || s.timeFrequency.QuadPart <= 0 || !s.currentCompositionRate.Numerator || !s.currentCompositionRate.Denominator)
        return now;
    const double f = double(s.timeFrequency.QuadPart);
    if (std::abs(double(s.currentTime.QuadPart) / f - now) > 0.05) return now;  // not our clock
    const double period = double(s.currentCompositionRate.Denominator) / double(s.currentCompositionRate.Numerator);
    const double last = double(s.lastFrameTime.QuadPart) / f;
    // DWM reports its frame up to one refresh ahead at times (measured). Further off either way, it is not a grid to trust.
    if (std::abs(now - last) > 2.0 * period) return now;
    return anim::nextFrameTime(now, last, period);
}

void CompositorThread::run() {
    log::write("compositor thread started");
    const HRESULT co = CoInitializeEx(nullptr, COINIT_MULTITHREADED);  // WIC
    // Scheduled like media playback, so a busy machine does not interrupt an animation. No cost while blocked.
    DWORD mmcssTask = 0;
    const HANDLE mmcss = AvSetMmThreadCharacteristicsW(L"DisplayPostProcessing", &mmcssTask);
    if (mmcss) AvSetMmThreadPriority(mmcss, AVRT_PRIORITY_HIGH);
    else log::lastError("AvSetMmThreadCharacteristics");
    if (!scene_.init(overlay_, width_, height_)) log::write("scene renderer unavailable: overview runs without backdrop, labels and strip");
    PostMessageW(notify_, kMsgReady, 0, 0);

    // Windows 11 API; resolved at runtime so the binary still loads where it is missing.
    using WaitClockFn = DWORD(WINAPI*)(UINT, const HANDLE*, DWORD);
    auto waitClock = reinterpret_cast<WaitClockFn>(GetProcAddress(GetModuleHandleW(L"dcomp.dll"), "DCompositionWaitForCompositorClock"));
    if (!waitClock) log::write("DCompositionWaitForCompositorClock unavailable, pacing with DwmFlush");

    while (running_) {
        if (kind_ == TransitionKind::None) {
            WaitForSingleObject(wake_, INFINITE);  // idle: no CPU until a command arrives
        } else if (waitClock) {
            // Not on wake_ as well: a 1000 Hz mouse would make us draw between refreshes. Commands wait for the next one.
            // The timeout is for displays that are off.
            if (waitClock(0, nullptr, 100) == WAIT_FAILED) log::lastError("DCompositionWaitForCompositorClock");
        } else {
            DwmFlush();
        }
        if (!running_) break;

        std::deque<Command> cmds;
        { std::lock_guard l(mutex_); cmds.swap(queue_); }
        // Never before the frame already shown: a retarget there would pull a card back by a hair.
        for (auto& c : cmds) handle(c, std::max(nowSec(), lastFrame_));
        if (kind_ != TransitionKind::None) applyFrame(frameTime());
    }

    dropCards();  // releases thumbnails on the owning thread
    kept_.clear();
    parked_.clear();
    scene_.reset();
    if (mmcss) AvRevertMmThreadCharacteristics(mmcss);
    if (SUCCEEDED(co)) CoUninitialize();
    log::write("compositor thread stopped");
}

void CompositorThread::dropCard(Card& c) {
    scene_.destroyLabel(c.label);
    c.thumb.reset();
}

void CompositorThread::dropCards() {
    for (auto& c : cards_) dropCard(c);
    cards_.clear();
}

void CompositorThread::makeLabel(Card& c) {
    const float d = c.target.dpiScale, width = float(c.target.overview.w);
    if (c.target.labelHeight <= 0) return;
    if (c.label.shows(c.target.title, c.target.icon, d)) return;  // a width that does not fit is redrawn once the card rests
    scene_.destroyLabel(c.label);
    auto it = std::find_if(parked_.begin(), parked_.end(), [&](const ParkedLabel& p) {
        return p.hwnd == c.target.hwnd && p.label.shows(c.target.title, c.target.icon, d) && p.label.fits(width);
    });
    if (it != parked_.end()) {
        c.label = std::exchange(it->label, {});
        scene_.unparkLabel(c.label);
    } else {
        c.label = scene_.createLabel(c.target.title, c.target.icon, width, c.target.labelHeight - std::round(6.f * d), d);
    }
}

void CompositorThread::placeLabel(Card& c, const Rect& r, double opacity) {
    scene_.placeLabel(c.label, r, restRect(c), opacity, std::round(6.f * c.target.dpiScale));
}

void CompositorThread::placeDragged(Card& c, double now) {
    const double w = dragW_.value(now), h = w * dragRect_.h / dragRect_.w;
    const Rect r{dragX_ - dragGx_ * w + dragDx_.value(now), dragY_ - dragGy_ * h + dragDy_.value(now), w, h};
    if (const double dt = now - dragFrame_; dt > 0 && !dragLast_.empty()) {
        const double k = std::min(1.0, dt / 0.03);  // averaged over about 30 ms: mouse reports do not come once per frame
        dragVx_ += ((r.cx() - dragLast_.cx()) / dt - dragVx_) * k;
        dragVy_ += ((r.cy() - dragLast_.cy()) / dt - dragVy_) * k;
    }
    dragLast_ = r;
    dragFrame_ = now;
    c.motion.jump(r, dragAlpha_.value(now), std::clamp(dragVx_, -kMaxThrow, kMaxThrow), std::clamp(dragVy_, -kMaxThrow, kMaxThrow));
}

void CompositorThread::rebuildScene() {
    log::write("scene device lost; rebuilding");
    parked_.clear();
    kept_.clear();
    std::vector<HWND> lost;
    for (auto& c : cards_) {  // visuals died with the device
        c.label = {};
        if (c.thumb.isVisual()) { c.thumb.reset(); lost.push_back(c.target.hwnd); }
    }
    if (!scene_.init(overlay_, width_, height_)) log::write("scene rebuild failed: continuing without chrome");
    scene_.setBackdrops(backdrops_, {cfg_.dimOpacity, cfg_.blurEnabled, cfg_.blurIntensity, cfg_.desktopParallax});
    scene_.setBareAreas(bareAreas_);
    scene_.setStrip(strip_);
    scene_.setCardClose(closeRect_, closeDpi_);
    for (auto c = cards_.rbegin(); c != cards_.rend(); ++c) {
        if (std::find(lost.begin(), lost.end(), c->target.hwnd) != lost.end()) createThumb(*c);
        if (!c->leaving) makeLabel(*c);
        if (focus_ && c->target.hwnd == focus_) { scene_.setFocusChrome(c->target.overview, c->target.dpiScale); updateTraffic(&*c); }
    }
}

bool CompositorThread::createThumb(Card& c) {
    for (auto& k : kept_) {
        if (!k.reusableFor(c.target.hwnd, c.target.sourceInWindow)) continue;
        c.thumb = std::move(k);
        return c.thumb.raise();  // the caller goes from the bottom-most window up
    }
    const ThumbnailLayer layer = cfg_.compositionThumbnails && scene_.ready() ? scene_.thumbnailLayer() : ThumbnailLayer{};
    if (c.thumb.create(overlay_, c.target.hwnd, c.target.sourceInWindow, layer)) return true;
    log::write("card skipped: no thumbnail for %p", static_cast<void*>(c.target.hwnd));
    return false;
}

double CompositorThread::slideOffset(const Card& c, double now) const { return (c.page - deskPage_.value(now)) * c.target.monitor.w; }

// Critically damped, 99 % of the way after desktopTransition.duration.
anim::SpringParams CompositorThread::slideSpring() const {
    const double w = 6.64 / std::max(cfg_.desktopDuration, 0.01);
    return {w * w, 1.0, 1.0, 0.0};
}

Rect CompositorThread::restRect(const Card& c) const {
    if (drag_ && c.target.hwnd == drag_) return dragRect_;
    if (zoom_ && c.target.hwnd == zoom_) return zoomRect_;
    return c.target.hwnd == focus_ && focus_ && !reduced_ ? scaled(c.target.overview, cfg_.hoverScale) : c.target.overview;
}

double CompositorThread::restOpacity(const Card& c) const {
    if (drag_ && c.target.hwnd == drag_) return kDragOpacity;
    if (zoom_ && c.target.hwnd != zoom_) return kQuickLookOthers;
    if (filterActive_ && std::find(filterMatches_.begin(), filterMatches_.end(), c.target.hwnd) == filterMatches_.end())
        return 0.18;
    return 1.0;
}

void CompositorThread::settle(Card& c, double now, const anim::SpringParams& spring) {
    if (!reduced_) {
        c.motion.springTo(restRect(c), restOpacity(c), now, spring);
        return;
    }
    c.motion.jump(restRect(c), c.motion.opacity(now));
    c.motion.easeTo(restRect(c), restOpacity(c), now, cfg_.dimInDuration, cfg_.dimInEasing);
}

// A visual moves to the top of its layer. DWM draws plain thumbnails in registration order: registering again does it.
void CompositorThread::raiseCard(HWND hwnd, double now) {
    for (auto& c : cards_) {
        if (c.target.hwnd != hwnd || c.thumb.raise()) continue;
        Thumbnail fresh;
        if (fresh.create(overlay_, c.target.hwnd, c.target.sourceInWindow)) {
            fresh.update(c.motion.rect(now), c.motion.opacity(now));
            c.thumb = std::move(fresh);  // old handle released after the new one is visible
        }
    }
}

void CompositorThread::veilBelow(HWND hwnd) {
    auto it = std::find_if(cards_.begin(), cards_.end(), [&](const Card& c) { return hwnd && c.target.hwnd == hwnd && !c.leaving; });
    scene_.setVeilBelow(it != cards_.end() ? it->thumb.visual() : nullptr);
}

void CompositorThread::updateTraffic(const Card* card) {
    if (!card || !cfg_.trafficLights) return;
    const float d = card->target.dpiScale, gap = std::round(6.f * d);
    traffic_ = layoutTrafficLights(card->target.overview, gap, card->target.labelHeight - gap, d, {cfg_.trafficDiameter, cfg_.trafficSpacing});
    scene_.setTrafficLights(traffic_, d, trafficHot_);
}

void CompositorThread::retargetFocus(double now) {
    for (auto& c : cards_)
        if (!c.leaving) settle(c, now, cfg_.hoverSpring);
}

void CompositorThread::handle(Command& cmd, double now) {
    const BackdropStyle style{cfg_.dimOpacity, cfg_.blurEnabled, cfg_.blurIntensity, cfg_.desktopParallax};
    TransitionKind next = kind_ == TransitionKind::None ? TransitionKind::Interaction : kind_;

    switch (cmd.cmd) {
    case Cmd::Prepare:
        backdrops_ = cmd.backdrops;
        strip_ = cmd.strip;
        scene_.setBackdrops(cmd.backdrops, style);
        scene_.setBareAreas(bareAreas_);
        scene_.setStrip(cmd.strip);
        scene_.commit();
        return;  // no animation

    case Cmd::Warm: {
        // Previews and labels as the first open would make them, kept invisible like those of a closed overview. New
        // previews cost the first open ~20 ms with 20 windows (made, then taken in by DWM); kept ones cost nothing.
        if (kind_ != TransitionKind::None || !cards_.empty()) return;  // the overview is up and made its own
        for (std::size_t i = cmd.cards.size(); i-- > 0;) {  // bottom-most first, as an open adds them
            const CardTarget& t = cmd.cards[i];
            if (std::any_of(kept_.begin(), kept_.end(), [&](const Thumbnail& k) { return k.reusableFor(t.hwnd, t.sourceInWindow); })) continue;
            Card c;
            c.target = t;
            if (createThumb(c) && c.thumb.isVisual() && c.thumb.update(t.real, 0.0)) kept_.push_back(std::move(c.thumb));
            c.thumb.reset();  // a plain DWM thumbnail is not kept (ADR-013)
            makeLabel(c);
            if (c.label.visual) {
                scene_.parkLabel(c.label);
                parked_.push_back({t.hwnd, std::exchange(c.label, {})});
            }
        }
        scene_.commit();
        scene_.trim();
        return;
    }

    case Cmd::ClearVeil:
        veil_ = 0;
        scene_.placeVeil(0);
        for (auto& k : kept_) k.hide();
        scene_.commit();
        return;

    case Cmd::Release:
        hold_ = false;
        return;  // the exit is still running

    case Cmd::Strip: {
        const double before = strip_.tiles.empty() ? 0.0 : scene_.stripTileX(0) + stripShift_.value(now);
        const bool had = !strip_.tiles.empty();
        strip_ = cmd.strip;
        scene_.setStrip(strip_);
        if (const double d = before - scene_.stripTileX(0); had && !strip_.tiles.empty() && !reduced_ && std::abs(d) > kPositionEps) {
            // A desktop came or went: the tiles are drawn at their new places and glide there from the old ones.
            stripRingX_.jump(stripRingX_.value(now) + stripShift_.value(now) - d);
            stripShift_.jump(d);
            stripShift_.springTo(0.0, now, slideSpring(), kPositionEps);
        }
        if (reduced_) stripRingX_.jump(scene_.stripTileX(strip_.current));
        else stripRingX_.springTo(scene_.stripTileX(strip_.current), now, cfg_.hoverSpring, kPositionEps);
        break;
    }

    case Cmd::Focus: {
        focus_ = cmd.hwnd;
        auto it = std::find_if(cards_.begin(), cards_.end(), [&](const Card& c) { return c.target.hwnd == focus_ && !c.leaving; });
        if (it == cards_.end()) focus_ = nullptr;
        else {
            scene_.setFocusChrome(it->target.overview, it->target.dpiScale);
            trafficHot_ = -1;
            updateTraffic(&*it);
        }
        focusAlpha_.springTo(focus_ ? 1.0 : 0.0, now, cfg_.hoverSpring, kAlphaEps);
        retargetFocus(now);
        break;
    }

    case Cmd::QuickLook:
        zoom_ = cmd.hwnd;
        zoomRect_ = cmd.rect;
        if (zoom_) raiseCard(zoom_, now);
        focusAlpha_.springTo(focus_ && !zoom_ ? 1.0 : 0.0, now, cfg_.hoverSpring, kAlphaEps);  // the ring is drawn for the slot size
        retargetFocus(now);
        break;

    case Cmd::Filter: {
        filterActive_ = cmd.flag;
        filterMatches_ = std::move(cmd.hwnds);
        const Rect mon = !backdrops_.empty() ? backdrops_.front().monitor : Rect{0, 0, double(width_), double(height_)};
        const float dpi = strip_.dpiScale > 0.f ? strip_.dpiScale : 1.f;
        scene_.setSearchPill(filterActive_ ? cmd.text : std::wstring{}, mon, dpi);
        scene_.commit();
        retargetFocus(now);
        break;
    }

    case Cmd::Drag:
        if (!cmd.hwnd) {
            const HWND released = std::exchange(drag_, nullptr);
            for (auto& c : cards_) {
                if (c.leaving || c.target.hwnd != released) continue;
                if (now - dragFrame_ > 0.06) c.motion.jump(c.motion.rect(now), c.motion.opacity(now));  // the mouse stood still
                settle(c, now, cfg_.entranceSpring);
            }
            break;
        }
        if (cmd.rect.empty()) break;
        dragX_ = cmd.p;
        dragY_ = cmd.v;
        if (cmd.hwnd != drag_) {  // picked up: from where it is to the mouse, without a jump
            raiseCard(cmd.hwnd, now);
            drag_ = cmd.hwnd;
            dragGx_ = (cmd.p - cmd.rect.x) / cmd.rect.w;
            dragGy_ = (cmd.v - cmd.rect.y) / cmd.rect.h;
            dragVx_ = dragVy_ = 0;
            dragLast_ = {};
            for (auto& c : cards_) {
                if (c.target.hwnd != drag_ || c.leaving) continue;
                const Rect r = c.motion.rect(now);
                dragW_.jump(r.w);
                dragAlpha_.jump(c.motion.opacity(now));
                dragDx_.jump(r.x + dragGx_ * r.w - dragX_);
                dragDy_.jump(r.y + dragGy_ * r.h - dragY_);
            }
            if (reduced_) {
                dragW_.jump(cmd.rect.w);
                dragAlpha_.jump(kDragOpacity);
                dragDx_.jump(0.0);
                dragDy_.jump(0.0);
            }
            dragAlpha_.springTo(kDragOpacity, now, cfg_.entranceSpring, kAlphaEps);
            dragDx_.springTo(0.0, now, cfg_.exitSpring, kPositionEps);
            dragDy_.springTo(0.0, now, cfg_.exitSpring, kPositionEps);
        }
        if (reduced_) dragW_.jump(cmd.rect.w);
        else if (cmd.rect.w != dragW_.target()) dragW_.springTo(cmd.rect.w, now, cfg_.entranceSpring, kPositionEps);
        dragRect_ = cmd.rect;
        break;

    case Cmd::CardClose:
        if (!cmd.rect.empty()) {
            if (!(cmd.rect == closeRect_)) {  // on another card: it grows there, it does not travel
                closeAlpha_.jump(0.0);
                closeHot_.jump(0.0);
            }
            closeRect_ = cmd.rect;
            closeDpi_ = float(cmd.p);
            scene_.setCardClose(closeRect_, closeDpi_);
        }
        if (reduced_) {
            closeAlpha_.jump(cmd.rect.empty() ? 0.0 : 1.0);
            closeHot_.jump(cmd.flag ? 1.0 : 0.0);
        } else {
            closeAlpha_.springTo(cmd.rect.empty() ? 0.0 : 1.0, now, cfg_.exitSpring, kAlphaEps);
            closeHot_.springTo(cmd.flag ? 1.0 : 0.0, now, cfg_.exitSpring, kAlphaEps);
        }
        break;

    case Cmd::TrafficHot: {
        trafficHot_ = cmd.hot;
        auto it = std::find_if(cards_.begin(), cards_.end(), [&](const Card& c) { return c.target.hwnd == focus_ && !c.leaving; });
        if (it != cards_.end()) updateTraffic(&*it);
        break;
    }

    case Cmd::Scrub: {
        zoom_ = drag_ = nullptr;
        auto shown = [](double p) { return std::clamp(1.0 - p, 0.0, 1.0); };
        // Under reduced motion it still follows the fingers, but fades instead of moving.
        auto opacityAt = [&](const Card& c, double p) { return reduced_ || c.target.minimized ? shown(p) : 1.0; };
        if (cmd.grab || regrab_) {
            grabP_ = cmd.grab.value_or(cmd.p);
            grabPresence_ = presence_.value(now) - shown(grabP_);
            for (auto& c : cards_)
                if (!c.leaving) c.motion.grab(c.target.overview, exitRect(c), grabP_, opacityAt(c, grabP_), now);
            regrab_ = false;
        }
        const double keep = std::max(0.0, 1.0 - std::abs(cmd.p - grabP_) / kJoinTravel);
        for (auto& c : cards_)
            if (!c.leaving) c.motion.scrub(c.target.overview, exitRect(c), cmd.p, cmd.v, opacityAt(c, cmd.p), keep);
        presence_.jump(std::clamp(shown(cmd.p) + grabPresence_ * keep, 0.0, 1.0), -cmd.v);
        focusAlpha_.jump(0.0);
        focus_ = nullptr;
        break;
    }

    case Cmd::CancelScrub:
        for (auto& c : cards_)
            if (!c.leaving) settle(c, now, cfg_.gestureSpring);
        presence_.springTo(1.0, now, cfg_.gestureSpring, kAlphaEps);
        break;

    case Cmd::Exit: {
        selected_ = cmd.hwnd;
        exitId_ = cmd.exitId;
        focus_ = nullptr;
        zoom_ = drag_ = nullptr;
        filterActive_ = false;
        filterMatches_.clear();
        scene_.setSearchPill({}, {}, 1.f);
        const anim::SpringParams& spring = cmd.flag ? cfg_.gestureSpring : cfg_.exitSpring;
        hold_ = cmd.hold;
        if (deskPage_.settled(now)) {  // else the desktop being left goes on sliding out
            for (auto& c : cards_)
                if (c.leaving) dropCard(c);
            std::erase_if(cards_, [](const Card& c) { return c.leaving; });
        }
        for (auto& c : cards_) {
            if (c.leaving) continue;
            const bool toReal = c.target.hwnd == selected_ || !c.target.minimized;
            if (reduced_) c.motion.easeTo(c.motion.rect(now), 0.0, now, cfg_.dimOutDuration, cfg_.dimOutEasing);
            else if (toReal) c.motion.springTo(c.target.real, 1.0, now, spring);
            else c.motion.springTo(scaled(c.motion.rect(now), cfg_.minimizedStartScale), 0.0, now, spring);
        }
        // Back to the real stacking order: Quick Look or a drag may have raised a card. The cards do not overlap yet.
        for (auto c = cards_.rbegin(); c != cards_.rend(); ++c) c->thumb.raise();
        if (selected_) raiseCard(selected_, now);  // lands on top
        veil_ = cmd.veil;
        veilBelow(selected_);
        presence_.easeTo(0.0, now, cfg_.dimOutDuration, cfg_.dimOutEasing);
        focusAlpha_.easeTo(0.0, now, cfg_.dimOutDuration, cfg_.dimOutEasing);
        enterPending_ = false;
        next = TransitionKind::Exit;
        break;
    }

    case Cmd::Enter:
    case Cmd::Relayout: {
        const bool entering = cmd.cmd == Cmd::Enter;
        const double prepBegin = nowSec();
        int newPreviews = 0;
        double previewMs = 0, labelMs = 0;
        regrab_ = true;
        if (entering) {
            reduced_ = cmd.flag;
            filterActive_ = false;
            filterMatches_.clear();
            zoom_ = drag_ = nullptr;
            backdrops_ = cmd.backdrops;
            scene_.setBackdrops(cmd.backdrops, style);
            strip_ = cmd.strip;
            scene_.setStrip(strip_);
            stripRingX_.jump(scene_.stripTileX(strip_.current));
            focus_ = nullptr;
            focusAlpha_.jump(0.0);
            deskPage_.jump(0.0);
            stripShift_.jump(0.0);
            hold_ = false;
            bareAreas_ = reduced_ ? std::vector<Rect>{} : std::move(cmd.areas);  // reduced motion: cards fade into the real windows
            scene_.setBareAreas(bareAreas_);
        }
        const double prepScene = nowSec();
        // Thumbnails first, bottom-most first so the top window is on top. The clock starts after this work: otherwise the
        // first frame shows the cards already on their way, a visible jump away from the real windows.
        std::vector<Card> fresh(cmd.cards.size());
        std::vector<Card*> from(cmd.cards.size(), nullptr);  // same window in the current layout
        for (std::size_t i = cmd.cards.size(); i-- > 0;) {
            fresh[i].target = cmd.cards[i];
            auto old = std::find_if(cards_.begin(), cards_.end(), [&](const Card& o) { return o.target.hwnd == cmd.cards[i].hwnd; });
            if (old != cards_.end() && old->thumb) {
                from[i] = &*old;
                fresh[i].label = std::move(old->label);
                old->label = {};
            } else {
                const bool kept = std::any_of(kept_.begin(), kept_.end(), [&](const Thumbnail& k) { return k.reusableFor(cmd.cards[i].hwnd, cmd.cards[i].sourceInWindow); });
                const double t0 = nowSec();
                createThumb(fresh[i]);
                if (!kept) previewMs += (nowSec() - t0) * 1000.0, ++newPreviews;
            }
            const double t0 = nowSec();
            makeLabel(fresh[i]);  // never while something moves: text costs frames
            labelMs += (nowSec() - t0) * 1000.0;
        }
        const double prepCards = nowSec();
        for (auto& p : parked_) scene_.destroyLabel(p.label);
        parked_.clear();
        kept_.clear();  // windows that are gone, resized or on another desktop
        if (entering) {
            // DWM needs a few refreshes to take in many new thumbnails. Let it do that while every card still covers its
            // own window, where a late frame cannot be seen. The windows the Focus Dimmer darkens show through their cards
            // until the veil is up in the first frame: bright pictures would light them up for those refreshes.
            const auto lit = std::find_if(fresh.begin(), fresh.end(), [&](const Card& c) { return c.target.hwnd == cmd.veilHwnd; });
            const std::size_t firstDimmed = lit == fresh.end() ? 0 : std::size_t(lit - fresh.begin()) + 1;  // fresh[0] is the top
            for (std::size_t i = 0; i < fresh.size(); ++i) {
                Card& c = fresh[i];
                if (c.thumb && !c.target.minimized && !reduced_) c.thumb.update(c.target.real, cmd.veil > 0 && i >= firstDimmed ? kUnderVeil : 1.0);
            }
            if (scene_.commit()) scene_.waitForCommit();
            prep_ = {(prepScene - prepBegin) * 1000.0, previewMs, labelMs, (nowSec() - prepCards) * 1000.0};  // logged after the first frame
            prepNew_ = newPreviews;
        }
        const int dir = entering ? 0 : cmd.slideDir;
        const bool slide = dir != 0 && !reduced_;
        if (slide && newPreviews > 0) {  // as for an open: DWM takes the new previews in before they have to move
            for (auto& c : fresh)
                if (c.thumb) c.thumb.update(c.target.overview, kUnderVeil);
            if (scene_.commit()) scene_.waitForCommit();
        }
        now = nowSec();
        if (slide && !bareAreas_.empty()) bare_.jump(1.0);  // from an exit that was letting the windows show again
        if (slide) deskPage_.springTo(deskPage_.target() + dir, now, slideSpring(), kPageEps);
        const double page = deskPage_.target();
        std::vector<bool> moved(cards_.size(), false);  // explicit: a card whose thumbnail died must still be dropped
        for (std::size_t i = 0; i < cmd.cards.size(); ++i) {
            Card& c = fresh[i];
            c.page = page;
            if (Card* old = from[i]) {
                moved[std::size_t(old - cards_.data())] = true;
                c.thumb = std::move(old->thumb);
                c.motion = old->motion;  // continue from the current position and velocity
                // On both desktops: it stays where it is while they slide past (the same spring, the other way).
                if (old->page != page) c.motion.shiftX((old->page - page) * c.target.monitor.w, now);
                settle(c, now, old->page != page ? slideSpring() : entering || cmd.flag ? cfg_.entranceSpring : cfg_.exitSpring);
            } else if (reduced_) {
                c.motion = anim::VisualMotion(c.target.real.w, c.target.real.h);
                c.motion.jump(restRect(c), 0.0);
                settle(c, now, cfg_.entranceSpring);
            } else if (dir != 0) {
                // Arrives with the new desktop: at its place there, and the slide brings it in (slideOffset).
                c.motion = anim::VisualMotion(c.target.real.w, c.target.real.h);
                c.motion.jump(c.target.overview, 1.0);
            } else {
                c.motion = anim::VisualMotion(c.target.real.w, c.target.real.h);
                if (entering && !c.target.minimized) c.motion.jump(c.target.real, 1.0);
                else c.motion.jump(scaled(c.target.overview, cfg_.minimizedStartScale), 0.0);
                const double delay = entering ? anim::staggerDelay(i, cmd.cards.size(), cfg_.staggerStep, cfg_.staggerMax) : 0.0;
                c.motion.springTo(c.target.overview, 1.0, now, entering ? cfg_.entranceSpring : cfg_.exitSpring, delay);
            }
        }
        for (std::size_t k = 0; k < cards_.size(); ++k) {
            Card& o = cards_[k];
            if (moved[k]) continue;
            if (dir == 0 && o.thumb && (o.leaving || (cmd.hwnd && o.target.hwnd == cmd.hwnd))) {
                if (!o.leaving) {
                    o.leaving = true;
                    const Rect r = o.motion.rect(now);
                    o.motion.easeTo(reduced_ ? r : scaled(r, kVanishScale), 0.0, now, kVanishDuration, cfg_.dimOutEasing);
                }
                fresh.push_back(std::move(o));
                continue;
            }
            if (dir != 0 && o.thumb && (reduced_ || o.page != page)) {
                // Cards of the desktop being left go with it; under reduced motion they fade.
                if (reduced_ && !o.leaving) o.motion.easeTo(o.motion.rect(now), 0.0, now, cfg_.desktopDuration, cfg_.desktopEasing);
                o.leaving = true;
                fresh.push_back(std::move(o));
            } else {
                dropCard(o);
            }
        }
        cards_ = std::move(fresh);
        if (focus_ && std::none_of(cards_.begin(), cards_.end(), [&](const Card& c) { return c.target.hwnd == focus_ && !c.leaving; })) {
            focus_ = nullptr;
            if (slide) focusAlpha_.jump(0.0);  // its card slides away; a ring fading out in place would stay behind
            else focusAlpha_.springTo(0.0, now, cfg_.hoverSpring, kAlphaEps);
        }
        if (entering) {
            if (cmd.hold) presence_.jump(0.0);
            else presence_.easeTo(1.0, now, cfg_.dimInDuration, cfg_.dimInEasing);
            bare_.jump(1.0);  // the cards cover their windows now
            veil_ = cmd.veil;
            veilBelow(cmd.veilHwnd);
            enterPending_ = true;
            next = TransitionKind::Enter;
        } else if (next != TransitionKind::Enter && next != TransitionKind::Exit) {
            next = TransitionKind::Relayout;
        }
        break;
    }
    }

    // Only a command that starts a transition restarts its clock: hovering during the entrance must not.
    if (kind_ == TransitionKind::None || cmd.cmd == Cmd::Enter || cmd.cmd == Cmd::Exit || cmd.cmd == Cmd::Relayout) {
        start_ = now;
        posted_ = cmd.postedAt;
        lastFrame_ = -1.0;
        if (recordSamples) {
            std::lock_guard l(mutex_);
            if (kind_ != TransitionKind::None && !samples_.empty()) samples_.back().shown = presents_.result();  // interrupted
            presents_.begin();
        }
    }
    kind_ = next;
}

Rect CompositorThread::exitRect(const Card& c) const {
    if (reduced_) return c.target.overview;
    return c.target.minimized ? scaled(c.target.overview, cfg_.minimizedStartScale) : c.target.real;
}

double CompositorThread::measureExit(double now) const {
    // How far all cards together are on their way to their windows. Not the enlarged ones: those are off the line at rest.
    double along = 0.0, length = 0.0;
    for (const auto& c : cards_) {
        if (reduced_ || c.leaving || c.target.minimized || c.target.hwnd == focus_ || c.target.hwnd == zoom_ || c.target.hwnd == drag_) continue;
        const Rect &a = c.target.overview, b = exitRect(c), r = c.motion.rect(now);
        const double dx = b.cx() - a.cx(), dy = b.cy() - a.cy(), dw = b.w - a.w;
        along += (r.cx() - a.cx()) * dx + (r.cy() - a.cy()) * dy + (r.w - a.w) * dw;
        length += dx * dx + dy * dy + dw * dw;
    }
    return std::clamp(length > 1.0 ? along / length : 1.0 - presence_.value(now), 0.0, 1.0);
}

void CompositorThread::applyFrame(double now) {
    const double began = nowSec();  // `now` is when the frame is seen, a little ahead of the wall clock
    const double t = now - start_;
    const double presence = std::clamp(presence_.value(now), 0.0, 1.0);
    bool done = presence_.settled(now) && focusAlpha_.settled(now) && closeAlpha_.settled(now) && closeHot_.settled(now) && deskPage_.settled(now) && stripRingX_.settled(now) &&
                stripShift_.settled(now) && !hold_;

    bool landed = true;  // every card that ends as a window is nearly there
    if (drag_) done = done && dragW_.settled(now) && dragAlpha_.settled(now) && dragDx_.settled(now) && dragDy_.settled(now);
    for (auto& c : cards_) {
        if (drag_ && c.target.hwnd == drag_ && !c.leaving) placeDragged(c, now);
        const double slid = slideOffset(c, now);
        Rect r = c.motion.rect(now);
        r.x += slid;
        const double opacity = c.motion.opacity(now);
        if (c.thumb && !c.thumb.update(r, opacity, slid != 0 ? c.target.monitor : Rect{})) {
            log::write("thumbnail update failed for %p, releasing", static_cast<void*>(c.target.hwnd));
            c.thumb.reset();
        }
        double labelOpacity = opacity * presence * std::clamp(1.0 - 2.0 * std::abs(slid) / std::max(c.target.monitor.w, 1.0), 0.0, 1.0);
        if (c.target.hwnd == focus_ && !c.leaving) {
            lastFocusRect_ = r;
            scene_.placeFocus(r, focusAlpha_.value(now) * presence * opacity);
            scene_.placeTraffic(focusAlpha_.value(now) * presence * opacity);
            // The circles sit in the label row: hide the title while it would run into them.
            if (!traffic_.empty() && cfg_.trafficLights && r.cx() - c.label.groupW / 2 < traffic_.zone.right() + 8.0 * c.target.dpiScale)
                labelOpacity *= 1.0 - focusAlpha_.value(now);
        }
        placeLabel(c, r, labelOpacity);
        const Rect& home = c.target.real;
        if (!c.leaving && (c.target.hwnd == selected_ || !c.target.minimized))
            landed = landed && std::abs(r.x - home.x) + std::abs(r.y - home.y) + std::abs(r.w - home.w) + std::abs(r.h - home.h) < kLandedDistance;
        done = done && c.motion.settled(now);
    }
    scene_.placeCardClose(closeRect_, closeAlpha_.value(now), closeHot_.value(now));
    if (!focus_ && !lastFocusRect_.empty()) {  // fade out in place
        scene_.placeFocus(lastFocusRect_, focusAlpha_.value(now) * presence);
        scene_.placeTraffic(focusAlpha_.value(now) * presence);
    }
    if (done && kind_ != TransitionKind::Exit && !drag_) {  // a title cut for, or too long for, another slot width: redraw it at rest
        for (auto& c : cards_) {
            if (c.leaving || !c.label.visual || c.label.fits(float(c.target.overview.w))) continue;
            scene_.destroyLabel(c.label);
            makeLabel(c);
            placeLabel(c, c.motion.rect(now), c.motion.opacity(now) * presence);
            done = !c.label.visual;
            break;  // one per frame
        }
    }
    for (auto& c : cards_)
        if (c.leaving && (c.page == deskPage_.target() ? c.motion.settled(now) : deskPage_.settled(now))) dropCard(c);
    std::erase_if(cards_, [&](const Card& c) { return c.leaving && !c.thumb && !c.label.visual; });

    if (deskPage_.settled(now) && deskPage_.target() != 0) {  // at rest the desktop shown is page 0 again
        for (auto& c : cards_) c.page -= deskPage_.target();
        deskPage_.jump(0.0);
    }
    if (kind_ == TransitionKind::Exit && !bareAreas_.empty()) {  // the windows return, with their shadows, as the cards land on them
        if (landed && !hold_ && bare_.target() > 0) bare_.easeTo(0.0, now, kBareOut, cfg_.dimOutEasing);
        done = done && landed && bare_.settled(now);
    }
    scene_.placeBackdrop(presence, deskPage_.value(now), bare_.value(now));
    scene_.placeVeil(veil_ * (1.0 - presence));
    scene_.placeStrip(presence, stripRingX_.value(now), stripShift_.value(now));
    if (scene_.ready() && (loseDevice_.exchange(false) || !scene_.commit())) {
        rebuildScene();
        done = false;  // the new visuals are empty until the next frame
    }
    const double work = nowSec() - began;
    if (lastFrame_ < 0 && kind_ == TransitionKind::Enter)
        log::write("open: first frame %.1f ms after the command (scene %.1f, %d new previews %.1f, labels %.1f, DWM took them in %.1f)",
                   (began + work - posted_) * 1000.0, prep_[0], prepNew_, prep_[1], prep_[2], prep_[3]);

    if (recordSamples) {
        std::lock_guard l(mutex_);
        const bool first = lastFrame_ < 0;
        presents_.poll();
        samples_.push_back({int(kind_), int(cards_.size()), t * 1000.0, first ? 0.0 : (now - lastFrame_) * 1000.0, work * 1000.0,
                            first ? (began + work - posted_) * 1000.0 : 0.0, done ? presents_.result() : PresentStats::Result{}});
    }
    lastFrame_ = now;
    exitProgress_ = measureExit(now);

    if (!done) return;
    if (kind_ != TransitionKind::Interaction)
        log::write("transition %d done after %.0f ms, presence=%.2f, cards=%zu", int(kind_), t * 1000.0, presence, cards_.size());
    const TransitionKind finished = kind_;
    kind_ = TransitionKind::None;
    if (finished == TransitionKind::Exit) {
        for (auto& c : cards_) {
            if (!c.label.visual) continue;
            scene_.parkLabel(c.label);
            parked_.push_back({c.target.hwnd, std::exchange(c.label, {})});
        }
        for (auto& c : cards_) {
            if (!c.thumb.isVisual()) continue;
            if (veil_ <= 0) c.thumb.update(c.target.real, 0.0);  // else clearVeil(): until the dimmer is back, the overview shows it
            kept_.push_back(std::move(c.thumb));
        }
        dropCards();
        scene_.commit();
        scene_.trim();
        PostMessageW(notify_, kMsgExitDone, reinterpret_cast<WPARAM>(selected_), exitId_);
    } else if (enterPending_) {  // Enter, or a Relayout/interaction that interrupted it
        enterPending_ = false;
        PostMessageW(notify_, kMsgEnterDone, 0, 0);
    }
}

}  // namespace mc
