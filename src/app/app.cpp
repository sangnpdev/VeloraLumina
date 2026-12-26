#include "app/app.h"

#include <dwmapi.h>
#include <windowsx.h>

#include <shellscalingapi.h>
#include <shldisp.h>
#include <shobjidl.h>
#include <wtsapi32.h>
#include <wrl/client.h>

#include <algorithm>
#include <bit>
#include <chrono>
#include <cstdio>
#include <map>
#include <optional>
#include <thread>
#include <utility>

#include "app/autostart.h"
#include "app/overlay_window.h"
#include "diagnostics/log.h"

namespace mc {

using Microsoft::WRL::ComPtr;

namespace {

std::wstring widen(const std::string& utf8) {
    if (utf8.empty()) return {};
    std::wstring w(utf8.size(), L' ');
    w.resize(MultiByteToWideChar(CP_UTF8, 0, utf8.data(), int(utf8.size()), w.data(), int(w.size())));
    return w;
}
constexpr int kHotkeyId = 1, kHotkeyBridgeWin = 2, kHotkeyBridge = 3, kHotkeyAppExpose = 4,
              kHotkeyDesktopPrevWin = 5, kHotkeyDesktopPrev = 6, kHotkeyDesktopNextWin = 7, kHotkeyDesktopNext = 8,
              kHotkeySearchWin = 19, kHotkeySearch = 20,
              kHotkeySwitch = 21, kHotkeySwitchShift = 22, kHotkeyFocus = 23, kHotkeyFocusShift = 24;
constexpr int kHotkeyTileLeft = 10, kHotkeyTileRight = 11, kHotkeyTileUp = 12, kHotkeyTileDown = 13, kHotkeyTileCenter = 14,
              kHotkeyTilePin = 15, kHotkeyTileNextMon = 16, kHotkeySameAppNext = 17, kHotkeySameAppPrev = 18;

// Lower-case full path of the process that owns `h` ("" when it cannot be read, e.g. an elevated process).
std::wstring exePathOfWindow(HWND h) {
    DWORD pid = 0;
    // The frame of a UWP app belongs to ApplicationFrameHost.exe, the same for all of them; the app is the process of its CoreWindow.
    const HWND core = FindWindowExW(h, nullptr, L"Windows.UI.Core.CoreWindow", nullptr);
    GetWindowThreadProcessId(core ? core : h, &pid);
    std::wstring path;
    if (HANDLE p = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid)) {
        wchar_t buf[MAX_PATH * 2];
        DWORD n = DWORD(std::size(buf));
        if (QueryFullProcessImageNameW(p, 0, buf, &n)) path.assign(buf, n);
        CloseHandle(p);
    }
    for (auto& c : path) c = wchar_t(towlower(c));
    return path;
}
constexpr UINT_PTR kTimerBenchOpen = 1, kTimerBenchClose = 2, kTimerRefresh = 3, kTimerScrubEnd = 4, kTimerSwipeLock = 5, kTimerExitSwitch = 6, kTimerMove = 7, kTimerPlace = 8, kTimerClose = 9, kTimerCloseCheck = 10, kTimerTileVerify = 11, kTimerSwitch = 12, kTimerWallpaper = 13;
// A destroyed window has no picture any more, so WM_CLOSE waits for the card to fade (the compositor takes 200 ms).
constexpr UINT kCloseDelayMs = 210, kCloseCheckMs = 2000, kStayOnTopMs = 1000;
constexpr UINT kPlaceDelayMs = 70;  // over a place before the cards make room
constexpr UINT kNewDesktopTimeoutMs = 4000;  // creating a desktop, or coming back from it
constexpr UINT kJumpTimeoutMs = 1500;    // the shell reports a jump within 60 ms, 785 ms when still busy with the one before (measured)
constexpr UINT kSwitchTimeoutMs = 1500;  // per desktop: a shortcut is reported after 320 to 580 ms (measured)
constexpr UINT kShellSlideMs = 360;      // after that report its own animation runs for 300 to 340 ms (measured)
constexpr UINT kWallpaperMs = 3000;      // after a desktop switch, until Explorer answers quickly again
constexpr UINT kMoveTimeoutMs = 1000;   // Explorer does not answer: give up on the move
constexpr double kScrubTravel = 600.0;  // wheel units for a full scrub (5 mouse-wheel notches)
constexpr double kSwipeTravelMm = 38.0; // three fingers on a touchpad, for a full scrub
constexpr int kSwipeThreshold = 240;    // horizontal wheel units for one desktop step
App* g_app = nullptr;  // single instance; needed by the WinEvent callback

// QPC-based clock: GetTickCount64's ~16 ms steps are too coarse for a velocity estimate.
double steadySeconds() { return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(); }
}  // namespace

int App::run(HINSTANCE inst, const Options& opt) {
    opt_ = opt;
    g_app = this;
    loadConfig();
    if (!opt_.benchClass.empty()) rules_.allowClasses = {opt_.benchClass};

    wm_.init();
    overlay_ = createOverlayWindow(inst, &App::wndProc, this);
    if (!overlay_) return 1;
    startCompositor();

    // The configured hotkey (none by default) always works (fallback when Win+Tab takeover is off or unavailable).
    // Bench runs leave every hotkey and the hook to the user's own instance.
    if (opt_.benchCycles == 0) {
        SetProcessShutdownParameters(0x3FF, 0);  // the end of the session reaches us before the apps we write down (ADR-022)
        registerPrimaryHotkeys();
        registerTilingHotkeys();
        startTakeover();
        tray_.add(overlay_, inst);
        configureSearch();
        configureSwitcher();
    }

    if (desktops_.init()) desktopState_ = desktops_.read();
    loadUserApps();
    // The user's own switch (settings window / tray) wins over config.json.
    if (userApps_.featureEnabled.value_or(cfg_.edgePocEnabled) && opt_.benchCycles == 0) edgeOverlays_.start(inst, widen(cfg_.edgePocTitle), overlayRules());
    if (opt_.benchCycles == 0) {
        WTSRegisterSessionNotification(overlay_, NOTIFY_FOR_THIS_SESSION);
        effects_.init(inst);
        applyHotCorners();
        focusDimmer_.configure(inst, cfg_.focusDimmerEnabled, cfg_.focusDimmerOpacity);
    }
    if (opt_.settings) openSettings();
    if (opt_.effectsSettings) openControlCenter(ui::ControlCenterPage::Effects);
    if (opt_.controlCenter) openControlCenter(ui::ControlCenterPage::Home);
    // First-run welcome: open Control Center Home once so new users discover shortcuts and controls.
    if (opt_.benchCycles == 0 && !opt_.show && !opt_.settings && !opt_.effectsSettings && !opt_.controlCenter && !configExisted_) {
        saveConfig();
        configExisted_ = true;
        openControlCenter(ui::ControlCenterPage::Home);
    }

    benchStart_ = GetTickCount64();
    if (opt_.benchCycles > 0 && opt_.benchDelayMs > 0) SetTimer(overlay_, kTimerBenchOpen, UINT(opt_.benchDelayMs), nullptr);  // a cold first open, as a user's
    else if (opt_.benchCycles > 0 || opt_.show) open();

    // Event-driven loop: window messages, plus the registry event that signals desktop changes.
    for (;;) {
        HANDLE ev = desktops_.changeEvent();
        const DWORD r = MsgWaitForMultipleObjectsEx(ev ? 1 : 0, &ev, INFINITE, QS_ALLINPUT, MWMO_INPUTAVAILABLE);
        if (ev && r == WAIT_OBJECT_0) {
            desktops_.rearm();  // re-arm before reading so no change is missed
            onDesktopChanged();
        }
        MSG msg;
        bool quit = false;
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
            if (msg.message == WM_QUIT) { quit = true; break; }
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        if (quit) break;
    }

    // Shutdown order: keyboard hook (Win+Tab back to Windows first) -> compositor (thumbnails, GPU) -> hooks.
    // The overlay is already destroyed.
    trayFlyout_.close();
    decorate_.close();
    controlCenter_.close();
    updater_.cancelAndJoin();
    windowPin_.clearAll();
    focusDimmer_.stop();
    hotCorners_.stop();
    effects_.shutdown();
    edgeOverlays_.stop();
    hook_.stop();
    comp_.stop();
    unhookWindowEvents();
    g_app = nullptr;
    return 0;
}

void App::hookWindowEvents() {
    if (!hooks_.empty()) return;
    // Two narrow ranges: destroy/show/hide and cloak/uncloak. Location changes are excluded on
    // purpose: they fire on every mouse move.
    for (auto [first, last] : {std::pair{EVENT_OBJECT_DESTROY, EVENT_OBJECT_HIDE}, std::pair{EVENT_OBJECT_CLOAKED, EVENT_OBJECT_UNCLOAKED}})
        if (HWINEVENTHOOK h = SetWinEventHook(first, last, nullptr, &App::winEventProc, 0, 0, WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS))
            hooks_.push_back(h);
        else
            log::lastError("SetWinEventHook");
}

void App::unhookWindowEvents() {
    for (HWINEVENTHOOK h : hooks_) UnhookWinEvent(h);
    hooks_.clear();
}

void App::onDesktopChanged() {
    auto s = desktops_.read();
    if (!s) return;
    const int before = desktopState_ ? desktopState_->current : -1;
    const DesktopId beforeId = before >= 0 ? desktopState_->desktops[before].id : DesktopId{};
    const bool switched = s->current >= 0 && !(s->desktops[s->current].id == beforeId);
    desktopState_ = s;
    if (newDesktop_ == NewDesktop::Creating && s->current >= 0 && s->desktops.size() > beforeNew_.desktops.size() &&
        (newHome_.isNull() ? s->current > 0 : beforeNew_.indexOf(s->desktops[s->current].id) < 0)) {
        newDesktop_ = NewDesktop::Moving;
        if (newHome_.isNull()) newHome_ = s->desktops.front().id;  // the only desktop had no id until now
        startMove(moving_, newHome_, s->desktops[s->current].id, *s);
        return;
    }
    if (newDesktop_ == NewDesktop::None && (state_ == State::Open || state_ == State::Opening)) comp_.setStrip(stripContent());  // names, count, current
    if (!switched) return;  // e.g. a rename, or a desktop added elsewhere
    log::write("desktop: now %d of %zu", s->current, s->desktops.size());

    const bool jumped = std::exchange(jumping_, false);
    desktops_.endJump();
    shellSlideUntil_ = jumped ? 0 : GetTickCount64() + kShellSlideMs;
    // Continue a switch that is not where it should be, after each confirmed change.
    const bool requested = pendingDesktop_ >= 0;
    if (requested) {
        const int steps = switchSteps(s->current, std::min(pendingDesktop_, int(s->desktops.size()) - 1));
        if (steps == 0 || !goToward(pendingDesktop_)) {
            pendingDesktop_ = -1;
            KillTimer(overlay_, kTimerSwitch);
            if (exitAfterSwitch_) SetTimer(overlay_, kTimerExitSwitch, jumped ? 1 : kShellSlideMs, nullptr);
        }
    }
    // Remove a desktop that was not current: reached it -> Ctrl+Win+F4 (only after checking its id);
    // removed -> back to the desktop the user was on.
    if (!removeId_.isNull() && pendingDesktop_ < 0) {
        if (s->indexOf(removeId_) < 0) {
            removeId_ = {};
            const int back = s->indexOf(std::exchange(returnId_, {}));
            if (back >= 0) requestDesktop(back);
        } else if (!(s->desktops[s->current].id == removeId_) || s->desktops.size() < 2 || !desktops_.removeCurrent()) {
            removeId_ = returnId_ = {};  // the switch went elsewhere: never remove a desktop we did not aim at
        }
    }
    if (newDesktop_ != NewDesktop::None) {
        // Back home: give the shell a moment to uncloak the windows, then update the overview once.
        if (newDesktop_ == NewDesktop::Returning && s->desktops[s->current].id == newHome_) SetTimer(overlay_, kTimerMove, 150, nullptr);
        return;
    }
    if (state_ == State::Open || state_ == State::Opening) {
        // A switch of ours is on screen already; this only corrects the windows if they turned out to be others. For any
        // other switch the shell slides the whole screen, the overview included: a slide of ours would double it.
        refreshWindows();
        if (!requested) previous_ = topWindow();  // the window of the desktop just left would switch back to it
    }
    // Notify Velora Effects of verified virtual desktop change for strict desktop isolation & E41 veil.
    if (s->current >= 0 && s->current < int(s->desktops.size())) {
        std::uint64_t tok = 14695981039346656037ull;
        for (std::uint8_t b : s->desktops[s->current].id.bytes) { tok ^= b; tok *= 1099511628211ull; }
        const int beforeIdx = s->indexOf(beforeId);
        const int dir = beforeIdx < 0 ? 1 : (s->current > beforeIdx ? 1 : -1);
        effects_.onDesktopChanged(tok, true, dir);
    } else {
        effects_.onDesktopChanged(0, false, 0);
    }
}

bool App::goToward(int index) {
    const int steps = switchSteps(desktopState_->current, std::min(index, int(desktopState_->desktops.size()) - 1));
    if (steps == 0) return false;
    jumping_ = !jumpBroken_ && desktops_.jump(desktopState_->desktops[desktopState_->current + steps].id, overlay_);
    if (!jumping_ && !desktops_.step(steps > 0 ? 1 : -1)) return false;
    SetTimer(overlay_, kTimerSwitch, jumping_ ? kJumpTimeoutMs : kSwitchTimeoutMs, nullptr);
    return true;
}

void App::requestDesktop(int index, bool land) {
    removeId_ = returnId_ = {};  // any other switch cancels a pending removal
    exitAfterSwitch_ = false;
    if (!desktopState_ || desktopState_->current < 0) return;
    index = std::clamp(index, 0, int(desktopState_->desktops.size()) - 1);
    const int from = shownDesktop();
    if (index == from) return;
    // A switch on its way is not repeated: onDesktopChanged goes on from where it ends, back too.
    if (pendingDesktop_ < 0 && !goToward(index)) return;
    pendingDesktop_ = index;
    if (newDesktop_ != NewDesktop::None || (state_ != State::Open && state_ != State::Opening)) return;
    comp_.setStrip(stripContent());
    refreshWindows(index > from ? 1 : -1, land);
    if (land) close(topWindow(), "desktop");
}

void App::slideDesktop(int direction) {
    if (!desktopState_ || desktopState_->current < 0 || newDesktop_ != NewDesktop::None) return;
    const int to = (slideTo_ >= 0 ? slideTo_ : shownDesktop()) + direction;
    if (to < 0 || to >= int(desktopState_->desktops.size())) return;
    if (slideTo_ >= 0) { slideTo_ = to; return; }  // pressed again before the first one could start
    if (state_ == State::Open || state_ == State::Opening) { requestDesktop(to); return; }
    // Only where the slide can be ours from start to end; otherwise as if we had not taken the keys.
    if (state_ == State::Idle && !jumpBroken_ && systemAnimationsOn() && cfg_.compositionThumbnails && thumbnailVisualsSupported()) {
        appFilter_.clear();
        open(false, true);
        // The shell must not switch before our pictures are on screen, or the other desktop flashes up before the slide
        // (seen when the first frame took 180 ms): kMsgEnterDone starts it.
        slideTo_ = to;
        return;
    } else if (state_ == State::Closing && veilable_ && !jumpBroken_) {
        state_ = State::Open;  // still sliding, or an overview on its way out: goes on from where the cards are
    } else {
        desktops_.step(direction);
        return;
    }
    startSlide(to);
}

void App::startSlide(int to) {
    requestDesktop(to, true);
    if (state_ != State::Closing) close(previous_, "no desktop switch");
}

void App::finishLanding() {
    exitAfterSwitch_ = false;
    pendingDesktop_ = -1;
    const HWND h = std::exchange(landing_, nullptr);
    if (h && !IsIconic(h)) WindowManager::activate(h);
    comp_.release();
}

void App::removeDesktop(int index) {
    if (!desktopState_ || desktopState_->current < 0 || desktopState_->desktops.size() < 2) return;
    if (index < 0 || index >= int(desktopState_->desktops.size())) return;
    log::write("desktop: remove %d (current %d)", index, desktopState_->current);
    if (index == desktopState_->current) { desktops_.removeCurrent(); return; }
    const DesktopId target = desktopState_->desktops[index].id, back = desktopState_->desktops[desktopState_->current].id;
    requestDesktop(index);
    if (pendingDesktop_ >= 0) { removeId_ = target; returnId_ = back; }
}

int App::stripTileAt(double x, double y) const {
    for (std::size_t i = 0; i < stripLayout_.tiles.size(); ++i)
        if (stripLayout_.tiles[i].contains(x, y) || (i < stripLayout_.closes.size() && stripLayout_.closes[i].contains(x, y))) return int(i);
    return -1;
}

void App::updateCardClose(double x, double y) {
    const int fi = focusIndex();
    const Rect r = fi >= 0 && fi < int(slots_.size()) ? cardCloseButton(scaled(slots_[fi], cfg_.hoverScale), windows_[fi].dpiScale) : Rect{};
    const bool over = !r.empty() && r.contains(x, y);
    if (r == cardClose_ && over == cardCloseOver_) return;
    cardClose_ = r;
    cardCloseOver_ = over;
    comp_.cardClose(r, fi >= 0 ? windows_[fi].dpiScale : 1.f, over);
}

void App::openAppExpose() {
    // The app of the foreground window. Nothing usable (desktop, taskbar, an elevated app): the normal overview.
    const HWND fg = GetForegroundWindow();
    appFilter_ = fg && fg != overlay_ ? exePathOfWindow(fg) : std::wstring{};
    std::vector<WindowInfo> probe = wm_.enumerate(rules_);
    applyAppFilter(probe);
    if (probe.empty()) appFilter_.clear();  // the foreground window is not one the overview shows (e.g. the desktop)
    char path[MAX_PATH * 3];
    path[WideCharToMultiByte(CP_UTF8, 0, appFilter_.c_str(), int(appFilter_.size()), path, sizeof path - 1, nullptr, nullptr)] = 0;
    log::write("open: app expose (%s, %zu windows)", appFilter_.empty() ? "no app: all windows" : path, appFilter_.empty() ? size_t(0) : probe.size());
    open();
}

void App::applyAppFilter(std::vector<WindowInfo>& windows) const {
    if (appFilter_.empty()) return;
    std::erase_if(windows, [&](const WindowInfo& w) { return exePathOfWindow(w.hwnd) != appFilter_; });
}

// Windows plays the closing animation of a window above our overlay, at its real size and place: a flash. Off for a window
// we close, on again if it stays.
static void setWindowTransitions(HWND h, bool on) {
    const BOOL off = !on;
    const HRESULT hr = DwmSetWindowAttribute(h, DWMWA_TRANSITIONS_FORCEDISABLED, &off, sizeof off);
    if (FAILED(hr) && IsWindow(h)) log::write("window transitions of %p not changed: 0x%08lX", static_cast<void*>(h), static_cast<unsigned long>(hr));
}

void App::settleCloses(bool all) {
    std::erase_if(closing_, [&](HWND h) {
        if (std::find(closeQueue_.begin(), closeQueue_.end(), h) != closeQueue_.end()) return false;
        if (!IsWindow(h)) return true;
        if (!all && IsWindowEnabled(h)) return false;  // disabled: it shows a question ("Save changes?")
        setWindowTransitions(h, true);
        return true;
    });
}

std::vector<WindowInfo> App::desktopWindows() const {
    if (pendingDesktop_ < 0 || newDesktop_ != NewDesktop::None || pendingDesktop_ >= int(desktopState_->desktops.size())) return wm_.enumerate(rules_);
    const GUID id = std::bit_cast<GUID>(desktopState_->desktops[pendingDesktop_].id.bytes);
    return wm_.enumerate(rules_, &id);
}

void App::refreshWindows(int slideDir, bool land) {
    KillTimer(overlay_, kTimerRefresh);
    if ((state_ != State::Open && state_ != State::Opening) || newDesktop_ != NewDesktop::None) return;
    auto fresh = desktopWindows();
    applyAppFilter(fresh);
    settleCloses(false);
    std::erase_if(fresh, [&](const WindowInfo& w) { return dismissed_.contains(w.hwnd) || closing_.contains(w.hwnd) || (land && w.minimized); });
    auto sameSet = [&] {
        if (fresh.size() != windows_.size()) return false;
        for (auto& w : fresh)
            if (std::none_of(windows_.begin(), windows_.end(), [&](const WindowInfo& o) { return o.hwnd == w.hwnd; })) return false;
        return true;
    };
    if (!slideDir && sameSet()) return;
    quickLook(nullptr);
    windows_ = std::move(fresh);
    if (slideDir) previous_ = topWindow();  // the window of the desktop just left would switch back to it
    if (previous_ && !IsWindow(previous_)) previous_ = nullptr;
    if (focus_ && std::none_of(windows_.begin(), windows_.end(), [&](const WindowInfo& w) { return w.hwnd == focus_; })) focus_ = nullptr;
    log::write("windows changed while open: %zu now, slide %d%s", windows_.size(), slideDir, land ? ", landing" : "");
    if (land) {
        useRealSlots();
        auto there = cards();
        for (auto& c : there) c.labelHeight = 0;
        comp_.relayout(std::move(there), slideDir);
        return;
    }
    comp_.relayout(plan(), slideDir);
    if (drag_) {
        beginRearrange();  // the old slots are gone; a vanished window ends the drag
        if (arrange_.members.empty()) endDrag(false);
    }
}

EdgePoc::Rules App::overlayRules() const {
    EdgePoc::Rules r;
    r.data = cfg_.edgePocRegistry;
    // The older lists in config.json: opt in / out by exe name (an explicit "apps" entry wins).
    for (const auto& e : cfg_.edgePocExtraApps) r.data.apps.try_emplace(lowerExe(widen(e))).first->second.enabled.emplace(true);
    for (const auto& e : cfg_.edgePocExcludeApps) r.data.apps[lowerExe(widen(e))].enabled = false;
    // The user's own choices (tray menu) win over the config file.
    // Field by field: turning an app off in the tray must not drop its "side" / "height" from the config file.
    for (const auto& [exe, s] : userApps_.apps) {
        AppSettings& t = r.data.apps[exe];
        if (s.enabled) t.enabled = s.enabled;
        if (s.heightLogical) t.heightLogical = s.heightLogical;
        if (s.side) t.side = s.side;
        if (s.nativeButtons) t.nativeButtons = s.nativeButtons;
        if (s.dotsWidth) t.dotsWidth = s.dotsWidth;
    }
    for (const auto& w : userApps_.windows) r.data.windows.push_back(w);
    r.data.mode = userApps_.mode;
    if (userApps_.animations) r.data.animations = userApps_.animations;
    if (userApps_.side) r.data.side = userApps_.side;
    return r;
}

void App::loadUserApps() {
    userApps_ = {};
    userApps_.mode = cfg_.edgePocRegistry.mode;  // until the user changes it, the config file decides
    const std::wstring path = log::directory() + L"\\apps.json";
    FILE* f = nullptr;
    if (_wfopen_s(&f, path.c_str(), L"rb") || !f) return;
    std::string text;
    char buf[4096];
    for (std::size_t n; (n = fread(buf, 1, sizeof buf, f)) > 0;) text.append(buf, n);
    fclose(f);
    const auto parsed = json::parse(text);
    std::vector<std::string> errs;
    RegistryData d = userApps_;
    if (parsed.value) parseRegistry(*parsed.value, "apps.json", d, errs);
    else errs.push_back("apps.json is not valid JSON: " + parsed.error);
    for (const auto& e : errs) log::write("apps.json: %s", e.c_str());
    if (errs.empty()) userApps_ = std::move(d);  // a file with any error is ignored as a whole, like config.json
}

bool App::saveUserApps() const {
    const std::wstring path = log::directory() + L"\\apps.json", tmp = path + L".tmp";
    const std::string text = toJson(userApps_);
    FILE* f = nullptr;
    if (_wfopen_s(&f, tmp.c_str(), L"wb") || !f) return false;
    const bool wrote = fwrite(text.data(), 1, text.size(), f) == text.size();
    fclose(f);
    if (!wrote || !MoveFileExW(tmp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING)) {  // replace atomically
        DeleteFileW(tmp.c_str());
        log::write("apps.json could not be saved");
        return false;
    }
    return true;
}

void App::setOverlaysRunning(bool on) {
    userApps_.featureEnabled = on;
    saveUserApps();
    if (on) edgeOverlays_.start(GetModuleHandleW(nullptr), widen(cfg_.edgePocTitle), overlayRules());
    else edgeOverlays_.stop();
}

void App::openSettings() {
    openControlCenter(ui::ControlCenterPage::TrafficLights);
}

bool App::saveConfig() const {
    const std::wstring path = opt_.configPath.empty() ? log::directory() + L"\\config.json" : opt_.configPath;
    const std::wstring tmp = path + L".tmp";
    const std::string text = serializeAnimationConfig(cfg_);
    FILE* f = nullptr;
    if (_wfopen_s(&f, tmp.c_str(), L"wb") || !f) return false;
    const bool wrote = fwrite(text.data(), 1, text.size(), f) == text.size();
    fclose(f);
    if (!wrote || !MoveFileExW(tmp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING)) {
        DeleteFileW(tmp.c_str());
        log::write("config: failed to save %ls", path.c_str());
        return false;
    }
    log::write("config: saved %ls", path.c_str());
    return true;
}

void App::registerPrimaryHotkeys() {
    if (!overlay_ || opt_.benchCycles > 0) return;
    UnregisterHotKey(overlay_, kHotkeyId);
    UnregisterHotKey(overlay_, kHotkeyAppExpose);
    Hotkey hk;
    if (!parseHotkey(cfg_.hotkey, hk))
        log::write("no overview hotkey");  // empty = off; config load rejects any other unparsable chord
    else if (!RegisterHotKey(overlay_, kHotkeyId, hk.mods | MOD_NOREPEAT, hk.vk))
        log::write("ERROR RegisterHotKey(%s) failed: GetLastError=%lu (1409: another app already uses this chord)", cfg_.hotkey.c_str(), GetLastError());
    else
        log::write("hotkey %s registered", cfg_.hotkey.c_str());
    Hotkey ax;
    if (!parseHotkey(cfg_.appExposeHotkey, ax)) parseHotkey("Ctrl+Shift+Alt+Down", ax);
    if (!RegisterHotKey(overlay_, kHotkeyAppExpose, ax.mods | MOD_NOREPEAT, ax.vk))
        log::write("ERROR RegisterHotKey(%s, App Expose) failed: GetLastError=%lu", cfg_.appExposeHotkey.c_str(), GetLastError());
    else
        log::write("app expose hotkey %s registered", cfg_.appExposeHotkey.c_str());
}

void App::registerTilingHotkeys() {
    if (!overlay_ || opt_.benchCycles > 0) return;
    for (int id : {kHotkeyTileLeft, kHotkeyTileRight, kHotkeyTileUp, kHotkeyTileDown, kHotkeyTileCenter,
                   kHotkeyTilePin, kHotkeyTileNextMon, kHotkeySameAppNext, kHotkeySameAppPrev})
        UnregisterHotKey(overlay_, id);
    if (cfg_.tilingHotkeys) {
        const UINT mods = MOD_CONTROL | MOD_ALT | MOD_WIN | MOD_NOREPEAT;
        RegisterHotKey(overlay_, kHotkeyTileLeft, mods, VK_LEFT);
        RegisterHotKey(overlay_, kHotkeyTileRight, mods, VK_RIGHT);
        RegisterHotKey(overlay_, kHotkeyTileUp, mods, VK_UP);
        RegisterHotKey(overlay_, kHotkeyTileDown, mods, VK_DOWN);
        RegisterHotKey(overlay_, kHotkeyTileCenter, mods, 'C');
        RegisterHotKey(overlay_, kHotkeyTilePin, mods, 'T');
        RegisterHotKey(overlay_, kHotkeyTileNextMon, mods, 'M');
    }
    if (cfg_.sameAppCycleHotkey) {
        RegisterHotKey(overlay_, kHotkeySameAppNext, MOD_ALT | MOD_NOREPEAT, VK_OEM_3);
        RegisterHotKey(overlay_, kHotkeySameAppPrev, MOD_ALT | MOD_SHIFT | MOD_NOREPEAT, VK_OEM_3);
    }
}

void App::cycleSameAppWindow(bool reverse) {
    if (state_ != State::Idle) return;
    const HWND fg = GetForegroundWindow();
    if (!fg || fg == overlay_) return;
    const std::wstring exe = exePathOfWindow(fg);
    if (exe.empty()) return;

    std::vector<WindowInfo> wins = wm_.enumerate(rules_);
    std::vector<HWND> same;
    for (const auto& w : wins) {
        if (exePathOfWindow(w.hwnd) == exe) same.push_back(w.hwnd);
    }
    if (same.size() < 2) return;
    // Stable HWND order: avoids the ever-shifting MRU order of Windows Alt+Tab.
    std::sort(same.begin(), same.end(), [](HWND a, HWND b) {
        return reinterpret_cast<uintptr_t>(a) < reinterpret_cast<uintptr_t>(b);
    });
    std::size_t cur = 0;
    for (std::size_t i = 0; i < same.size(); ++i)
        if (same[i] == fg) { cur = i; break; }
    const HWND next = same[ui::nextCycleIndex(same.size(), cur, reverse)];
    if (next && next != fg) WindowManager::activate(next);
}

void App::toggleShowDesktop() {
    ComPtr<IShellDispatch4> shell;
    if (SUCCEEDED(CoCreateInstance(CLSID_Shell, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&shell))) && shell) {
        shell->ToggleDesktop();
    }
}

void App::applyHotCorners() {
    if (opt_.benchCycles > 0) return;
    const std::array<std::string, 4> actions = {
        cfg_.hotCornerTopLeft, cfg_.hotCornerTopRight, cfg_.hotCornerBottomLeft, cfg_.hotCornerBottomRight
    };
    hotCorners_.configure(GetModuleHandleW(nullptr), actions, [this](const std::string& action) {
        if (action == "overview") {
            if (state_ == State::Open || state_ == State::Opening) close(previous_, "hot corner");
            else { log::write("open: hot corner"); appFilter_.clear(); open(); }
        } else if (action == "appExpose") {
            if (state_ == State::Open || state_ == State::Opening) close(previous_, "hot corner");
            else openAppExpose();
        } else if (action == "showDesktop") {
            if (state_ == State::Open || state_ == State::Opening) close(previous_, "hot corner");
            toggleShowDesktop();
        }
    });
}

void App::updateSearchFilter() {
    if (state_ != State::Open && state_ != State::Opening) return;
    if (searchQuery_.empty()) {
        comp_.setFilter({}, false, {});
        return;
    }
    std::vector<HWND> matches;
    for (const auto& w : windows_) {
        if (ui::matchesWindowSearch(w.title, searchQuery_)) matches.push_back(w.hwnd);
    }
    wchar_t pill[160];
    const wchar_t* prefix = (cfg_.language == "vi") ? L"Lọc: " : L"Filter: ";
    swprintf_s(pill, L"%ls%ls   •   %zu/%zu   •   Esc", prefix, searchQuery_.c_str(), matches.size(), windows_.size());
    comp_.setFilter(matches, true, pill);
    if (!matches.empty()) {
        const bool focusInMatches = std::find(matches.begin(), matches.end(), focus_) != matches.end();
        if (!focusInMatches) setFocus(matches.front());
    }
}

// The hook turns the keys it takes into Ctrl+Alt+F-key chords (plus Win while the user holds it); all of them are ours.
void App::startTakeover() {
    for (int id = kHotkeyDesktopPrevWin; id <= kHotkeyDesktopNext; ++id) UnregisterHotKey(overlay_, id);
    UnregisterHotKey(overlay_, kHotkeySearchWin);
    UnregisterHotKey(overlay_, kHotkeySearch);
    UnregisterHotKey(overlay_, kHotkeySwitch);
    UnregisterHotKey(overlay_, kHotkeySwitchShift);
    UnregisterHotKey(overlay_, kHotkeyBridgeWin);
    UnregisterHotKey(overlay_, kHotkeyBridge);
    if (!cfg_.takeoverWinTab || opt_.noTakeover) {
        log::write("Win+Tab takeover off (%s)", opt_.noTakeover ? "--no-takeover" : "config");
        return;
    }
    auto bridge = [&](int withWin, int without, WORD key) {
        return RegisterHotKey(overlay_, withWin, MOD_WIN | MOD_CONTROL | MOD_ALT | MOD_NOREPEAT, key) &&
               RegisterHotKey(overlay_, without, MOD_CONTROL | MOD_ALT | MOD_NOREPEAT, key);
    };
    if (!bridge(kHotkeyBridgeWin, kHotkeyBridge, KeyboardHook::kBridgeKey)) {
        log::lastError("RegisterHotKey(bridge Ctrl+Alt+F24): Win+Tab takeover disabled");
        return;
    }
    desktopKeys_ = bridge(kHotkeyDesktopPrevWin, kHotkeyDesktopPrev, KeyboardHook::kDesktopPrevKey) &&
                   bridge(kHotkeyDesktopNextWin, kHotkeyDesktopNext, KeyboardHook::kDesktopNextKey);
    if (!desktopKeys_) log::lastError("RegisterHotKey(bridge Ctrl+Alt+F21/F22): Ctrl+Win+Left/Right stay with Windows");
    searchKey_ = bridge(kHotkeySearchWin, kHotkeySearch, KeyboardHook::kSearchKey);
    if (!searchKey_) log::lastError("RegisterHotKey(bridge Ctrl+Alt+F20): Win+S stays with Windows");
    switchKey_ = RegisterHotKey(overlay_, kHotkeySwitch, MOD_CONTROL | MOD_ALT | MOD_NOREPEAT, KeyboardHook::kSwitchKey) &&
                 RegisterHotKey(overlay_, kHotkeySwitchShift, MOD_CONTROL | MOD_ALT | MOD_SHIFT | MOD_NOREPEAT, KeyboardHook::kSwitchKey);
    UnregisterHotKey(overlay_, kHotkeyFocus);
    UnregisterHotKey(overlay_, kHotkeyFocusShift);
    RegisterHotKey(overlay_, kHotkeyFocus, MOD_CONTROL | MOD_ALT | MOD_NOREPEAT, KeyboardHook::kFocusKey);
    RegisterHotKey(overlay_, kHotkeyFocusShift, MOD_CONTROL | MOD_ALT | MOD_SHIFT | MOD_NOREPEAT, KeyboardHook::kFocusKey);
    if (!switchKey_) log::lastError("RegisterHotKey(bridge Ctrl+Alt+F19): Alt+Tab stays with Windows");
    if (!hook_.start(opt_.hookAcceptInjected, cfg_.winKeyAlone)) log::write("Win+Tab takeover unavailable: hook not installed");
    updateDesktopKeys();
}

void App::updateDesktopKeys() {
    KeyboardHook::takeDesktopKeys(desktopKeys_ && (cfg_.slideDesktopKeys || state_ == State::Open || state_ == State::Opening));
    const bool search = searchKey_ && search_.ready();  // else the keys stay with Windows
    KeyboardHook::takeSearchKey(search);
    KeyboardHook::takeSearchTap(search && cfg_.searchWithWinKey);
    KeyboardHook::takeCapsLock(hook_.active() && cfg_.capsLockOverview);
    // The open overview is a window of its own to Windows' Alt+Tab, as before.
    KeyboardHook::takeAltTab(switchKey_ && switcher_.ready() && state_ != State::Open && state_ != State::Opening ? overlay_ : nullptr);
    configureTouchpad();
}

void App::configureSwitcher() {
    switcher_.configure(GetModuleHandleW(nullptr), cfg_.appSwitcher, [this] { return wm_.enumerate(rules_); }, [this] { hook_.joinSwitch(); });
    updateDesktopKeys();
}

void App::configureSearch() {
    search_.configure(GetModuleHandleW(nullptr), cfg_.search, [this] {
        if (state_ == State::Idle && !controlCenter_.isOpen()) trimWorkingSet();
    }, [this] { openPrevious(); });
    updateDesktopKeys();
}

void App::toggleSearch() {
    if (state_ == State::Idle) { search_.toggle(); return; }
    searchDue_ = true;
    close(previous_, "search");
}

void App::applyConfigChanges(const AnimationConfig& next) {
    const bool searchChanged = next.search != cfg_.search, switcherChanged = next.appSwitcher != cfg_.appSwitcher;
    const bool hookChanged = (next.takeoverWinTab != cfg_.takeoverWinTab) || (next.winKeyAlone != cfg_.winKeyAlone);
    const bool hkChanged = (next.hotkey != cfg_.hotkey) || (next.appExposeHotkey != cfg_.appExposeHotkey);
    const bool tileHkChanged = (next.tilingHotkeys != cfg_.tilingHotkeys) || (next.sameAppCycleHotkey != cfg_.sameAppCycleHotkey);
    const bool hcChanged = (next.hotCornerTopLeft != cfg_.hotCornerTopLeft) || (next.hotCornerTopRight != cfg_.hotCornerTopRight) ||
                           (next.hotCornerBottomLeft != cfg_.hotCornerBottomLeft) || (next.hotCornerBottomRight != cfg_.hotCornerBottomRight);
    const bool dimChanged = (next.focusDimmerEnabled != cfg_.focusDimmerEnabled) || (next.focusDimmerOpacity != cfg_.focusDimmerOpacity);
    const bool compChanged = (next.dimOpacity != cfg_.dimOpacity) || (next.blurEnabled != cfg_.blurEnabled) ||
                             (next.blurIntensity != cfg_.blurIntensity) || (next.hoverScale != cfg_.hoverScale) ||
                             (next.entranceSpring.stiffness != cfg_.entranceSpring.stiffness) ||
                             (next.entranceSpring.dampingRatio != cfg_.entranceSpring.dampingRatio) ||
                             (next.exitSpring.stiffness != cfg_.exitSpring.stiffness) ||
                             (next.exitSpring.dampingRatio != cfg_.exitSpring.dampingRatio);
    cfg_ = next;
    saveConfig();

    if (hkChanged) registerPrimaryHotkeys();
    if (tileHkChanged) registerTilingHotkeys();
    if (hcChanged) applyHotCorners();
    if (dimChanged && opt_.benchCycles == 0)
        focusDimmer_.configure(GetModuleHandleW(nullptr), cfg_.focusDimmerEnabled, cfg_.focusDimmerOpacity);
    if (hookChanged && opt_.benchCycles == 0) {
        hook_.stop();
        startTakeover();
    }
    if (searchChanged && opt_.benchCycles == 0) configureSearch();
    if (switcherChanged && opt_.benchCycles == 0) configureSwitcher();
    updateDesktopKeys();
    if (compChanged && state_ == State::Idle) {
        comp_.stop();
        startCompositor();
        updateBackdrops(true);
    }
}

void App::openControlCenter(ui::ControlCenterPage page) {
    ControlCenterHost host;
    host.config = [this] { return cfg_; };
    host.applyConfig = [this](const AnimationConfig& c) { applyConfigChanges(c); };
    host.resetConfig = [this] {
        AnimationConfig def;
        def.edgePocEnabled = cfg_.edgePocEnabled;
        def.edgePocTitle = cfg_.edgePocTitle;
        def.edgePocExtraApps = cfg_.edgePocExtraApps;
        def.edgePocExcludeApps = cfg_.edgePocExcludeApps;
        def.edgePocRegistry = cfg_.edgePocRegistry;
        applyConfigChanges(def);
    };
    host.openOverview = [this] {
        if (state_ == State::Idle || state_ == State::Closing) open();
    };

    host.trafficRunning = [this] { return edgeOverlays_.running(); };
    host.setTrafficRunning = [this](bool on) { setOverlaysRunning(on); };
    host.trafficDetected = [this] { return edgeOverlays_.apps(); };
    host.trafficUser = [this]() -> RegistryData& { return userApps_; };
    host.trafficChanged = [this] {
        saveUserApps();
        edgeOverlays_.applyRules(overlayRules());
    };

    host.effectsConfig = [this] { return effects_.config(); };
    host.applyEffectsConfig = [this](const effects::EffectsConfig& ec) { effects_.applyConfig(ec, true); };
    host.resetEffectsConfig = [this] {
        auto def = effects::defaultEffectsConfig();
        def.masterEnabled = effects_.masterEnabled();
        effects_.applyConfig(def, true);
    };
    host.effectsMetrics = [this] { return effects_.metrics(); };
    host.effectsWeatherSummary = [this] { return effects_.weatherSummary(); };
    host.clearEffectsDeposits = [this] { effects_.clearDeposits(); };
    host.triggerEffectsCelebration = [this] { effects_.triggerCelebration(); };
    host.retryEffectsGpu = [this] { effects_.retryAfterFault(); };
    host.openDecorate = [this](const std::string& themeId) { openDecorate(themeId); };

    host.autostartEnabled = [] { return autostart::state() == autostart::State::On; };
    host.setAutostart = [](bool on) {
        if (autostart::state() == autostart::State::DisabledByUser && on) {
            ShellExecuteW(nullptr, L"open", L"ms-settings:startupapps", nullptr, nullptr, SW_SHOWNORMAL);
            return;
        }
        if (on) autostart::enable();
        else autostart::disable();
    };
    host.openConfigFolder = [] {
        ShellExecuteW(nullptr, L"open", log::directory().c_str(), nullptr, nullptr, SW_SHOWNORMAL);
    };
    host.openGitHub = [] {
        ShellExecuteW(nullptr, L"open", L"https://github.com/sangnpdev/VeloraLumina", nullptr, nullptr, SW_SHOWNORMAL);
    };
    host.openUrl = [](const std::wstring& url) {
        if (!url.empty()) ShellExecuteW(nullptr, L"open", url.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
    };
    host.updateStatus = [this] { return updater_.snapshot(); };
    host.checkUpdates = [this] { updater_.checkAsync(overlay_); };
    host.onClosed = [this] {
        if (state_ == State::Idle) trimWorkingSet();
    };
    controlCenter_.show(GetModuleHandleW(nullptr), std::move(host), page);
}

void App::openDecorate(const std::string& themeId) {
    DecorateHost host;
    host.load = [this] { return effects_.decor(); };
    host.save = [this](const effects::DecorDocument& d) { return effects_.applyDecor(d); };
    host.setEditing = [this](bool on) { effects_.setDecorEditing(on); };
    host.useTheme = [this](const std::string& id) {
        auto ec = effects_.config();
        auto& on = ec.manualThemeIds;
        const bool has = std::find(on.begin(), on.end(), id) != on.end();
        if (has && ec.masterEnabled) return;
        if (!has) {
            if (on.size() >= effects::kMaxManualThemes) on.erase(on.begin());  // the oldest pick makes room
            on.push_back(id);
        }
        ec.masterEnabled = true;
        effects_.applyConfig(ec, true);
        controlCenter_.refresh();
    };
    host.onClosed = [this] {
        if (state_ == State::Idle && !controlCenter_.isOpen()) trimWorkingSet();
    };
    host.vietnamese = cfg_.language == "vi";
    decorate_.show(GetModuleHandleW(nullptr), std::move(host), themeId);
}

void App::loadConfig() {
    const std::wstring path = opt_.configPath.empty() ? log::directory() + L"\\config.json" : opt_.configPath;
    FILE* f = nullptr;
    if (_wfopen_s(&f, path.c_str(), L"rb") || !f) {
        configExisted_ = false;
        log::write("config: %ls not found, using defaults", path.c_str());
        return;
    }
    configExisted_ = true;
    std::string text;
    char buf[4096];
    for (std::size_t n; (n = fread(buf, 1, sizeof buf, f)) > 0;) text.append(buf, n);
    fclose(f);
    const auto errs = loadAnimationConfig(text, cfg_);
    for (auto& e : errs) log::write("config error: %s", e.c_str());
    log::write(errs.empty() ? "config: loaded %ls" : "config: %ls rejected, using defaults", path.c_str());
}

void App::startCompositor() {
    const RECT vs = virtualScreenRect();
    origin_ = {vs.left, vs.top};
    log::write("virtual screen [%ld,%ld %ldx%ld], system dpi %u", vs.left, vs.top, vs.right - vs.left, vs.bottom - vs.top, GetDpiForSystem());
    SetWindowPos(overlay_, HWND_TOPMOST, vs.left, vs.top, vs.right - vs.left, vs.bottom - vs.top, SWP_NOACTIVATE);
    backdropCache_.clear();  // monitor rects are stale
    comp_.recordSamples = opt_.benchCycles > 0;
    comp_.start(overlay_, vs.right - vs.left, vs.bottom - vs.top, cfg_, overlay_);
}

Rect App::toOverlay(Rect r) const {
    r.x -= origin_.x;
    r.y -= origin_.y;
    return r;
}

namespace {
float dpiScaleOf(HMONITOR mon) {
    UINT x = 96, y = 96;
    return SUCCEEDED(GetDpiForMonitor(mon, MDT_EFFECTIVE_DPI, &x, &y)) ? x / 96.0f : 1.0f;
}
}  // namespace

StripContent App::stripContent() {
    StripContent s;
    stripLayout_ = {};
    if (!appFilter_.empty()) return s;  // App Expose: the app's windows only, no desktop strip (macOS)
    if (!desktopState_ || desktopState_->desktops.empty()) return s;
    HMONITOR primary = MonitorFromPoint({0, 0}, MONITOR_DEFAULTTOPRIMARY);
    MONITORINFO mi{sizeof mi};
    if (!GetMonitorInfoW(primary, &mi)) return s;
    const float d = dpiScaleOf(primary);
    StripParams sp;
    sp.minHeight *= d; sp.maxHeight *= d; sp.padding *= d; sp.gap *= d; sp.nameHeight *= d; sp.closeSize = std::round(sp.closeSize * d);
    const Rect work = toOverlay({double(mi.rcWork.left), double(mi.rcWork.top), double(mi.rcWork.right - mi.rcWork.left), double(mi.rcWork.bottom - mi.rcWork.top)});
    const double aspect = double(mi.rcMonitor.right - mi.rcMonitor.left) / std::max(1L, mi.rcMonitor.bottom - mi.rcMonitor.top);
    stripLayout_ = layoutStrip(work, int(desktopState_->desktops.size()), aspect, true, sp);
    s.band = stripLayout_.band;
    s.tiles = stripLayout_.tiles;
    s.plus = stripLayout_.plus;
    s.closes = stripLayout_.closes;
    s.hot = stripHot_ < int(s.closes.size()) ? stripHot_ : -1;
    s.drop = dropTile_;
    s.current = shownDesktop();
    s.dpiScale = d;
    for (int i = 0; i < int(desktopState_->desktops.size()); ++i) s.names.push_back(desktopState_->displayName(i));
    return s;
}

std::vector<BackdropSpec> App::backdrops() const {
    std::vector<BackdropSpec> out;
    ComPtr<IDesktopWallpaper> dw;
    if (!log::check(CoCreateInstance(CLSID_DesktopWallpaper, nullptr, CLSCTX_ALL, IID_PPV_ARGS(&dw)), "CoCreateInstance(DesktopWallpaper)")) {
        // Fallback: one solid backdrop per monitor.
        EnumDisplayMonitors(nullptr, nullptr, [](HMONITOR, HDC, LPRECT r, LPARAM lp) -> BOOL {
            auto& v = *reinterpret_cast<std::vector<BackdropSpec>*>(lp);
            v.push_back({{double(r->left), double(r->top), double(r->right - r->left), double(r->bottom - r->top)}, L"", GetSysColor(COLOR_DESKTOP)});
            return TRUE;
        }, reinterpret_cast<LPARAM>(&out));
        for (auto& b : out) b.monitor = toOverlay(b.monitor);
        return out;
    }
    COLORREF bg = 0;
    dw->GetBackgroundColor(&bg);
    UINT count = 0;
    dw->GetMonitorDevicePathCount(&count);
    for (UINT i = 0; i < count; ++i) {
        LPWSTR id = nullptr, path = nullptr;
        RECT r{};
        if (FAILED(dw->GetMonitorDevicePathAt(i, &id))) continue;
        if (SUCCEEDED(dw->GetMonitorRECT(id, &r))) {  // fails for monitors that are not attached
            BackdropSpec b;
            b.monitor = toOverlay({double(r.left), double(r.top), double(r.right - r.left), double(r.bottom - r.top)});
            if (SUCCEEDED(dw->GetWallpaper(id, &path)) && path) b.wallpaper = path;
            b.color = bg;
            out.push_back(std::move(b));
        }
        CoTaskMemFree(path);
        CoTaskMemFree(id);
    }
    return out;
}

std::vector<Rect> App::workAreas() const {
    std::vector<Rect> out;
    EnumDisplayMonitors(nullptr, nullptr, [](HMONITOR m, HDC, LPRECT, LPARAM lp) -> BOOL {
        MONITORINFO mi{sizeof mi};
        if (GetMonitorInfoW(m, &mi))
            reinterpret_cast<std::vector<Rect>*>(lp)->push_back({double(mi.rcWork.left), double(mi.rcWork.top), double(mi.rcWork.right - mi.rcWork.left), double(mi.rcWork.bottom - mi.rcWork.top)});
        return TRUE;
    }, reinterpret_cast<LPARAM>(&out));
    for (auto& r : out) r = toOverlay(r);
    return out;
}

LayoutParams App::layoutFor(const WindowInfo& w, Rect& area) const {
    LayoutParams lp = layout_;
    lp.spacing *= w.dpiScale;
    lp.padding *= w.dpiScale;
    lp.labelHeight = std::round(30.f * w.dpiScale);
    area = w.workArea;
    if (w.monitor == MonitorFromPoint({0, 0}, MONITOR_DEFAULTTOPRIMARY) && !stripLayout_.band.empty()) {  // leave room for the strip
        area.y += stripLayout_.band.h;
        area.h -= stripLayout_.band.h;
    }
    return lp;
}

void App::useRealSlots() {
    slots_.clear();
    for (const auto& w : windows_) slots_.push_back(toOverlay(w.bounds));
}

std::vector<CardTarget> App::cards() const {
    std::vector<CardTarget> out;
    for (std::size_t i = 0; i < windows_.size(); ++i) {
        const WindowInfo& w = windows_[i];
        out.push_back({w.hwnd, w.sourceInWindow, toOverlay(w.bounds), slots_[i], toOverlay(w.workArea), w.minimized, w.title, w.icon,
                       w.dpiScale, std::round(30.f * w.dpiScale)});
    }
    return out;
}

std::vector<CardTarget> App::plan() {
    // Layout each monitor's windows inside its work area.
    std::map<HMONITOR, std::vector<std::size_t>> byMonitor;
    for (std::size_t i = 0; i < windows_.size(); ++i) byMonitor[windows_[i].monitor].push_back(i);
    slots_.assign(windows_.size(), {});
    for (auto& [mon, idx] : byMonitor) {
        Rect area;
        LayoutParams lp = layoutFor(windows_[idx.front()], area);
        std::vector<Rect> rects;
        std::vector<Rect> prev;
        std::vector<int> groups;                // windows of one app stay together (ADR-015)
        std::map<std::wstring, int> groupOf;
        for (auto i : idx) {
            rects.push_back(windows_[i].bounds);
            const std::wstring exe = exePathOfWindow(windows_[i].hwnd);
            // Unknown app, or a suspended UWP app (only its frame is there): on its own.
            groups.push_back(exe.empty() || exe.ends_with(L"\\applicationframehost.exe") ? -1 - int(i) : groupOf.try_emplace(exe, int(groupOf.size())).first->second);
            Rect before;
            const auto user = userSlots_.find(windows_[i].hwnd);
            if (user != userSlots_.end() && appFilter_.empty()) { before = user->second; lp.arranged = true; }
            if (const auto it = lastSlots_.find(windows_[i].hwnd); it != lastSlots_.end()) before = it->second;
            prev.push_back(before);
        }
        const auto out = layoutOverview(area, rects, lp, prev, groups);
        for (std::size_t k = 0; k < idx.size(); ++k) slots_[idx[k]] = out[k];
    }
    lastSlots_.clear();
    for (std::size_t i = 0; i < windows_.size(); ++i) {
        lastSlots_[windows_[i].hwnd] = slots_[i];
        slots_[i] = toOverlay(slots_[i]);
    }
    return cards();
}

void App::setFocus(HWND hwnd) {
    if (hwnd == focus_) return;
    focus_ = hwnd;
    comp_.focus(hwnd);
}

bool App::desktopDropAvailable() const {
    return cfg_.moveBetweenDesktops && !moveBroken_ && !moving_ && windowMoveSupported() && desktopState_ && desktopState_->current >= 0 &&
           (stripLayout_.tiles.size() >= 2 || (!stripLayout_.tiles.empty() && !stripLayout_.plus.empty()));
}

void App::beginRearrange() {
    arrange_ = {};
    const auto it = std::find_if(windows_.begin(), windows_.end(), [&](const WindowInfo& w) { return w.hwnd == drag_; });
    if (it == windows_.end()) return;
    Rect area;
    arrange_.params = layoutFor(*it, area);
    for (std::size_t i = 0; i < windows_.size(); ++i) {
        if (windows_[i].monitor != it->monitor) continue;
        if (windows_[i].hwnd == drag_) arrange_.from = arrange_.members.size();
        arrange_.members.push_back(i);
        arrange_.slots.push_back(slots_[i]);
    }
    arrange_.places = slotPlaces(toOverlay(area), arrange_.slots, arrange_.params);
}

void App::applyPlace(int place) {
    KillTimer(overlay_, kTimerPlace);
    if (place == int(arrange_.from)) place = -1;
    if (arrange_.members.empty() || place == arrange_.applied || (state_ != State::Open && state_ != State::Opening)) return;
    arrange_.applied = place;
    std::vector<Rect> bounds;
    for (auto i : arrange_.members) bounds.push_back(windows_[i].bounds);
    const auto out = moveCard(arrange_.slots, arrange_.places, bounds, arrange_.params, arrange_.from, place < 0 ? arrange_.from : std::size_t(place));
    for (std::size_t k = 0; k < out.size(); ++k) {
        const HWND h = windows_[arrange_.members[k]].hwnd;
        slots_[arrange_.members[k]] = out[k];
        lastSlots_[h] = {out[k].x + origin_.x, out[k].y + origin_.y, out[k].w, out[k].h};
    }
    comp_.relayout(cards(), 0, true);
}

void App::sendDrag(double x, double y) {
    if (arrange_.members.empty()) return;
    const Rect &was = arrange_.slots[arrange_.from], &slot = slots_[arrange_.members[arrange_.from]];  // the size comes from the new place
    const Rect tile = stripLayout_.tiles.empty() ? slot : stripLayout_.tiles.front();
    const Rect band = desktopDropAvailable() ? stripLayout_.band : Rect{};
    comp_.drag(drag_, dragRect(slot, std::clamp((pressAt_.x - was.x) / was.w, 0.0, 1.0), std::clamp((pressAt_.y - was.y) / was.h, 0.0, 1.0), x, y, band, tile),
               x, y);
}

void App::dragTo(double x, double y) {
    if (!drag_) {
        drag_ = pressed_;
        log::write("drag: start %p", static_cast<void*>(drag_));
        setFocus(nullptr);
        setTrafficHot(-1);
        updateCardClose(-1, -1);
        beginRearrange();
    }
    int tile = -1;
    if (desktopDropAvailable()) {
        tile = stripTileAt(x, y);
        if (desktopState_ && tile == desktopState_->current) tile = -1;  // already there
        if (stripLayout_.plus.contains(x, y)) tile = int(stripLayout_.tiles.size());
    }
    if (tile != dropTile_ || stripHot_ != -1) {
        dropTile_ = tile;
        stripHot_ = -1;
        comp_.setStrip(stripContent());
    }
    // The places are those from before the drag, so cards that make room do not change what is under the mouse. Between two
    // places the last one counts. The short delay keeps cards still that the mouse only passes over.
    int place = stripLayout_.band.contains(x, y) ? int(arrange_.from) : arrange_.wanted;
    for (std::size_t k = 0; k < arrange_.places.size(); ++k)
        if (arrange_.places[k].contains(x, y)) place = int(k);
    if (place != arrange_.wanted) {
        arrange_.wanted = place;
        SetTimer(overlay_, kTimerPlace, kPlaceDelayMs, nullptr);
    }
    sendDrag(x, y);
}

void App::endDrag(bool drop) {
    const HWND card = std::exchange(drag_, nullptr);
    pressed_ = nullptr;
    const int tile = std::exchange(dropTile_, -1);
    if (GetCapture() == overlay_) ReleaseCapture();
    if (!card) return;
    applyPlace(drop && tile < 0 ? arrange_.wanted : -1);
    if (arrange_.applied >= 0) {
        std::erase_if(userSlots_, [](const auto& e) { return !IsWindow(e.first); });
        for (const auto& [h, r] : lastSlots_) userSlots_[h] = r;
        log::write("drag: %p rearranged to place %d", static_cast<void*>(card), arrange_.applied);
    }
    if (state_ == State::Open || state_ == State::Opening) comp_.setStrip(stripContent());
    const auto state = drop && tile >= 0 ? desktops_.read() : std::nullopt;
    const bool plus = tile == int(stripLayout_.tiles.size());
    if (!state || state->current < 0 || (!plus && tile >= int(state->desktops.size()))) {
        comp_.drag(nullptr, {});  // springs back to its slot
        return;
    }
    log::write("drag: drop %p on %s %d", static_cast<void*>(card), plus ? "a new desktop," : "desktop", tile);
    moving_ = card;  // the card stays where it was dropped until the answer comes
    if (!plus) {
        startMove(card, state->desktops[state->current].id, state->desktops[tile].id, *state);
        return;
    }
    newDesktop_ = NewDesktop::Creating;
    beforeNew_ = *state;
    newHome_ = state->desktops[state->current].id;
    SetTimer(overlay_, kTimerMove, kNewDesktopTimeoutMs, nullptr);
    if (!desktops_.create()) finishNewDesktop();
}

void App::startMove(HWND card, const DesktopId& from, const DesktopId& target, const DesktopState& state) {
    SetTimer(overlay_, kTimerMove, kMoveTimeoutMs, nullptr);
    // Detached on purpose: if Explorer hangs, the call cannot be cancelled and the overlay must not wait for it.
    // It holds copies only, never `this`.
    std::thread([overlay = overlay_, token = ++moveToken_, card, from, target, state] {
        const HRESULT co = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        const MoveResult r = SUCCEEDED(co) ? moveWindowToDesktop(card, from, target, state) : MoveResult::Refused;
        if (SUCCEEDED(co)) CoUninitialize();
        PostMessageW(overlay, kMsgMoveDone, WPARAM(r), token);
    }).detach();
}

void App::moveDone(MoveResult r) {
    KillTimer(overlay_, kTimerMove);
    ++moveToken_;
    if (r == MoveResult::Broken) {
        moveBroken_ = true;
        log::write("drag: moving windows between desktops is off until the app restarts");
    }
    // Activating the moved window on exit would switch desktops.
    if (r == MoveResult::Moved && previous_ == moving_) previous_ = topWindow(moving_);
    if (newDesktop_ == NewDesktop::Moving) {
        newDesktop_ = NewDesktop::Returning;
        SetTimer(overlay_, kTimerMove, kNewDesktopTimeoutMs, nullptr);
        const int home = desktopState_->indexOf(newHome_);
        const DesktopId created = desktopState_->current >= 0 ? desktopState_->desktops[desktopState_->current].id : DesktopId{};
        // Refused: nothing moved, so the desktop we just made is empty. Remove it, but only while it is the current one.
        if (r == MoveResult::Refused && !created.isNull() && !(created == newHome_) && beforeNew_.indexOf(created) < 0 && desktops_.removeCurrent()) {
            removeId_ = created;
            returnId_ = newHome_;
        } else {
            requestDesktop(home);
        }
        return;
    }
    moving_ = nullptr;
    if (r == MoveResult::Moved) refreshWindows();  // it is on another desktop now: its card goes
    // Not moved, or moved and still listed: back to its slot. No card left: this does nothing visible.
    if (state_ == State::Open || state_ == State::Opening) comp_.drag(nullptr, {});
}

void App::finishNewDesktop() {
    KillTimer(overlay_, kTimerMove);
    newDesktop_ = NewDesktop::None;
    moving_ = nullptr;
    if (state_ != State::Open && state_ != State::Opening) return;
    comp_.setStrip(stripContent());  // first: plan() uses its layout
    refreshWindows();
    comp_.drag(nullptr, {});  // not moved: back to its slot
}

void App::quickLook(HWND hwnd) {
    if (!hwnd && !quickLook_) return;
    quickLook_ = nullptr;
    for (std::size_t i = 0; hwnd && i < windows_.size(); ++i) {
        const WindowInfo& w = windows_[i];
        if (w.hwnd != hwnd) continue;
        Rect area = toOverlay(w.workArea);
        if (!stripLayout_.band.empty() && area.contains(stripLayout_.band.cx(), stripLayout_.band.cy())) {
            area.y += stripLayout_.band.h;
            area.h -= stripLayout_.band.h;
        }
        quickLook_ = hwnd;
        quickLookRect_ = quickLookRect(area, w.bounds, layout_.padding * w.dpiScale, std::round(30.f * w.dpiScale));
    }
    setTrafficHot(-1);
    cardClose_ = {};
    cardCloseOver_ = false;
    comp_.cardClose({}, 1.f, false);
    comp_.quickLook(quickLook_, quickLookRect_);
}

int App::focusIndex() const {
    for (std::size_t i = 0; i < windows_.size(); ++i)
        if (focus_ && windows_[i].hwnd == focus_) return int(i);
    return -1;
}

TrafficLights App::trafficFor(std::size_t i) const {
    if (!cfg_.trafficLights || i >= windows_.size() || i >= slots_.size()) return {};
    const float d = windows_[i].dpiScale, gap = std::round(6.f * d), label = std::round(30.f * d);  // as plan() / the compositor
    return layoutTrafficLights(slots_[i], gap, label - gap, d, {cfg_.trafficDiameter, cfg_.trafficSpacing});
}

void App::setTrafficHot(int button) {
    if (button == trafficHot_) return;
    trafficHot_ = button;
    comp_.trafficHot(button);
}

// Acts on the exact window of the card. Close and minimize keep the overview open, like macOS.
void App::trafficAction(std::size_t i, int button) {
    const HWND h = windows_[i].hwnd;
    if (!IsWindow(h)) return;
    log::write("traffic light %d on %p", button, static_cast<void*>(h));
    switch (static_cast<TrafficButton>(button)) {
    case TrafficButton::Close:
        closing_.insert(h);
        closeQueue_.push_back(h);
        removeCard(i);
        SetTimer(overlay_, kTimerClose, kCloseDelayMs, nullptr);
        break;
    case TrafficButton::Minimize:
        stayOnTopUntil_ = GetTickCount64() + kStayOnTopMs;
        PostMessageW(h, WM_SYSCOMMAND, SC_MINIMIZE, 0);
        dismissed_.insert(h);
        removeCard(i);
        break;
    case TrafficButton::Zoom:
        PostMessageW(h, WM_SYSCOMMAND, IsZoomed(h) ? SC_RESTORE : SC_MAXIMIZE, 0);
        close(h, "zoom");
        break;
    }
}

void App::removeCard(std::size_t i) {
    const HWND h = windows_[i].hwnd;
    windows_.erase(windows_.begin() + i);
    if (previous_ == h) previous_ = topWindow();
    focus_ = nullptr;
    setTrafficHot(-1);
    updateCardClose(-1, -1);
    comp_.relayout(plan(), 0, true, h);
}

void App::sendCloses() {
    KillTimer(overlay_, kTimerClose);
    if (closeQueue_.empty()) return;
    stayOnTopUntil_ = GetTickCount64() + kStayOnTopMs;
    for (HWND h : std::exchange(closeQueue_, {}))
        if (IsWindow(h)) {
            setWindowTransitions(h, false);
            if (!PostMessageW(h, WM_CLOSE, 0, 0)) log::lastError("PostMessage(WM_CLOSE)");
        }
    SetTimer(overlay_, kTimerCloseCheck, kCloseCheckMs, nullptr);
}

HWND App::topWindow(HWND except) const {
    for (const auto& w : windows_)
        if (!w.minimized && w.hwnd != except) return w.hwnd;
    return nullptr;
}

int App::cardAt(double x, double y) const {
    // The hovered card is drawn enlarged (and on top): its whole picture counts, so the mouse can reach its close button.
    if (const int fi = focusIndex(); fi >= 0 && fi < int(slots_.size()) && scaled(slots_[fi], cfg_.hoverScale).contains(x, y)) return fi;
    for (std::size_t i = 0; i < slots_.size(); ++i)
        if (slots_[i].contains(x, y)) return int(i);
    return -1;
}

void App::updateBackdrops(bool force) {
    auto now = backdrops();
    if (!force && now == backdropCache_) return;
    backdropCache_ = std::move(now);
    comp_.prepare(backdropCache_, stripContent());
    if (state_ != State::Idle) comp_.setStrip(stripContent());  // a frame, so that the new backdrop gets its opacity
}

// The first open made every preview and label (measured with --bench-delay, 20 windows: ~12 ms, and DWM took ~10 ms
// longer to take them in). Made once here instead, invisible: the first open got ~9 ms faster. Showing the overlay for the
// first time also costs ~17 ms; showing it cloaked or off screen beforehand did not take that away (measured).
void App::warmUp() {
    if (state_ != State::Idle || !overlay_) return;
    auto saved = std::move(lastSlots_);  // plan() records slots for a reopen; this is not an open
    windows_ = wm_.enumerate(rules_);
    stripContent();  // plan() leaves room for the strip
    comp_.warm(plan());
    lastSlots_ = std::move(saved);
    windows_.clear();
    slots_.clear();
}

void App::open(bool keepSlots, bool still) {
    if (state_ == State::Open || state_ == State::Opening) return;
    searchDue_ = false;
    const auto t0 = std::chrono::steady_clock::now();
    if (state_ == State::Idle) previous_ = GetForegroundWindow();
    windows_ = desktopWindows();
    applyAppFilter(windows_);
    if (still) std::erase_if(windows_, [](const WindowInfo& w) { return w.minimized; });
    log::write("open: %zu windows%s", windows_.size(), still ? ", for a desktop slide" : "");
    for (auto& w : windows_) {
        char title[256 * 3];
        title[WideCharToMultiByte(CP_UTF8, 0, w.title.c_str(), int(w.title.size()), title, sizeof title - 1, nullptr, nullptr)] = 0;
        log::write("  %p min=%d [%.0f,%.0f %.0fx%.0f] %s", static_cast<void*>(w.hwnd), int(w.minimized), w.bounds.x, w.bounds.y, w.bounds.w, w.bounds.h, title);
    }
    dismissed_.clear();
    settleCloses(true);
    trafficHot_ = -1;
    cardClose_ = {};
    cardCloseOver_ = false;
    if (!keepSlots) lastSlots_.clear();  // a fresh open lays out from scratch
    stripHot_ = -1;
    const auto tEnum = std::chrono::steady_clock::now();
    auto strip = stripContent();  // first: plan() leaves room for the strip
    const auto tStrip = std::chrono::steady_clock::now();
    if (still) useRealSlots();
    auto cards = still ? this->cards() : plan();
    if (still)
        for (auto& c : cards) c.labelHeight = 0;  // no titles in a slide
    const auto tPlan = std::chrono::steady_clock::now();
    focus_ = quickLook_ = nullptr;
    exitAfterSwitch_ = false;
    pressed_ = drag_ = nullptr;
    scrubbing_ = false;

    // Focus Dimmer: when the overview can dim its own cards (bare areas, thumbnail visuals), its first frame is as dark as
    // the dimmer and the darkness goes with the backdrop's arrival, in one animation. The dimmer stays up under the overlay
    // until the entrance is done. Otherwise the dimmer fades out over the overview's dim-in.
    const bool reduced = !systemAnimationsOn();
    auto bare = appFilter_.empty() ? workAreas() : std::vector<Rect>{};  // App Expose: the windows of other apps have no card, they fade
    veilable_ = !reduced && !bare.empty() && cfg_.compositionThumbnails && thumbnailVisualsSupported();
    HWND veilBelow = previous_;
    double veil = focusDimmer_.shownAlpha();
    if (state_ == State::Closing && exitVeil_) {  // back in mid-exit: the veil is up, the dimmer hidden
        veilBelow = exitVeil_;
        veil = focusDimmer_.opacity();
    }
    exitVeil_ = nullptr;
    if (!veilable_) veil = 0;
    windowPin_.setSuppressed(true);
    if (veil <= 0) focusDimmer_.setSuppressed(true, std::max(0.18, cfg_.dimInDuration));
    effects_.setOverviewSuppressed(true, ++overviewGen_);
    const auto tSuppress = std::chrono::steady_clock::now();
    SetWindowPos(overlay_, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_SHOWWINDOW);
    if (!SetForegroundWindow(overlay_)) log::write("open: overlay could not take foreground (keyboard input unavailable)");
    const auto tShow = std::chrono::steady_clock::now();
    if (backdropCache_.empty()) backdropCache_ = backdrops();
    comp_.enter(std::move(cards), backdropCache_, std::move(strip), reduced, std::move(bare), veilBelow, veil, still);
    const auto tEnter = std::chrono::steady_clock::now();
    state_ = State::Opening;
    hookWindowEvents();
    updateDesktopKeys();
    using ms = std::chrono::duration<double, std::milli>;
    log::write("open: UI thread %.1f ms (windows %.1f, strip %.1f, layout %.1f, others %.1f, show %.1f, send %.1f, hooks %.1f)",
               ms(std::chrono::steady_clock::now() - t0).count(), ms(tEnum - t0).count(), ms(tStrip - tEnum).count(), ms(tPlan - tStrip).count(),
               ms(tSuppress - tPlan).count(), ms(tShow - tSuppress).count(), ms(tEnter - tShow).count(), ms(std::chrono::steady_clock::now() - tEnter).count());
}

void App::close(HWND selected, const char* reason, bool fromGesture) {
    if (state_ == State::Idle || state_ == State::Closing) return;
    log::write("close: %s, selected %p", reason, static_cast<void*>(selected));
    state_ = State::Closing;
    slideTo_ = -1;
    closedByScroll_ = fromGesture;
    sendCloses();
    endDrag(false);
    if (newDesktop_ != NewDesktop::None) {  // closed half way: activating a window of the home desktop goes back there
        ++moveToken_;
        finishNewDesktop();
    }
    quickLook_ = nullptr;
    // While the shell is still switching desktops, the overview ends as always but keeps covering that until it is done.
    const ULONGLONG tick = GetTickCount64();
    const bool landing = veilable_ && newDesktop_ == NewDesktop::None && (pendingDesktop_ >= 0 || tick < shellSlideUntil_);
    exitAfterSwitch_ = landing;
    landing_ = landing ? selected : nullptr;
    if (!landing) KillTimer(overlay_, kTimerExitSwitch);
    else if (pendingDesktop_ < 0) SetTimer(overlay_, kTimerExitSwitch, UINT(shellSlideUntil_ - tick), nullptr);
    cardClose_ = {};
    cardCloseOver_ = false;
    comp_.cardClose({}, 1.f, false);
    if (!landing) pendingDesktop_ = -1;
    removeId_ = returnId_ = {};
    scrubbing_ = false;
    KillTimer(overlay_, kTimerScrubEnd);
    unhookWindowEvents();
    updateDesktopKeys();
    // Activate now so the real window is already on top (under the overlay) when the animation lands.
    // Minimized windows are restored at the end instead, to avoid the system restore animation mid-flight.
    if (!landing && selected && !IsIconic(selected)) WindowManager::activate(selected);
    double veil = 0;
    if (veilable_ && focusDimmer_.wouldDim(selected)) {
        // The overview darkens toward the dimmer's opacity as its backdrop goes; the dimmer, hidden till then (the
        // overview covers it), comes back under the overlay just before it is hidden.
        veil = focusDimmer_.opacity();
        exitVeil_ = selected;
        focusDimmer_.setSuppressed(true, 0.0);
    } else if (selected && !IsIconic(selected)) {
        // Cross-fade Focus Dimmer in behind the activated window while the overview backdrop fades out.
        focusDimmer_.fadeInBehind(selected, std::max(0.20, cfg_.dimOutDuration));
    }
    exitId_ = comp_.exit(selected, fromGesture, veil, landing);
}

// Vertical scroll (two-finger touchpad swipe or wheel) scrubs the exit: progress follows the
// fingers directly; when the input stops, the tracker's velocity decides close vs. stay.
void App::onScroll(int delta) {
    if (state_ == State::Idle || drag_ || moving_ || fingersDown_) return;
    // Opening and closing too, but only against the direction the cards are going: they get there anyway, and the rest of a
    // scroll in another app must not hold them up.
    if (!scrubbing_) {
        if ((state_ == State::Opening && delta < 0) || (state_ == State::Closing && delta > 0)) return;
        // After a click or Esc the next scroll is meant for the window underneath.
        if (state_ == State::Closing && !closedByScroll_) return;
        scrubHeading_ = state_ == State::Closing ? 1.0 : 0.0;
        if (state_ == State::Closing) {
            log::write("reopen: gesture");
            open(true);
        }
    }
    const bool grab = !scrubbing_;
    if (grab) {
        beginScrub(comp_.exitProgress());  // where the cards are now
        scrubAccum_ = scrubFrom_ * kScrubTravel;
    }
    scrubAccum_ += delta;
    scrubTo(scrubAccum_ / kScrubTravel, grab);
    SetTimer(overlay_, kTimerScrubEnd, 140, nullptr);  // no input for 140 ms = fingers lifted
}

void App::beginScrub(double from) {
    scrubbing_ = true;
    quickLook(nullptr);
    scrubFrom_ = from < 0.01 ? 0.0 : from;
    tracker_ = anim::GestureTracker(cfg_.gestureRubberBand);
    tracker_.begin(steadySeconds(), scrubFrom_);
    setFocus(nullptr);
}

void App::scrubTo(double raw, bool grab) {
    tracker_.update(steadySeconds(), raw);
    comp_.scrub(tracker_.progress(), tracker_.velocity(), grab ? std::optional(scrubFrom_) : std::nullopt);
}

void App::endScroll() {
    KillTimer(overlay_, kTimerScrubEnd);
    if (!scrubbing_) return;
    scrubbing_ = false;
    const auto r = tracker_.release(cfg_.gestureProjection, scrubHeading_);
    log::write("gesture release: progress %.2f velocity %.2f -> %s", r.from, r.velocity, r.target >= 1 ? "close" : "stay");
    if (r.target >= 1) close(previous_, "gesture", true);
    else comp_.cancelScrub();
}

void App::configureTouchpad() {
    const bool on = cfg_.touchpadGestures && hook_.active();
    if (on == touchpad_.active()) return;
    if (on) touchpad_.start(overlay_);
    else touchpad_.stop();
    fingersDown_ = swipeOpens_ = false;
}

void App::onTouchpad(const TouchEvent& e) {
    using Kind = TouchEvent::Kind;
    const auto follow = [&](double from, double heading) {
        beginScrub(from);
        scrubHeading_ = heading;
        swipeFrom_ = swipeDy_;
        scrubTo(scrubFrom_, true);
    };
    swipeDy_ = e.dy;
    switch (e.kind) {
    case Kind::Tap:
        if (searchKey_ && search_.ready()) KeyboardHook::sendBridge(KeyboardHook::kSearchKey);
        break;
    case Kind::FourLeft:  // the desktops go with the fingers, as in Windows: the next one comes in from the right
    case Kind::FourRight:
        if (desktopKeys_) KeyboardHook::sendBridge(e.kind == Kind::FourLeft ? KeyboardHook::kDesktopNextKey : KeyboardHook::kDesktopPrevKey);
        break;
    case Kind::SwipeBegin:
        if (drag_ || moving_ || scrubbing_) break;
        fingersDown_ = true;
        if (e.dy < 0 && state_ == State::Idle) {
            swipeOpens_ = true;
            KeyboardHook::sendBridge(KeyboardHook::kBridgeKey);
        } else if (e.dy < 0 && state_ == State::Closing) {
            log::write("reopen: three fingers");
            open(true);
            follow(comp_.exitProgress(), 1.0);
        } else if (e.dy > 0 && (state_ == State::Open || state_ == State::Opening)) {
            follow(comp_.exitProgress(), 0.0);
        }
        break;
    case Kind::SwipeMove:
        if (!fingersDown_ || !scrubbing_) break;
        scrubTo(scrubFrom_ + (e.dy - swipeFrom_) / kSwipeTravelMm, false);
        SetTimer(overlay_, kTimerScrubEnd, 1000, nullptr);  // a pad reports resting fingers too: silence = it is gone
        break;
    case Kind::SwipeEnd:
        fingersDown_ = false;
        if (scrubbing_) endScroll();
        break;
    case Kind::None:
        break;
    }
}

void App::openPrevious() {
    if (session::Restorer::running()) {
        log::write("session: stopped");
        restorer_.cancel();
        return;
    }
    if (auto s = session::load()) restorer_.start(std::move(*s), desktopState_);
}

void App::saveSession() {
    if (std::exchange(sessionSaved_, true) || !cfg_.search || opt_.benchCycles > 0) return;
    if (session::Restorer::running()) return;  // half of it is open: the file still says all
    session::save(session::capture(desktopState_));
}

// Horizontal scroll switches desktops: one step per swipe, then a short lockout.
void App::onHScroll(int delta) {
    if ((state_ != State::Open && state_ != State::Opening) || !desktopState_ || drag_ || moving_) return;
    SetTimer(overlay_, kTimerSwipeLock, 300, nullptr);  // gesture ends after 300 ms without input
    if (swipeLocked_) return;
    hAccum_ += delta;
    if (std::abs(hAccum_) >= kSwipeThreshold) {
        requestDesktop(shownDesktop() + (hAccum_ > 0 ? 1 : -1));
        swipeLocked_ = true;
        hAccum_ = 0;
    }
}

void CALLBACK App::winEventProc(HWINEVENTHOOK, DWORD event, HWND hwnd, LONG idObject, LONG idChild, DWORD, DWORD) {
    if (!g_app || !hwnd || idObject != OBJID_WINDOW || idChild != CHILDID_SELF) return;
    // Top-level windows only (a destroyed window has no ancestor any more, so let it through).
    if (event != EVENT_OBJECT_DESTROY && GetAncestor(hwnd, GA_ROOT) != hwnd) return;
    // Dock programs (seen with MyDockFinder) play their own closing effect in a topmost window, over our cards.
    if (event == EVENT_OBJECT_SHOW && GetTickCount64() < g_app->stayOnTopUntil_ && (GetWindowLongPtrW(hwnd, GWL_EXSTYLE) & WS_EX_TOPMOST))
        SetWindowPos(g_app->overlay_, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    // Trailing debounce: a desktop switch cloaks every window a few ms *before* the registry says which
    // desktop is current, and a new window flaps cloaked/uncloaked while the shell adopts it. Waiting
    // for 100 ms of quiet lets onDesktopChanged() set the slide direction first and hides the flapping.
    SetTimer(g_app->overlay_, kTimerRefresh, 100, nullptr);
}

LRESULT CALLBACK App::wndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_NCCREATE) SetWindowLongPtrW(hwnd, GWLP_USERDATA, LONG_PTR(reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams));
    auto* self = reinterpret_cast<App*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (self && self->overlay_ == hwnd) return self->onMessage(msg, wp, lp);
    return DefWindowProcW(hwnd, msg, wp, lp);
}

void App::showTrayMenu(int x, int y) {
    TrayFlyoutHost host;
    host.vietnamese = (cfg_.language == "vi");
    host.trafficOn = [this] { return edgeOverlays_.running(); };
    host.setTraffic = [this](bool on) { setOverlaysRunning(on); };
    host.effectsOn = [this] { return effects_.masterEnabled(); };
    host.setEffects = [this](bool on) { effects_.setMasterEnabled(on); };
    host.dimmerOn = [this] { return cfg_.focusDimmerEnabled; };
    host.setDimmer = [this](bool on) {
        AnimationConfig next = cfg_;
        next.focusDimmerEnabled = on;
        applyConfigChanges(next);
    };
    host.openOverview = [this] {
        if (state_ == State::Idle || state_ == State::Closing) open();
    };
    host.openControlCenter = [this] { openControlCenter(ui::ControlCenterPage::Home); };
    host.celebrate = [this] {
        if (!effects_.masterEnabled()) effects_.setMasterEnabled(true);
        effects_.triggerCelebration();
    };
    host.quitApp = [this] { DestroyWindow(overlay_); };
    host.onClosed = [this] {
        if (state_ == State::Idle && !controlCenter_.isOpen()) trimWorkingSet();
    };
    trayFlyout_.showAt(GetModuleHandleW(nullptr), x, y, std::move(host));
}

LRESULT App::onMessage(UINT msg, WPARAM wp, LPARAM lp) {
    if (tray_.isTaskbarCreated(msg)) { tray_.readd(); return 0; }  // Explorer restarted
    switch (msg) {
    case Tray::kMsg:
        switch (LOWORD(lp)) {
        case NIN_SELECT:
        case NIN_KEYSELECT:
            (state_ == State::Open || state_ == State::Opening) ? close(previous_, "tray") : open();
            break;
        case WM_CONTEXTMENU:
            showTrayMenu(GET_X_LPARAM(wp), GET_Y_LPARAM(wp));
            break;
        }
        return 0;
    case WM_INPUT:
        onTouchpad(touchpad_.onInput(reinterpret_cast<HRAWINPUT>(lp)));
        break;  // DefWindowProc frees it
    case WM_QUERYENDSESSION:
        saveSession();  // we are asked first (SetProcessShutdownParameters): every other app is still open
        return TRUE;
    case WM_ENDSESSION:
        if (wp) saveSession();  // a forced shutdown does not ask
        else sessionSaved_ = false;
        return 0;
    case KeyboardHook::kMsgSwitch:
        switcher_.key(WinTabDetector::Action(wp));
        return 0;
    case WM_HOTKEY:
        { const KeyboardHook::Quiet wait; }  // until the key-ups of our chord are through
        if (wp == kHotkeySwitch || wp == kHotkeySwitchShift) { switcher_.commit(); return 0; }
        if (wp == kHotkeyFocus || wp == kHotkeyFocusShift) { switcher_.takeFocus(); return 0; }
        if (std::exchange(swipeOpens_, false) && (wp == kHotkeyBridge || wp == kHotkeyBridgeWin) && state_ == State::Idle) {
            log::write("open: three fingers");
            appFilter_.clear();
            open();
            if (fingersDown_ && state_ == State::Opening) {  // else they are up already: a flick opens it as a key does
                beginScrub(1.0);
                scrubHeading_ = 1.0;
                swipeFrom_ = swipeDy_;
                scrubTo(1.0, true);
            }
            return 0;
        }
        if (wp == kHotkeyId || wp == kHotkeyBridge || wp == kHotkeyBridgeWin) {
            const char* why = wp == kHotkeyId ? "hotkey" : "win+tab";
            if (state_ == State::Open || state_ == State::Opening) close(previous_, why);
            else { log::write("open: %s", why); appFilter_.clear(); open(); }
        } else if (wp == kHotkeyDesktopPrevWin || wp == kHotkeyDesktopPrev) {
            slideDesktop(-1);
        } else if (wp == kHotkeyDesktopNextWin || wp == kHotkeyDesktopNext) {
            slideDesktop(1);
        } else if (wp == kHotkeySearchWin || wp == kHotkeySearch) {
            toggleSearch();
        } else if (wp == kHotkeyAppExpose) {
            if (state_ == State::Open || state_ == State::Opening) close(previous_, "app expose");
            else openAppExpose();
        } else if (wp == kHotkeyTilePin) {
            if (state_ == State::Idle) {
                HWND fg = GetForegroundWindow();
                if (fg && fg != overlay_) windowPin_.toggle(GetModuleHandleW(nullptr), fg);
            }
        } else if (wp == kHotkeyTileNextMon) {
            if (state_ == State::Idle) {
                HWND fg = GetForegroundWindow();
                if (fg && fg != overlay_ && kbTiler_.moveToNextMonitor(fg))
                    SetTimer(overlay_, kTimerTileVerify, 150, nullptr);
            }
        } else if (wp == kHotkeySameAppNext || wp == kHotkeySameAppPrev) {
            cycleSameAppWindow(wp == kHotkeySameAppPrev);
        } else if (wp == kHotkeyTileLeft || wp == kHotkeyTileRight || wp == kHotkeyTileUp || wp == kHotkeyTileDown || wp == kHotkeyTileCenter) {
            if (state_ == State::Idle) {
                HWND fg = GetForegroundWindow();
                const ULONGLONG now = GetTickCount64();
                const bool sameCycle = (fg == lastTileHwnd_ && int(wp) == lastTileDir_ && now - lastTileTick_ < 1800);
                lastTileStep_ = sameCycle ? (lastTileStep_ + 1) % 3 : 0;
                lastTileHwnd_ = fg;
                lastTileDir_ = int(wp);
                lastTileTick_ = now;
                TileLayout l = TileLayout::Full;
                if (wp == kHotkeyTileLeft)
                    l = lastTileStep_ == 0 ? TileLayout::LeftHalf : (lastTileStep_ == 1 ? TileLayout::TopLeft : TileLayout::BottomLeft);
                else if (wp == kHotkeyTileRight)
                    l = lastTileStep_ == 0 ? TileLayout::RightHalf : (lastTileStep_ == 1 ? TileLayout::TopRight : TileLayout::BottomRight);
                else if (wp == kHotkeyTileUp) l = TileLayout::Full;
                else if (wp == kHotkeyTileDown) l = TileLayout::BottomHalf;
                else if (wp == kHotkeyTileCenter) l = TileLayout::Center;
                if (fg && fg != overlay_ && WindowTiler::canTile(fg) && kbTiler_.apply(fg, l))
                    SetTimer(overlay_, kTimerTileVerify, 150, nullptr);
            }
        }
        return 0;
    case WM_KEYDOWN: {
        const bool ctrl = GetKeyState(VK_CONTROL) < 0;
        if (drag_) {
            if (wp == VK_ESCAPE) endDrag(false);
            return 0;
        }
        if (newDesktop_ != NewDesktop::None && wp != VK_ESCAPE && wp != VK_RETURN) return 0;  // no desktop switches in between
        if (wp == VK_ESCAPE && quickLook_) quickLook(nullptr);
        else if (wp == VK_ESCAPE && !searchQuery_.empty()) { searchQuery_.clear(); updateSearchFilter(); }
        else if (wp == VK_ESCAPE) close(previous_, "esc");
        else if (wp == VK_RETURN) close(focus_ ? focus_ : previous_, "enter");
        else if (state_ != State::Open && state_ != State::Opening) {}
        else if (wp == VK_BACK && !searchQuery_.empty()) {
            searchQuery_.pop_back();
            updateSearchFilter();
        }
        else if (wp == VK_SPACE && searchQuery_.empty()) {
            if (!(lp & (1 << 30))) quickLook(quickLook_ ? nullptr : focus_);  // not on auto-repeat
        }
        else if (ctrl && (wp == VK_LEFT || wp == VK_RIGHT) && desktopState_)
            requestDesktop(shownDesktop() + (wp == VK_RIGHT ? 1 : -1));
        else if (!ctrl && (wp == VK_LEFT || wp == VK_RIGHT || wp == VK_UP || wp == VK_DOWN)) {
            const NavDir dir = wp == VK_LEFT ? NavDir::Left : wp == VK_RIGHT ? NavDir::Right : wp == VK_UP ? NavDir::Up : NavDir::Down;
            int cur = -1;
            for (std::size_t i = 0; i < windows_.size(); ++i)
                if (windows_[i].hwnd == focus_) cur = int(i);
            const int next = navigate(slots_, cur, dir);
            if (next >= 0) {
                setFocus(windows_[next].hwnd);
                if (quickLook_) quickLook(focus_);
            }
        }
        else if (!ctrl && searchQuery_.empty() && wp >= '1' && wp <= '9') requestDesktop(int(wp - '1'));
        else if (ctrl && wp == 'N') desktops_.create();
        return 0;
    }
    case WM_CHAR: {
        if ((state_ != State::Open && state_ != State::Opening) || drag_ || quickLook_) return 0;
        const wchar_t ch = static_cast<wchar_t>(wp);
        if (GetKeyState(VK_CONTROL) < 0 || GetKeyState(VK_MENU) < 0) return 0;
        if (ch < 0x20 || ch == 0x7F) return 0;
        // Keep bare Space for Quick Look and 1-9 for desktop switching when no search is active.
        if (searchQuery_.empty() && (ch == L' ' || (ch >= L'1' && ch <= L'9'))) return 0;
        if (searchQuery_.size() < 48) {
            searchQuery_.push_back(ch);
            updateSearchFilter();
        }
        return 0;
    }
    case WM_MOUSEMOVE: {
        if (state_ != State::Open && state_ != State::Opening) return 0;
        // Only real movement changes the focus, so a keyboard selection survives a still mouse.
        const POINT pt{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
        if (pt.x == lastMouse_.x && pt.y == lastMouse_.y) return 0;
        lastMouse_ = pt;
        if (pressed_ && !drag_ && (std::abs(pt.x - pressAt_.x) > GetSystemMetrics(SM_CXDRAG) || std::abs(pt.y - pressAt_.y) > GetSystemMetrics(SM_CYDRAG)) &&
            !moving_)
            dragTo(pt.x, pt.y);
        else if (drag_) dragTo(pt.x, pt.y);
        if (drag_) return 0;
        if (const int hot = stripTileAt(pt.x, pt.y); hot != stripHot_) {
            stripHot_ = hot;
            comp_.setStrip(stripContent());
        }
        if (quickLook_) return 0;  // the enlarged card covers the slots
        if (!cardClose_.empty() && cardClose_.contains(pt.x, pt.y)) {  // on the card's close button: keep the card hovered
            setTrafficHot(-1);
            updateCardClose(pt.x, pt.y);
            return 0;
        }
        if (const int fi = focusIndex(); fi >= 0) {
            const TrafficLights tl = trafficFor(fi);
            if (!tl.empty() && tl.zone.contains(pt.x, pt.y)) {  // on the buttons: keep the card hovered
                setTrafficHot(tl.hitTest(pt.x, pt.y));
                updateCardClose(pt.x, pt.y);
                return 0;
            }
        }
        setTrafficHot(-1);
        const int i = cardAt(pt.x, pt.y);
        setFocus(i >= 0 ? windows_[i].hwnd : nullptr);
        updateCardClose(pt.x, pt.y);
        return 0;
    }
    case WM_MOUSEWHEEL:
        onScroll(GET_WHEEL_DELTA_WPARAM(wp));
        return 0;
    case WM_MOUSEHWHEEL:
        onHScroll(GET_WHEEL_DELTA_WPARAM(wp));
        return 0;
    case WM_SETTINGCHANGE:
        if (wp == SPI_SETDESKWALLPAPER && state_ == State::Idle) updateBackdrops(true);
        return 0;
    case kMsgOpenSettings:
        openSettings();
        return 0;
    case kMsgOpenEffectsSettings:
        openControlCenter(ui::ControlCenterPage::Effects);
        return 0;
    case kMsgOpenControlCenter:
        openControlCenter(ui::ControlCenterPage::Home);
        return 0;
    case kMsgSearch:
        toggleSearch();
        return 0;
    case UpdateChecker::kMsgUpdateChecked:
        controlCenter_.refresh();
        return 0;
    case kMsgDesktopCommand:
        log::write("desktop command %llu", static_cast<unsigned long long>(wp));
        if (newDesktop_ != NewDesktop::None) {}
        else if (wp == kDesktopNew) desktops_.create();
        else if (!desktopState_) {}
        else if (wp == kDesktopNext) requestDesktop(shownDesktop() + 1);
        else if (wp == kDesktopPrev) requestDesktop(shownDesktop() - 1);
        else if (wp >= 1 && wp <= 64) requestDesktop(int(wp) - 1);
        return 0;
    case WM_LBUTTONDOWN: {
        if ((state_ != State::Open && state_ != State::Opening) || quickLook_ || moving_) return 0;
        const double x = GET_X_LPARAM(lp), y = GET_Y_LPARAM(lp);
        const int i = !cardClose_.empty() && cardClose_.contains(x, y) ? -1 : cardAt(x, y);
        if (i < 0) return 0;
        pressed_ = windows_[i].hwnd;
        pressAt_ = {GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
        SetCapture(overlay_);
        return 0;
    }
    case WM_CAPTURECHANGED:
        if (drag_) endDrag(false);
        pressed_ = nullptr;
        return 0;
    case kMsgMoveDone:
        if (moving_ && lp == moveToken_) moveDone(static_cast<MoveResult>(wp));
        return 0;
    case WM_MBUTTONUP: {
        if ((state_ != State::Open && state_ != State::Opening) || drag_ || quickLook_) return 0;
        const double x = GET_X_LPARAM(lp), y = GET_Y_LPARAM(lp);
        const int i = cardAt(x, y);
        if (i >= 0) trafficAction(i, int(TrafficButton::Close));
        return 0;
    }
    case WM_LBUTTONUP: {
        const bool dragged = drag_ != nullptr;
        if (dragged) dragTo(GET_X_LPARAM(lp), GET_Y_LPARAM(lp));  // the tile under the mouse now
        endDrag(true);
        if (dragged) return 0;
        if (newDesktop_ != NewDesktop::None && stripLayout_.band.contains(GET_X_LPARAM(lp), GET_Y_LPARAM(lp))) return 0;
        if (state_ != State::Open && state_ != State::Opening) return 0;
        const double x = GET_X_LPARAM(lp), y = GET_Y_LPARAM(lp);
        if (quickLook_) {
            if (quickLookRect_.contains(x, y)) { close(quickLook_, "click"); return 0; }
            quickLook(nullptr);
            if (!stripLayout_.band.contains(x, y)) return 0;
        }
        for (std::size_t i = 0; i < stripLayout_.closes.size(); ++i)
            if (int(i) == stripHot_ && stripLayout_.closes[i].contains(x, y)) { removeDesktop(int(i)); return 0; }
        for (std::size_t i = 0; i < stripLayout_.tiles.size(); ++i)
            if (stripLayout_.tiles[i].contains(x, y)) {  // like macOS: go there and leave the overview; Alt stays in it
                const bool stay = GetKeyState(VK_MENU) < 0;
                if (!stay && desktopState_ && int(i) == shownDesktop()) { close(topWindow(), "desktop"); return 0; }
                requestDesktop(int(i), !stay && veilable_);
                if (!stay && !veilable_) exitAfterSwitch_ = pendingDesktop_ >= 0;  // close once it is there
                return 0;
            }
        if (stripLayout_.plus.contains(x, y)) { desktops_.create(); return 0; }
        if (stripLayout_.band.contains(x, y)) return 0;  // empty strip area: stay open
        if (const int fi = focusIndex(); fi >= 0 && !cardClose_.empty() && cardClose_.contains(x, y)) {
            trafficAction(fi, int(TrafficButton::Close));  // same as the red dot: the app may still ask to save
            return 0;
        }
        if (const int fi = focusIndex(); fi >= 0) {
            const TrafficLights tl = trafficFor(fi);
            if (!tl.empty() && tl.zone.contains(x, y)) {
                if (const int b = tl.hitTest(x, y); b >= 0) trafficAction(fi, b);
                return 0;
            }
        }
        const int i = cardAt(x, y);
        close(i >= 0 ? windows_[i].hwnd : previous_, "click");
        return 0;
    }
    case CompositorThread::kMsgReady:
        updateBackdrops(true);  // decode wallpapers now, not on the first open
        warmUp();
        if (state_ == State::Idle) trimWorkingSet();
        return 0;
    case CompositorThread::kMsgEnterDone:
        if (state_ == State::Opening) {
            state_ = State::Open;
            focusDimmer_.setSuppressed(true, 0.0);  // under the backdrop now
            if (slideTo_ >= 0) startSlide(std::exchange(slideTo_, -1));
        }
        // A slideshow may have moved on without telling us. Explorer answers, and it is busy for up to a second while and
        // right after it switches desktops (measured): ask later then, or this thread misses the end of the switch.
        if (state_ == State::Closing || pendingDesktop_ >= 0) backdropsDue_ = true;
        else updateBackdrops(false);
        if (opt_.benchCycles > 0) {
            collectBenchSamples();
            if (opt_.benchDesktops) { benchDesktops(); return 0; }
            if (opt_.benchRearrange) benchDrag();
            SetTimer(overlay_, kTimerBenchClose, opt_.benchRearrange ? 4200 : 400, nullptr);
        }
        return 0;
    case CompositorThread::kMsgExitDone: {
        if (state_ != State::Closing || lp != exitId_) return 0;  // reopened mid-exit
        HWND selected = reinterpret_cast<HWND>(wp);
        if (selected && IsIconic(selected)) WindowManager::activate(selected);
        const HWND veiled = std::exchange(exitVeil_, nullptr);
        if (veiled) focusDimmer_.fadeInBehind(veiled, 0.0);  // first: the overlay shows it just as dark
        ShowWindow(overlay_, SW_HIDE);
        if (veiled) comp_.clearVeil();
        state_ = State::Idle;
        searchQuery_.clear();
        windows_.clear();
        slots_.clear();
        if (rebuildPending_) {  // the display changed while the overview was open
            rebuildPending_ = false;
            startCompositor();
        }
        hook_.reinstall();  // re-arm in case Windows dropped the hook (it does so silently on a timeout)
        trimWorkingSet();
        // Release overview suppression only after Mission Control is fully hidden & idle (MC-02).
        effects_.setOverviewSuppressed(false, overviewGen_);
        if (!veiled) focusDimmer_.setSuppressed(false, std::max(0.20, cfg_.dimOutDuration));
        windowPin_.setSuppressed(false);
        if (std::exchange(searchDue_, false)) search_.toggle();
        if (backdropsDue_) SetTimer(overlay_, kTimerWallpaper, kWallpaperMs, nullptr);
        if (opt_.benchCycles > 0) {
            collectBenchSamples();
            const bool timeUp = opt_.benchSeconds > 0 && GetTickCount64() - benchStart_ >= ULONGLONG(opt_.benchSeconds) * 1000;
            if (++benchCycle_ < opt_.benchCycles && !timeUp) SetTimer(overlay_, kTimerBenchOpen, 300, nullptr);
            else { writeBenchCsv(); DestroyWindow(overlay_); }
        }
        return 0;
    }
    case WM_TIMER:
        KillTimer(overlay_, wp);
        if (wp == kTimerBenchOpen) open();
        if (wp == kTimerBenchClose) close(previous_, "bench");
        if (wp == kTimerRefresh) refreshWindows();
        if (wp == kTimerClose) sendCloses();
        if (wp == kTimerWallpaper && state_ == State::Idle && std::exchange(backdropsDue_, false)) updateBackdrops(false);  // else after that close
        if (wp == kTimerCloseCheck) {  // still there: it refused, or is not done asking
            settleCloses(true);
            refreshWindows();
        }
        if (wp == kTimerScrubEnd) endScroll();
        if (wp == kTimerPlace && drag_) {
            applyPlace(arrange_.wanted);
            sendDrag(lastMouse_.x, lastMouse_.y);  // the new place can have another size
        }
        if (wp == kTimerMove && (newDesktop_ == NewDesktop::Creating || newDesktop_ == NewDesktop::Returning)) {
            if (newDesktop_ == NewDesktop::Creating) log::write("drag: no new desktop after %u ms", kNewDesktopTimeoutMs);
            finishNewDesktop();
        } else if (wp == kTimerMove && moving_) {
            log::write("drag: no answer from the shell after %u ms", kMoveTimeoutMs);
            moveDone(MoveResult::Broken);
        }
        if (wp == kTimerSwitch && pendingDesktop_ >= 0) {
            // Timers run before the change event when this thread was held up: look before calling the switch lost.
            const int was = desktopState_->current;
            onDesktopChanged();
            if (desktopState_->current != was) return 0;
            log::write("desktop: no switch to %d reported%s", pendingDesktop_, jumping_ ? ", trying the shortcut" : "");
            desktops_.endJump();
            if (std::exchange(jumping_, false)) {
                jumpBroken_ = true;
                if (goToward(pendingDesktop_)) return 0;
            }
            pendingDesktop_ = -1;
            if (state_ == State::Open || state_ == State::Opening) comp_.setStrip(stripContent());
            refreshWindows();
            if (exitAfterSwitch_ && state_ == State::Closing) finishLanding();
        }
        if (wp == kTimerExitSwitch && exitAfterSwitch_ && state_ == State::Closing) {
            finishLanding();
        } else if (wp == kTimerExitSwitch && exitAfterSwitch_) {
            refreshWindows();
            // Never previous_: it is on the desktop just left, and activating it would switch back.
            close(topWindow(), "desktop");
        }
        if (wp == kTimerSwipeLock) { swipeLocked_ = false; hAccum_ = 0; }
        if (wp == kTimerTileVerify && kbTiler_.verify()) SetTimer(overlay_, kTimerTileVerify, 150, nullptr);
        return 0;
    case WM_DISPLAYCHANGE:
    case WM_DPICHANGED:
        // Monitors, resolution or scaling changed: every rect we hold is stale. Close an open overview
        // (cards would fly to wrong places) and rebuild the scene for the new virtual screen once idle.
        log::write("display change (msg 0x%X)", msg);
        hook_.reinstall();
        effects_.onDisplayChanged();
        hotCorners_.reposition();
        focusDimmer_.reposition();
        if (state_ == State::Idle) startCompositor();
        else { rebuildPending_ = true; close(previous_, "display change"); }
        return 0;
    case WM_WTSSESSION_CHANGE:
        if (wp == WTS_SESSION_LOCK) effects_.setSessionLocked(true);
        else if (wp == WTS_SESSION_UNLOCK) {
            effects_.setSessionLocked(false);
            hook_.forgetKeys();
        }
        return 0;
    case WM_POWERBROADCAST:
        if (wp == PBT_APMSUSPEND) {
            effects_.onPowerSuspend();
        } else if (wp == PBT_APMRESUMEAUTOMATIC || wp == PBT_APMRESUMESUSPEND) {
            // After sleep the GPU device may be gone and Windows may have dropped the hook.
            log::write("resume from sleep (0x%llX)", static_cast<unsigned long long>(wp));
            hook_.reinstall();
            effects_.onPowerResume();
            if (state_ == State::Idle) startCompositor();
            else { rebuildPending_ = true; close(previous_, "resume"); }
        }
        return TRUE;
    case WM_DESTROY:
        WTSUnRegisterSessionNotification(overlay_);
        trayFlyout_.close();
        search_.configure(nullptr, false, {}, {});
        KeyboardHook::takeAltTab(nullptr);
        switcher_.configure(nullptr, false, {}, {});
        touchpad_.stop();
        restorer_.stop();
        decorate_.close();
        controlCenter_.close();
        windowPin_.clearAll();
        focusDimmer_.stop();
        hotCorners_.stop();
        effects_.shutdown();
        hook_.stop();  // give Win+Tab back to Windows first
        tray_.remove();
        comp_.stop();  // thumbnails must be unregistered while their destination window still exists
        for (int id : {kHotkeyId, kHotkeyBridgeWin, kHotkeyBridge, kHotkeyAppExpose, kHotkeyDesktopPrevWin, kHotkeyDesktopPrev, kHotkeyDesktopNextWin, kHotkeyDesktopNext, kHotkeySearchWin, kHotkeySearch, kHotkeySwitch, kHotkeySwitchShift, kHotkeyFocus, kHotkeyFocusShift,
                       kHotkeyTileLeft, kHotkeyTileRight, kHotkeyTileUp, kHotkeyTileDown, kHotkeyTileCenter,
                       kHotkeyTilePin, kHotkeyTileNextMon, kHotkeySameAppNext, kHotkeySameAppPrev}) UnregisterHotKey(overlay_, id);
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(overlay_, msg, wp, lp);
}

void App::trimWorkingSet() {
    // Idle pages go to the standby list; they fault back in cheaply on the next open (latency is
    // measured by the benchmark). Private bytes do not change.
    if (opt_.noTrim) return;
    if (!SetProcessWorkingSetSize(GetCurrentProcess(), SIZE_T(-1), SIZE_T(-1))) log::lastError("SetProcessWorkingSetSize");
}

// Samples are streamed to disk each transition so long soak runs measure the app, not the sample buffer.
void App::collectBenchSamples() {
    if (!benchFile_) {
        DWM_TIMING_INFO ti{sizeof ti};
        LARGE_INTEGER f;
        QueryPerformanceFrequency(&f);
        refreshMs_ = SUCCEEDED(DwmGetCompositionTimingInfo(nullptr, &ti)) ? 1000.0 * double(ti.qpcRefreshPeriod) / double(f.QuadPart) : 0.0;
        if (_wfopen_s(&benchFile_, opt_.benchCsv.c_str(), L"w") || !benchFile_) { log::write("bench: cannot write csv"); benchFile_ = nullptr; return; }
        fprintf(benchFile_, "cycle,kind,cards,t_ms,interval_ms,work_ms,latency_ms,refresh_ms,presented,refreshes,present_gap_max_ms,present_gap_at_ms\n");
    }
    static const char* kinds[] = {"none", "enter", "exit", "relayout", "interaction"};
    for (auto& s : comp_.takeSamples()) {
        fprintf(benchFile_, "%d,%s,%d,%.3f,%.3f,%.4f,%.3f,%.3f,%u,%u,%.3f,%.1f\n", benchCycle_, kinds[s.kind], s.cards, s.tMs, s.intervalMs, s.workMs, s.latencyMs, refreshMs_,
                s.shown.presented, s.shown.refreshes, s.shown.maxGapMs, s.shown.maxGapAtMs);
        ++benchFrames_;
    }
}

// The mouse of `--bench-rearrange`: picks up the first card, visits five others and drops it, with messages posted to the
// overlay only, 250 per second.
void App::benchDrag() {
    if (slots_.size() < 2) return;
    std::vector<Rect> stops;
    for (std::size_t k = 0; k <= 5; ++k) stops.push_back(slots_[k * (slots_.size() - 1) / 5]);
    std::thread([ov = overlay_, stops] {
        const HANDLE tick = CreateWaitableTimerExW(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);
        if (!tick) return;
        auto post = [&](UINT m, double x, double y) { PostMessageW(ov, m, MK_LBUTTON, MAKELPARAM(WORD(short(std::lround(x))), WORD(short(std::lround(y))))); };
        post(WM_LBUTTONDOWN, stops[0].cx(), stops[0].cy());
        for (std::size_t s = 1; s < stops.size(); ++s)
            for (int i = 1; i <= 150; ++i) {  // 360 ms on the way, 240 ms there
                const double q = std::min(1.0, i / 90.0), e = q * q * (3 - 2 * q);
                LARGE_INTEGER due;
                due.QuadPart = -40000;  // 4 ms
                SetWaitableTimer(tick, &due, 0, nullptr, nullptr, FALSE);
                WaitForSingleObject(tick, INFINITE);
                if (i <= 90) post(WM_MOUSEMOVE, lerp(stops[s - 1].cx(), stops[s].cx(), e), lerp(stops[s - 1].cy(), stops[s].cy(), e));
            }
        post(WM_LBUTTONUP, stops.back().cx(), stops.back().cy());
        CloseHandle(tick);
    }).detach();
}

// `--bench-desktops`: messages as from `--desktop N` and a click on a tile, to our overlay only. Every cycle ends on the
// other desktop, so an even number of cycles ends where it began.
void App::benchDesktops() {
    if (!desktopState_ || desktopState_->desktops.size() < 2 || stripLayout_.tiles.size() < 2) { log::write("bench: needs two desktops"); close(previous_, "bench"); return; }
    const int home = desktopState_->current, other = home > 0 ? home - 1 : 1;
    std::thread([ov = overlay_, home, other, tile = stripLayout_.tiles[std::size_t(other)]] {
        for (int d : {other, home}) {
            PostMessageW(ov, kMsgDesktopCommand, WPARAM(d + 1), 0);
            Sleep(1300);  // the shell's switch and its animation
        }
        PostMessageW(ov, WM_LBUTTONUP, 0, MAKELPARAM(WORD(short(std::lround(tile.cx()))), WORD(short(std::lround(tile.cy())))));
    }).detach();
}

void App::writeBenchCsv() {
    if (!benchFile_) return;
    fclose(benchFile_);
    benchFile_ = nullptr;
    log::write("bench: wrote %zu frames, refresh %.3f ms", benchFrames_, refreshMs_);
}

}  // namespace mc
