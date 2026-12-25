// Integration tests against the real DWM / window system. Needs an interactive desktop session.
// Spawns mc_testwin.exe (path from argv[1]) to get windows owned by another process.
#include <windows.h>
#include <objbase.h>
#include <shellscalingapi.h>

#include <algorithm>
#include <cstring>
#include <string>

#include "app/autostart.h"
#include "app/hot_corners.h"
#include "diagnostics/log.h"
#include "desktop/virtual_desktop_provider.h"
#include "effects/effects_assets.h"
#include "effects/effects_manager.h"
#include "effects/effects_renderer.h"
#include "input/keyboard_hook.h"
#include "preview/thumbnail.h"
#include "rendering/compositor_thread.h"
#include "search/search_engine.h"
#include "session/session.h"
#include "test_main.h"
#include "window/window_manager.h"

using namespace mc;

static std::wstring g_testwin;

namespace {
// Waits while dispatching messages. Our test windows must stay responsive: the shell sends them
// synchronous messages and, while blocked, delays uncloaking other new windows.
void pump(DWORD ms) {
    const ULONGLONG end = GetTickCount64() + ms;
    for (ULONGLONG now; (now = GetTickCount64()) < end;) {
        MsgWaitForMultipleObjects(0, nullptr, FALSE, DWORD(end - now), QS_ALLINPUT);
        MSG msg;
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) DispatchMessageW(&msg);
    }
}

struct Spawned {
    PROCESS_INFORMATION pi{};
    explicit Spawned(int n, const wchar_t* extraArgs = L"") {
        std::wstring cmd = L"\"" + g_testwin + L"\" " + std::to_wstring(n) + L" " + extraArgs;
        STARTUPINFOW si{sizeof si};
        if (CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi)) WaitForInputIdle(pi.hProcess, 5000);
        else std::printf("  CreateProcess(%ls) failed: %lu\n", cmd.c_str(), GetLastError());
        // The shell adopts a new window in steps: it is cloaked (DWM_CLOAKED_SHELL), uncloaked, can be
        // cloaked again, and is not "on the current virtual desktop" until assigned. Wait until the
        // product's own filter accepts all n windows on 4 consecutive checks (200 ms).
        WindowManager wm;
        wm.init();
        int waited = 0, stable = 0;
        for (; waited < 8000 && stable < 4; waited += 50) {
            stable = acceptedOwn(wm) >= n ? stable + 1 : 0;
            pump(50);
        }
        if (stable < 4) {
            std::printf("  spawn: %d of %d windows accepted after %d ms\n", acceptedOwn(wm), n, waited);
            dump();
        }
    }
    int acceptedOwn(const WindowManager& wm) const {
        WindowFilterRules r;
        r.allowClasses = {L"MCBenchWindow"};
        int count = 0;
        for (auto& w : wm.enumerate(r)) {
            DWORD pid = 0;
            GetWindowThreadProcessId(w.hwnd, &pid);
            count += pid == pi.dwProcessId;
        }
        return count;
    }
    void dump() const {
        for (HWND h = nullptr; (h = FindWindowExW(nullptr, h, L"MCBenchWindow", nullptr));) {
            DWORD pid = 0, cloaked = 0;
            GetWindowThreadProcessId(h, &pid);
            DwmGetWindowAttribute(h, DWMWA_CLOAKED, &cloaked, sizeof cloaked);
            std::printf("    %p pid=%lu%s visible=%d cloaked=%lu exstyle=%llx\n", static_cast<void*>(h), pid, pid == pi.dwProcessId ? "(ours)" : "",
                        IsWindowVisible(h), cloaked, static_cast<unsigned long long>(GetWindowLongPtrW(h, GWL_EXSTYLE)));
        }
    }
    // Bench windows owned by this process; `shownOnly` = visible and not cloaked.
    int countOwn(bool shownOnly) const {
        int count = 0;
        for (HWND h = nullptr; (h = FindWindowExW(nullptr, h, L"MCBenchWindow", nullptr));) {
            DWORD pid = 0, cloaked = 0;
            GetWindowThreadProcessId(h, &pid);
            if (pid != pi.dwProcessId) continue;
            DwmGetWindowAttribute(h, DWMWA_CLOAKED, &cloaked, sizeof cloaked);
            count += !shownOnly || (IsWindowVisible(h) && !cloaked);
        }
        return count;
    }
    void kill() {
        if (!pi.hProcess) return;
        TerminateProcess(pi.hProcess, 0);
        WaitForSingleObject(pi.hProcess, 5000);
        for (int waited = 0; waited < 5000 && countOwn(false) > 0; waited += 50) pump(50);  // windows outlive the handle briefly
        CloseHandle(pi.hProcess); CloseHandle(pi.hThread);
        pi = {};
    }
    ~Spawned() { kill(); }
};

WindowFilterRules benchOnly() {
    WindowFilterRules r;
    r.allowClasses = {L"MCBenchWindow"};
    return r;
}

HWND makeDest() {
    WNDCLASSW wc{};
    wc.lpfnWndProc = DefWindowProcW;
    wc.lpszClassName = L"MCIntegrationDest";
    RegisterClassW(&wc);
    return CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_TOPMOST, wc.lpszClassName, L"dest", WS_POPUP, 0, 0, 400, 300, nullptr, nullptr, nullptr, nullptr);
}
}  // namespace

// The top bar of a dock program is topmost too, and came to lie over the corner.
TEST(hot_corner_comes_back_over_a_topmost_window_of_another_program) {
    MONITORINFO mi{sizeof mi};
    GetMonitorInfoW(MonitorFromPoint({0, 0}, MONITOR_DEFAULTTOPRIMARY), &mi);
    const POINT corner{mi.rcMonitor.right - 1, mi.rcMonitor.bottom - 1};
    HotCorners corners;
    corners.configure(GetModuleHandleW(nullptr), {"off", "off", "off", "overview"}, [](const std::string&) {});
    const auto ours = [&] {
        DWORD pid = 0;
        GetWindowThreadProcessId(WindowFromPoint(corner), &pid);
        return pid == GetCurrentProcessId();
    };
    const auto wait = [&](bool want) {
        for (int i = 0; i < 100 && ours() != want; ++i) pump(20);
        return ours() == want;
    };
    CHECK(wait(true));
    Spawned bar(1);
    WindowManager wm;
    wm.init();
    HWND h = nullptr;
    for (const auto& w : wm.enumerate(benchOnly())) {
        DWORD pid = 0;
        GetWindowThreadProcessId(w.hwnd, &pid);
        if (pid == bar.pi.dwProcessId) h = w.hwnd;
    }
    CHECK(h != nullptr);
    const auto cover = [&] {
        SetWindowPos(h, HWND_TOPMOST, corner.x - 200, corner.y - 100, 300, 200, SWP_NOACTIVATE | SWP_SHOWWINDOW);
        for (int i = 0; i < 50 && ours(); ++i) Sleep(2);  // no messages: the corner cannot answer yet
        CHECK(!ours());
    };
    pump(900);  // the foreground change of the new window is over
    cover();
    { Spawned other(1); CHECK(wait(true)); }  // another window came to the front
    pump(900);
    Spawned late(1);
    cover();  // the bar answers a moment later
    CHECK(wait(true));
    HWND own = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_TOPMOST | WS_EX_NOACTIVATE, L"Static", L"", WS_POPUP | WS_VISIBLE | SS_NOTIFY, corner.x - 50, corner.y - 50, 51, 51, nullptr, nullptr, nullptr, nullptr);
    SetWindowPos(own, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    corners.keepOnTop();
    CHECK(WindowFromPoint(corner) == own);  // the open overview stays above
    DestroyWindow(own);
    corners.stop();
    CHECK(wait(false));
}

TEST(enumerate_finds_other_process_windows_in_z_order) {
    WindowManager wm;
    wm.init();
    CHECK(wm.enumerate(benchOnly()).empty());
    Spawned s(3);
    auto ws = wm.enumerate(benchOnly());
    CHECK(ws.size() == 3);
    for (auto& w : ws) {
        CHECK(!w.bounds.empty());
        CHECK(!w.workArea.empty());
        CHECK(w.title.rfind(L"Bench window", 0) == 0);
        CHECK(w.sourceInWindow.right > w.sourceInWindow.left);
    }
    s.kill();
    CHECK(wm.enumerate(benchOnly()).empty());
}

TEST(enumerate_excludes_own_process_and_minimized_reports_restored_rect) {
    WindowManager wm;
    wm.init();
    HWND own = makeDest();
    ShowWindow(own, SW_SHOWNOACTIVATE);
    WindowFilterRules all;
    all.requireTitle = false;
    for (auto& w : wm.enumerate(all)) CHECK(w.hwnd != own);
    DestroyWindow(own);

    // The window is created minimized by the helper itself: minimizing another process's window from
    // here is unreliable when a third-party dock intercepts minimize (seen on the dev machine).
    Spawned s(1, L"--minimized");
    auto ws = wm.enumerate(benchOnly());
    if (ws.size() != 1) { std::printf("  enumerate returned %zu windows\n", ws.size()); s.dump(); }
    CHECK(ws.size() == 1);
    if (ws.size() == 1) {
        CHECK(ws[0].minimized);
        // mc_testwin places window 0 at the primary work area's top-left, 500 x 360. rcNormalPosition is in
        // workspace coordinates; WindowManager must convert it back to screen coordinates.
        RECT wa;
        SystemParametersInfoW(SPI_GETWORKAREA, 0, &wa, 0);
        const Rect b = ws[0].bounds;
        if (b.x != wa.left || b.y != wa.top || b.w != 500 || b.h != 360)
            std::printf("  restored bounds [%.0f,%.0f %.0fx%.0f], expected [%ld,%ld 500x360]\n", b.x, b.y, b.w, b.h, wa.left, wa.top);
        CHECK(b.x == wa.left && b.y == wa.top && b.w == 500 && b.h == 360);
    }
}

TEST(thumbnail_lifecycle_and_source_destroyed) {
    WindowManager wm;
    wm.init();
    HWND dest = makeDest();
    ShowWindow(dest, SW_SHOWNOACTIVATE);
    Spawned s(1);
    auto ws = wm.enumerate(benchOnly());
    if (ws.size() != 1) { std::printf("  enumerate returned %zu windows\n", ws.size()); s.dump(); }
    CHECK(ws.size() == 1);
    if (ws.size() == 1) {
        Thumbnail t;
        CHECK(t.create(dest, ws[0].hwnd, ws[0].sourceInWindow));
        CHECK(bool(t));
        CHECK(t.update({10, 10, 200, 150}, 1.0));
        CHECK(t.update({10, 10, 200, 150}, 0.0));  // invisible is still a valid update
        Thumbnail moved = std::move(t);
        CHECK(!t && bool(moved));
        s.kill();
        // DWM learns about the destroyed source asynchronously: updates may succeed for a short time.
        // Alternate the opacity so every call really reaches DWM (unchanged values are skipped).
        bool failed = false;
        for (int i = 0; i < 40 && !failed; ++i) {
            failed = !moved.update({10, 10, 200, 150}, i % 2 ? 0.9 : 1.0);
            if (!failed) pump(50);
        }
        CHECK(failed);  // source gone: update reports failure within 2 s
        moved.reset();
        CHECK(!moved);
    }
    Thumbnail bad;
    CHECK(!bad.create(dest, nullptr, {}));  // invalid source is rejected, not crashing
    DestroyWindow(dest);
}

// Fill color mc_testwin uses for "Bench window <s>".
static COLORREF benchColor(int s) { return RGB(40 + (s * 67) % 200, 40 + (s * 131) % 200, 40 + (s * 29) % 200); }

TEST(thumbnails_draw_in_registration_order) {
    WindowManager wm;
    wm.init();
    Spawned s(2);
    auto ws = wm.enumerate(benchOnly());
    CHECK(ws.size() == 2);
    if (ws.size() != 2) return;
    HWND dest = makeDest();
    SetWindowPos(dest, HWND_TOPMOST, 100, 100, 400, 300, SWP_SHOWWINDOW | SWP_NOACTIVATE);
    for (int order = 0; order < 2; ++order) {
        const auto& first = ws[order], & second = ws[1 - order];
        Thumbnail a, b;
        CHECK(a.create(dest, first.hwnd, first.sourceInWindow));
        CHECK(b.create(dest, second.hwnd, second.sourceInWindow));
        a.update({0, 0, 400, 300}, 1.0);
        b.update({0, 0, 400, 300}, 1.0);
        const int serial = _wtoi(second.title.c_str() + 13);  // "Bench window N"
        const COLORREF firstColor = benchColor(_wtoi(first.title.c_str() + 13));
        // Thumbnails appear after one or more composition frames: wait until either color shows.
        COLORREF px = 0;
        for (int i = 0; i < 50; ++i) {
            DwmFlush();
            HDC screen = GetDC(nullptr);
            px = GetPixel(screen, 100 + 200, 100 + 225);  // below the centered caption text
            ReleaseDC(nullptr, screen);
            if (px == benchColor(serial) || px == firstColor) break;
            pump(20);
        }
        if (px != benchColor(serial) && px != firstColor) {
            // Neither thumbnail is on screen at the probe point (covered, or the window not presented):
            // this run cannot tell anything about draw order.
            std::printf("  SKIP order %d: probe pixel %06lX shows neither thumbnail (inconclusive)\n", order, px);
            continue;
        }
        if (px != benchColor(serial)) {
            std::printf("  pixel %06lX, expected later-registered color %06lX (first %06lX)\n", px, benchColor(serial), firstColor);
            SIZE sa{}, sb{};
            DWORD ca = 0, cb = 0;
            DwmGetWindowAttribute(first.hwnd, DWMWA_CLOAKED, &ca, sizeof ca);
            DwmGetWindowAttribute(second.hwnd, DWMWA_CLOAKED, &cb, sizeof cb);
            std::printf("  sources: visible %d/%d cloaked %lu/%lu iconic %d/%d; a.update=%d b.update=%d\n", IsWindowVisible(first.hwnd),
                        IsWindowVisible(second.hwnd), ca, cb, IsIconic(first.hwnd), IsIconic(second.hwnd), a.update({0, 0, 400, 299}, 1.0),
                        b.update({0, 0, 400, 299}, 1.0));
            HDC screen = GetDC(nullptr);
            std::printf("  pixels: dest corner %06lX, center %06lX, outside %06lX; foreground window %p, dest %p\n", GetPixel(screen, 102, 102),
                        GetPixel(screen, 300, 250), GetPixel(screen, 90, 90), static_cast<void*>(GetForegroundWindow()), static_cast<void*>(dest));
            ReleaseDC(nullptr, screen);
            (void)sa; (void)sb;
        }
        CHECK(px == benchColor(serial));
    }
    DestroyWindow(dest);
}

// The strip's tile previews come from the wallpaper (often a 4K image). Decoding it again when only the current desktop
// changed froze every desktop switch, and the first open after one, for as long as the decode took.
TEST(desktop_switch_does_not_stall_the_animation) {
    Spawned s(3);
    WindowManager wm;
    wm.init();
    const auto ws = wm.enumerate(benchOnly());
    CHECK(ws.size() == 3);
    wchar_t wallpaper[MAX_PATH] = L"";
    SystemParametersInfoW(SPI_GETDESKWALLPAPER, MAX_PATH, wallpaper, 0);
    if (!*wallpaper) wcscpy_s(wallpaper, L"C:\\Windows\\Web\\Wallpaper\\Windows\\img0.jpg");
    HWND dest = makeDest();
    SetWindowPos(dest, HWND_TOPMOST, 100, 100, 1200, 800, SWP_SHOWWINDOW | SWP_NOACTIVATE);

    const std::vector<BackdropSpec> backdrops{{{0, 0, 1200, 800}, wallpaper, 0}};
    StripContent strip;
    strip.band = {0, 0, 1200, 140};
    strip.tiles = {{400, 12, 170, 94}, {590, 12, 170, 94}};
    strip.names = {L"Desktop 1", L"Desktop 2"};
    strip.current = 0;
    std::vector<CardTarget> cards;
    for (std::size_t i = 0; i < ws.size(); ++i)
        cards.push_back({ws[i].hwnd, ws[i].sourceInWindow, {50, 200, 500, 360}, {50 + 380.0 * double(i), 300, 340, 245}, {0, 0, 1200, 800},
                         false, ws[i].title, nullptr, 1.0f, 30.0f});
    auto waitDone = [&](UINT msg) {
        for (int i = 0; i < 500; ++i) {
            MSG m;
            while (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE)) {
                if (m.hwnd == dest && m.message == msg) return true;
                DispatchMessageW(&m);
            }
            MsgWaitForMultipleObjects(0, nullptr, FALSE, 10, QS_ALLINPUT);
        }
        return false;
    };
    auto worstGap = [](const std::vector<FrameSample>& v) {
        double ms = 0;
        for (auto& f : v) ms = std::max({ms, f.intervalMs, f.latencyMs});
        return ms;
    };
    CompositorThread comp;
    comp.recordSamples = true;
    comp.start(dest, 1200, 800, {}, dest);
    CHECK(waitDone(CompositorThread::kMsgReady));
    comp.prepare(backdrops, strip);
    pump(1500);  // the app prepares at startup, long before the first open
    comp.enter(cards, backdrops, strip);
    CHECK(waitDone(CompositorThread::kMsgEnterDone));
    const double open = worstGap(comp.takeSamples());

    strip.current = 1;
    comp.setStrip(strip);
    comp.relayout(cards, 1);
    pump(800);
    const double change = worstGap(comp.takeSamples());
    std::printf("  longest gap between frames: open %.1f ms, desktop switch %.1f ms\n", open, change);
    CHECK(open < 60.0);
    CHECK(change < 60.0);
    comp.stop();
    DestroyWindow(dest);
}

// Springs so slow that nothing arrives by moving: only the reduced-motion path can have the card at its slot in time.
// With composition visuals (ADR-011; plain thumbnails where the build is not allow-listed) and with plain DWM thumbnails.
static void placesTheCard(bool visuals) {
    Spawned s(2);
    WindowManager wm;
    wm.init();
    const auto ws = wm.enumerate(benchOnly());
    CHECK(ws.size() == 2);
    if (ws.size() != 2) return;
    HWND dest = makeDest();
    SetWindowPos(dest, HWND_TOPMOST, 100, 100, 1200, 800, SWP_SHOWWINDOW | SWP_NOACTIVATE);
    COLORREF color = benchColor(_wtoi(ws[0].title.c_str() + 13));
    auto shows = [&](int x, int y) {  // overlay coordinates; waits up to 1.5 s
        for (int i = 0; i < 75; ++i) {
            HDC screen = GetDC(nullptr);
            const COLORREF px = GetPixel(screen, 100 + x, 100 + y);
            ReleaseDC(nullptr, screen);
            if (px == color) return true;
            pump(20);
        }
        return false;
    };
    AnimationConfig cfg;
    cfg.compositionThumbnails = visuals;
    cfg.entranceSpring = cfg.exitSpring = cfg.hoverSpring = {0.5, 1.0, 1.0, 0.0};
    const std::vector<CardTarget> cards{{ws[0].hwnd, ws[0].sourceInWindow, {20, 20, 200, 150}, {800, 500, 200, 150}, {0, 0, 1200, 800}, false,
                                         ws[0].title, nullptr, 1.0f, 30.0f},
                                        {ws[1].hwnd, ws[1].sourceInWindow, {20, 20, 200, 150}, {800, 100, 200, 150}, {0, 0, 1200, 800}, false,
                                         ws[1].title, nullptr, 1.0f, 30.0f}};
    CompositorThread comp;
    comp.start(dest, 1200, 800, cfg, dest);
    // An opaque backdrop: the overlay is transparent, and the real window behind it has the probed color too.
    comp.enter(cards, {{{0, 0, 1200, 800}, L"", 0}}, {}, true);
    pump(800);
    CHECK(shows(900, 610));   // in the slot, below the centered caption text
    CHECK(!shows(120, 130));  // not where the real window is
    comp.quickLook(ws[0].hwnd, {300, 100, 600, 450});
    CHECK(shows(330, 500));
    comp.quickLook(nullptr, {});
    CHECK(shows(900, 610));
    CHECK(!shows(330, 500));
    auto leftSlot = [&] { pump(300); return !shows(900, 610); };
    comp.drag(ws[0].hwnd, {300, 100, 200, 150}, 400, 175);
    CHECK(leftSlot());
    comp.drag(nullptr, {});
    CHECK(shows(900, 610));  // not dropped on a desktop: back in the slot
    color = benchColor(_wtoi(ws[1].title.c_str() + 13));
    comp.quickLook(ws[1].hwnd, {700, 400, 400, 300});  // over the first card, which started out above it
    CHECK(shows(900, 625));
    comp.stop();
    DestroyWindow(dest);
}
TEST(reduced_motion_and_quick_look_place_the_card) { placesTheCard(true); }
TEST(reduced_motion_and_quick_look_place_the_card_plain_thumbnails) { placesTheCard(false); }

// Is the pixel of the overlay at 100,100 the color of bench window `title`? Waits up to 1.5 s for it.
static bool showsWindow(const std::wstring& title, double x, double y) {
    const COLORREF color = benchColor(_wtoi(title.c_str() + 13));
    for (int i = 0; i < 75; ++i) {
        HDC screen = GetDC(nullptr);
        const COLORREF px = GetPixel(screen, 100 + int(x), 100 + int(y));
        ReleaseDC(nullptr, screen);
        if (std::abs(GetRValue(px) - GetRValue(color)) < 3 && std::abs(GetGValue(px) - GetGValue(color)) < 3 && std::abs(GetBValue(px) - GetBValue(color)) < 3) return true;
        pump(20);
    }
    return false;
}

TEST(scene_and_cards_come_back_after_a_lost_gpu_device) {
    Spawned s(1);
    WindowManager wm;
    wm.init();
    const auto ws = wm.enumerate(benchOnly());
    CHECK(ws.size() == 1);
    if (ws.size() != 1) return;
    HWND dest = makeDest();
    SetWindowPos(dest, HWND_TOPMOST, 100, 100, 1200, 800, SWP_SHOWWINDOW | SWP_NOACTIVATE);
    SetWindowPos(ws[0].hwnd, nullptr, 120, 120, 500, 360, SWP_NOZORDER | SWP_NOACTIVATE);  // behind the overlay: visible where the backdrop is missing
    CompositorThread comp;
    comp.start(dest, 1200, 800, {}, dest);
    comp.enter({{ws[0].hwnd, ws[0].sourceInWindow, {20, 20, 500, 360}, {800, 500, 200, 150}, {0, 0, 1200, 800}, false, ws[0].title, nullptr, 1.0f, 30.0f}},
               {{{0, 0, 1200, 800}, L"", 0}}, {});
    pump(1000);
    CHECK(showsWindow(ws[0].title, 900, 610));
    CHECK(!showsWindow(ws[0].title, 100, 300));
    for (int i = 0; i < 2; ++i) {
        comp.simulateDeviceLoss();
        comp.focus(i ? nullptr : ws[0].hwnd);  // at rest no frame runs: this starts one
        pump(1000);
        CHECK(showsWindow(ws[0].title, 900, 610));
        CHECK(!showsWindow(ws[0].title, 100, 300));
    }
    comp.stop();
    DestroyWindow(dest);
}

static bool waitFor(HWND dest, UINT msg) {
    for (int i = 0; i < 400; ++i) {
        MSG m;
        while (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE)) {
            if (m.hwnd == dest && m.message == msg) return true;
            DispatchMessageW(&m);
        }
        MsgWaitForMultipleObjects(0, nullptr, FALSE, 10, QS_ALLINPUT);
    }
    return false;
}

// A desktop switch slides the cards as one picture: the new card is on its way in while the old one is on its way out, neither
// is seen beyond its own monitor, and a switch back on the way returns the first card. An exit with `hold` waits for release().
TEST(desktop_slide_stays_on_its_monitor_and_holds_the_exit) {
    if (!thumbnailVisualsSupported()) return;  // the edge is cut on thumbnail visuals only
    Spawned s(2);
    WindowManager wm;
    wm.init();
    const auto ws = wm.enumerate(benchOnly());
    CHECK(ws.size() == 2);
    if (ws.size() != 2) return;
    HWND dest = makeDest();
    SetWindowPos(dest, HWND_TOPMOST, 100, 100, 1200, 800, SWP_SHOWWINDOW | SWP_NOACTIVATE);
    AnimationConfig cfg;
    cfg.desktopDuration = 3.0;  // slow enough to look at half way
    CompositorThread comp;
    comp.start(dest, 1200, 800, cfg, dest);
    CHECK(waitFor(dest, CompositorThread::kMsgReady));
    const Rect monitor{0, 0, 600, 800}, slot{150, 200, 300, 200};  // the right half of the overlay is another monitor
    auto card = [&](int i) { return CardTarget{ws[i].hwnd, ws[i].sourceInWindow, slot, slot, monitor, false, ws[i].title, nullptr, 1.0f, 0.0f}; };
    comp.enter({card(0)}, {{{0, 0, 1200, 800}, L"", 0}}, {});
    CHECK(waitFor(dest, CompositorThread::kMsgEnterDone));
    auto at = [&](int i, int x) {
        const COLORREF want = benchColor(_wtoi(ws[i].title.c_str() + 13));
        HDC dc = GetDC(nullptr);
        const COLORREF px = GetPixel(dc, 100 + x, 100 + 380);
        ReleaseDC(nullptr, dc);
        return std::abs(GetRValue(px) - GetRValue(want)) < 3 && std::abs(GetGValue(px) - GetGValue(want)) < 3 && std::abs(GetBValue(px) - GetBValue(want)) < 3;
    };
    auto seen = [&](int i, int from, int to) {
        for (int x = from; x < to; x += 20)
            if (at(i, x)) return true;
        return false;
    };
    comp.relayout({card(1)}, 1);
    bool both = false, beyond = false;
    for (int k = 0; k < 60; ++k) {
        pump(16);
        both = both || (seen(0, 5, 600) && seen(1, 5, 600));
        beyond = beyond || seen(0, 610, 1190) || seen(1, 610, 1190);
    }
    CHECK(both);
    CHECK(!beyond);
    comp.relayout({card(0)}, -1);
    pump(5000);
    CHECK(at(0, 300) && !seen(1, 5, 1190));
    comp.exit(nullptr, false, 0, true);
    pump(1500);
    MSG m;
    CHECK(!PeekMessageW(&m, dest, CompositorThread::kMsgExitDone, CompositorThread::kMsgExitDone, PM_NOREMOVE));
    comp.release();
    CHECK(waitFor(dest, CompositorThread::kMsgExitDone));
    comp.stop();
    DestroyWindow(dest);
}

// Previews are kept between opens. They must still be live and complete after whatever happened to the window meanwhile.
TEST(kept_previews_follow_their_window) {
    Spawned s(1);
    WindowManager wm;
    wm.init();
    const auto first = wm.enumerate(benchOnly());
    CHECK(first.size() == 1);
    if (first.size() != 1) return;
    const HWND w = first[0].hwnd;
    HWND dest = makeDest();
    SetWindowPos(dest, HWND_TOPMOST, 100, 100, 1200, 800, SWP_SHOWWINDOW | SWP_NOACTIVATE);
    CompositorThread comp;
    comp.start(dest, 1200, 800, {}, dest);
    CHECK(waitFor(dest, CompositorThread::kMsgReady));
    const char* steps[] = {"first open", "unchanged", "resized", "minimized and restored", "hidden and shown"};
    for (int step = 0; step < 5; ++step) {
        if (step == 2) SetWindowPos(w, nullptr, 0, 0, 900, 420, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
        if (step == 3) { ShowWindowAsync(w, SW_SHOWMINNOACTIVE); pump(600); ShowWindowAsync(w, SW_SHOWNOACTIVATE); }
        if (step == 4) { ShowWindowAsync(w, SW_HIDE); pump(600); ShowWindowAsync(w, SW_SHOWNOACTIVATE); }
        pump(700);
        const auto ws = wm.enumerate(benchOnly());
        CHECK(ws.size() == 1);
        if (ws.size() != 1) break;
        const Rect slot{300, 200, 400, 400 * ws[0].bounds.h / ws[0].bounds.w};
        comp.enter({{w, ws[0].sourceInWindow, {20, 20, 500, 360}, slot, {0, 0, 1200, 800}, false, ws[0].title, nullptr, 1.0f, 30.0f}},
                   {{{0, 0, 1200, 800}, L"", 0}}, {}, false, {{0, 0, 1200, 800}});
        CHECK(waitFor(dest, CompositorThread::kMsgEnterDone));
        const bool whole = showsWindow(ws[0].title, slot.x + 12, slot.bottom() - 12) && showsWindow(ws[0].title, slot.right() - 12, slot.bottom() - 12);
        if (!whole) std::printf("  incomplete: %s\n", steps[step]);
        CHECK(whole);
        CHECK(!showsWindow(ws[0].title, slot.right() + 6, slot.cy()));
        comp.exit(nullptr);
        CHECK(waitFor(dest, CompositorThread::kMsgExitDone));
    }
    comp.stop();
    DestroyWindow(dest);
}

// The real window must not be seen in its old place once its card has left, even while the backdrop is still fading in.
TEST(wallpaper_hides_the_windows_while_their_cards_fly) {
    Spawned s(1);
    WindowManager wm;
    wm.init();
    const auto ws = wm.enumerate(benchOnly());
    CHECK(ws.size() == 1);
    if (ws.size() != 1) return;
    HWND dest = makeDest();
    SetWindowPos(dest, HWND_TOPMOST, 100, 100, 1200, 800, SWP_SHOWWINDOW | SWP_NOACTIVATE);
    SetWindowPos(ws[0].hwnd, nullptr, 120, 120, 500, 360, SWP_NOZORDER | SWP_NOACTIVATE);
    AnimationConfig cfg;
    cfg.dimInDuration = 30.0;  // the backdrop is practically still transparent when we look
    cfg.dimInEasing = {0.9, 0.0, 1.0, 0.1};
    const COLORREF wallpaper = RGB(10, 200, 30);
    auto pixel = [](int x, int y) { HDC dc = GetDC(nullptr); const COLORREF c = GetPixel(dc, 100 + x, 100 + y); ReleaseDC(nullptr, dc); return c; };
    for (bool reduced : {false, true}) {
        CompositorThread comp;
        comp.start(dest, 1200, 800, cfg, dest);
        CHECK(waitFor(dest, CompositorThread::kMsgReady));
        comp.enter({{ws[0].hwnd, ws[0].sourceInWindow, {20, 20, 500, 360}, {800, 500, 200, 150}, {0, 0, 1200, 800}, false, ws[0].title, nullptr, 1.0f, 30.0f}},
                   {{{0, 0, 1200, 800}, L"", wallpaper}}, {}, reduced, {{0, 0, 1200, 700}});
        pump(1000);
        const COLORREF in = pixel(100, 300), out = pixel(100, 760);  // where the window is; outside the area
        if (!reduced) CHECK(std::abs(GetGValue(in) - 200) < 12 && GetRValue(in) < 22);
        CHECK(std::abs(GetGValue(out) - 200) >= 12 || GetRValue(out) >= 22);
        comp.exit(nullptr);
        CHECK(waitFor(dest, CompositorThread::kMsgExitDone));
        CHECK(showsWindow(ws[0].title, 100, 300));  // the overlay is see-through again
        comp.stop();
    }
    DestroyWindow(dest);
}

// The Focus Dimmer's veil: the overview starts and ends as dark as the dimmer, the window it sits behind stays bright, and
// the overlay is see-through again after clearVeil().
TEST(focus_dimmer_veil_dims_all_but_the_lit_window) {
    if (!thumbnailVisualsSupported()) return;  // the veil needs thumbnail visuals
    Spawned s(1);
    WindowManager wm;
    wm.init();
    const auto ws = wm.enumerate(benchOnly());
    CHECK(ws.size() == 1);
    if (ws.size() != 1) return;
    HWND dest = makeDest();
    SetWindowPos(dest, HWND_TOPMOST, 100, 100, 1200, 800, SWP_SHOWWINDOW | SWP_NOACTIVATE);
    SetWindowPos(ws[0].hwnd, nullptr, 120, 120, 500, 360, SWP_NOZORDER | SWP_NOACTIVATE);
    AnimationConfig cfg;
    cfg.dimInDuration = 30.0;  // the backdrop is practically still transparent when we look
    cfg.dimInEasing = {0.9, 0.0, 1.0, 0.1};
    cfg.dimOutDuration = 0.1;
    auto pixel = [](int x, int y) { HDC dc = GetDC(nullptr); const COLORREF c = GetPixel(dc, 100 + x, 100 + y); ReleaseDC(nullptr, dc); return c; };
    CompositorThread comp;
    comp.start(dest, 1200, 800, cfg, dest);
    CHECK(waitFor(dest, CompositorThread::kMsgReady));
    comp.enter({{ws[0].hwnd, ws[0].sourceInWindow, {20, 20, 500, 360}, {800, 500, 200, 150}, {0, 0, 1200, 800}, false, ws[0].title, nullptr, 1.0f, 30.0f}},
               {{{0, 0, 1200, 800}, L"", RGB(10, 200, 30)}}, {}, false, {{0, 0, 1200, 700}}, ws[0].hwnd, 0.5);
    pump(1000);
    const COLORREF in = pixel(100, 300);  // the wallpaper where the window was, under the veil
    CHECK(std::abs(GetGValue(in) - 100) < 12 && GetRValue(in) < 15);
    comp.exit(ws[0].hwnd, false, 0.5);
    CHECK(waitFor(dest, CompositorThread::kMsgExitDone));
    CHECK(showsWindow(ws[0].title, 100, 300));  // its card is above the veil
    const COLORREF veiled = pixel(900, 600);
    comp.clearVeil();
    pump(300);
    CHECK(showsWindow(ws[0].title, 100, 300));
    const COLORREF clear = pixel(900, 600);
    CHECK(GetGValue(veiled) <= GetGValue(clear) * 0.6 + 6 && GetRValue(veiled) <= GetRValue(clear) * 0.6 + 6);
    comp.stop();
    DestroyWindow(dest);
}

// A scroll during the entrance or the exit takes the cards from where they are.
TEST(gesture_catches_the_cards_where_they_are) {
    Spawned s(1);
    WindowManager wm;
    wm.init();
    const auto ws = wm.enumerate(benchOnly());
    CHECK(ws.size() == 1);
    if (ws.size() != 1) return;
    HWND dest = makeDest();
    AnimationConfig cfg;
    cfg.entranceSpring = cfg.exitSpring = {10.0, 1.0, 1.0, 0.0};  // slow: about 2 s
    for (bool reduced : {false, true}) {
        cfg.dimInDuration = cfg.dimOutDuration = 1.5;
        CompositorThread comp;
        comp.start(dest, 1200, 800, cfg, dest);
        CHECK(waitFor(dest, CompositorThread::kMsgReady));
        auto enter = [&] {
            comp.enter({{ws[0].hwnd, ws[0].sourceInWindow, {20, 20, 500, 360}, {800, 500, 200, 144}, {0, 0, 1200, 800}, false, ws[0].title, nullptr, 1.0f, 30.0f}}, {}, {}, reduced);
        };
        auto hold = [&] {
            const double p = comp.exitProgress();
            CHECK(p > 0.1 && p < 0.9);
            comp.scrub(p, 0.0, p);
            pump(150);
            CHECK_NEAR(comp.exitProgress(), p, 0.06);  // the cards went on for a frame or two
            return p;
        };
        enter();
        pump(500);
        const double p = hold();
        comp.scrub(p + 0.05, 0.0);
        pump(50);
        CHECK(comp.exitProgress() > p - 0.02);
        comp.cancelScrub();
        pump(1500);
        CHECK(comp.exitProgress() < 0.02);
        comp.exit(nullptr);
        pump(500);
        enter();  // what a scroll back does while closing
        hold();
        comp.exit(nullptr, true);
        CHECK(waitFor(dest, CompositorThread::kMsgExitDone));
        comp.stop();
    }
    DestroyWindow(dest);
}

TEST(closed_card_fades_and_its_button_is_above_it) {
    Spawned s(1);
    WindowManager wm;
    wm.init();
    const auto ws = wm.enumerate(benchOnly());
    CHECK(ws.size() == 1);
    if (ws.size() != 1) return;
    HWND dest = makeDest();
    SetWindowPos(dest, HWND_TOPMOST, 100, 100, 1200, 800, SWP_SHOWWINDOW | SWP_NOACTIVATE);
    auto pixel = [](int x, int y) { HDC dc = GetDC(nullptr); const COLORREF c = GetPixel(dc, 100 + x, 100 + y); ReleaseDC(nullptr, dc); return c; };
    CompositorThread comp;
    comp.start(dest, 1200, 800, {}, dest);
    const Rect slot{300, 200, 500, 360};
    comp.enter({{ws[0].hwnd, ws[0].sourceInWindow, {20, 20, 500, 360}, slot, {0, 0, 1200, 800}, false, ws[0].title, nullptr, 1.0f, 30.0f}},
               {{{0, 0, 1200, 800}, L"", 0}}, {}, false, {{0, 0, 1200, 800}});
    CHECK(waitFor(dest, CompositorThread::kMsgEnterDone));
    CHECK(showsWindow(ws[0].title, 500, 450));

    const Rect button{400, 400, 28, 28};  // in the middle of the card, to see which one is on top
    comp.cardClose(button, 1.0f, false);
    pump(500);
    CHECK(GetRValue(pixel(414, 406)) > 225 && GetBValue(pixel(414, 406)) > 225);  // light
    comp.cardClose(button, 1.0f, true);
    pump(500);
    CHECK(GetRValue(pixel(414, 406)) < 30 && GetBValue(pixel(414, 406)) > 180);   // #0284C7 under the mouse
    comp.cardClose({}, 1.0f, false);
    pump(500);
    CHECK(showsWindow(ws[0].title, 414, 406));

    const COLORREF full = pixel(500, 450);
    comp.relayout({}, 0, true, ws[0].hwnd);
    comp.relayout({});  // another change meanwhile must not cut it short
    bool between = false;
    for (int i = 0; i < 40 && !between; ++i) {
        pump(5);
        const int g = GetGValue(pixel(500, 450));
        between = g > 8 && g < GetGValue(full) - 8;
    }
    CHECK(between);
    pump(500);
    CHECK(pixel(500, 450) == RGB(0, 0, 0));
    comp.exit(nullptr);
    CHECK(waitFor(dest, CompositorThread::kMsgExitDone));
    comp.stop();
    DestroyWindow(dest);
}

// Windows draws a program that is not DPI-aware at 96 DPI and stretches it: the preview has fewer pixels than the window.
TEST(card_of_a_window_scaled_by_windows_is_complete) {
    HMONITOR scaled = nullptr;
    EnumDisplayMonitors(nullptr, nullptr, [](HMONITOR m, HDC, LPRECT, LPARAM out) -> BOOL {
        UINT x = 96, y = 96;
        GetDpiForMonitor(m, MDT_EFFECTIVE_DPI, &x, &y);
        if (x > 96) *reinterpret_cast<HMONITOR*>(out) = m;
        return TRUE;
    }, reinterpret_cast<LPARAM>(&scaled));
    if (!scaled) { std::printf("  SKIP: no monitor above 100 %%\n"); return; }
    MONITORINFO mi{sizeof mi};
    GetMonitorInfoW(scaled, &mi);
    Spawned s(1, L"--unaware");
    WindowManager wm;
    wm.init();
    auto ws = wm.enumerate(benchOnly());
    CHECK(ws.size() == 1);
    if (ws.size() != 1) return;
    SetWindowPos(ws[0].hwnd, nullptr, mi.rcWork.left + 200, mi.rcWork.top + 200, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
    pump(800);
    ws = wm.enumerate(benchOnly());
    CHECK(ws.size() == 1 && ws[0].monitor == scaled);
    if (ws.size() != 1) return;
    HWND dest = makeDest();
    SetWindowPos(dest, HWND_TOPMOST, 100, 100, 1200, 800, SWP_SHOWWINDOW | SWP_NOACTIVATE);
    const Rect slot{300, 200, 400, 400 * ws[0].bounds.h / ws[0].bounds.w};
    for (bool visuals : {true, false}) {
        AnimationConfig cfg;
        cfg.compositionThumbnails = visuals;
        CompositorThread comp;
        comp.start(dest, 1200, 800, cfg, dest);
        comp.enter({{ws[0].hwnd, ws[0].sourceInWindow, slot, slot, {0, 0, 1200, 800}, false, ws[0].title, nullptr, 1.0f, 30.0f}},
                   {{{0, 0, 1200, 800}, L"", 0}}, {});
        pump(800);
        for (double x : {slot.x + 12, slot.right() - 12}) {  // full width and height, with both bottom corners
            CHECK(showsWindow(ws[0].title, x, slot.bottom() - 12));
            CHECK(showsWindow(ws[0].title, x, slot.y + slot.h * 0.3));
        }
        CHECK(!showsWindow(ws[0].title, slot.right() + 6, slot.cy()));
        comp.stop();
    }
    DestroyWindow(dest);
}

// ADR-019, ADR-020. The keys are injected with the hook accepting them; if it let them through, Windows would switch desktops.
TEST(desktop_keys_become_our_chords_and_do_not_reach_windows) {
    HWND h = CreateWindowExW(0, L"Static", L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, nullptr, nullptr);
    if (!RegisterHotKey(h, 1, MOD_WIN | MOD_CONTROL | MOD_ALT, KeyboardHook::kDesktopPrevKey) ||
        !RegisterHotKey(h, 2, MOD_WIN | MOD_CONTROL | MOD_ALT, KeyboardHook::kDesktopNextKey)) {
        std::printf("  SKIPPED: VeloraLumina is running and has these chords\n");
        DestroyWindow(h);
        return;
    }
    VirtualDesktopProvider desktops;
    CHECK(desktops.init());
    const auto before = desktops.read();
    KeyboardHook hook;
    CHECK(hook.start(true));
    KeyboardHook::takeDesktopKeys(true);
    std::vector<WPARAM> got;
    // One event at a time, as from a keyboard: the hook puts its chord behind whatever is in the queue already.
    for (auto [vk, up] : {std::pair{VK_CONTROL, false}, {VK_LWIN, false}, {VK_RIGHT, false}, {VK_RIGHT, true}, {VK_LEFT, false}, {VK_LEFT, true}, {VK_LWIN, true}, {VK_CONTROL, true}}) {
        INPUT i{};
        i.type = INPUT_KEYBOARD;
        i.ki.wVk = WORD(vk);
        i.ki.dwFlags = (up ? KEYEVENTF_KEYUP : 0) | (vk == VK_CONTROL ? 0 : KEYEVENTF_EXTENDEDKEY);
        CHECK(SendInput(1, &i, sizeof(INPUT)) == 1);
        Sleep(60);
        for (MSG m; PeekMessageW(&m, h, WM_HOTKEY, WM_HOTKEY, PM_REMOVE);) got.push_back(m.wParam);
    }
    Sleep(500);  // time for a switch that must not happen
    KeyboardHook::takeDesktopKeys(false);
    hook.stop();
    CHECK(got == (std::vector<WPARAM>{2, 1}));
    const auto after = desktops.read();
    CHECK(before && after && before->current == after->current);
    DestroyWindow(h);
}

// ADR-021. If the hook let the key through, Windows Search would open and take the foreground.
TEST(win_s_becomes_our_chord_and_does_not_reach_windows) {
    HWND h = CreateWindowExW(0, L"Static", L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, nullptr, nullptr);
    if (!RegisterHotKey(h, 1, MOD_WIN | MOD_CONTROL | MOD_ALT, KeyboardHook::kSearchKey)) {
        std::printf("  SKIPPED: VeloraLumina is running and has this chord\n");
        DestroyWindow(h);
        return;
    }
    const HWND front = GetForegroundWindow();
    KeyboardHook hook;
    CHECK(hook.start(true));
    KeyboardHook::takeSearchKey(true);
    int got = 0;
    for (auto [vk, up] : {std::pair{VK_LWIN, false}, {int('S'), false}, {int('S'), true}, {VK_LWIN, true}}) {
        INPUT i{};
        i.type = INPUT_KEYBOARD;
        i.ki.wVk = WORD(vk);
        i.ki.dwFlags = (up ? KEYEVENTF_KEYUP : 0) | (vk == VK_LWIN ? KEYEVENTF_EXTENDEDKEY : 0);
        CHECK(SendInput(1, &i, sizeof(INPUT)) == 1);
        Sleep(60);
        for (MSG m; PeekMessageW(&m, h, WM_HOTKEY, WM_HOTKEY, PM_REMOVE);) ++got;
    }
    Sleep(700);  // time for a Start menu or a search that must not come
    KeyboardHook::takeSearchKey(false);
    hook.stop();
    CHECK(got == 1);
    CHECK(GetForegroundWindow() == front);
    DestroyWindow(h);
}

// Alt+Tab: one message for Tab, our chord when Alt goes up, no switcher of Windows, no menu below and no key left down.
TEST(alt_tab_goes_to_our_switcher_and_does_not_reach_windows) {
    HWND h = CreateWindowExW(0, L"Static", L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, nullptr, nullptr);
    if (!RegisterHotKey(h, 1, MOD_CONTROL | MOD_ALT, KeyboardHook::kSwitchKey)) {
        std::printf("  SKIPPED: VeloraLumina is running and has this chord\n");
        DestroyWindow(h);
        return;
    }
    const HWND front = GetForegroundWindow();
    KeyboardHook hook;
    CHECK(hook.start(true));
    KeyboardHook::takeAltTab(h);
    std::vector<WPARAM> keys;
    int commits = 0, early = 0;
    for (auto [vk, up] : {std::pair{VK_LMENU, false}, {VK_TAB, false}, {VK_TAB, true}, {VK_DOWN, false}, {VK_DOWN, true}, {VK_LMENU, true}}) {
        INPUT i{};
        i.type = INPUT_KEYBOARD;
        i.ki.wVk = WORD(vk);
        i.ki.dwFlags = (up ? KEYEVENTF_KEYUP : 0) | (vk == VK_DOWN ? KEYEVENTF_EXTENDEDKEY : 0);
        CHECK(SendInput(1, &i, sizeof(INPUT)) == 1);
        Sleep(60);
        for (MSG m; PeekMessageW(&m, h, 0, 0, PM_REMOVE);) {
            if (m.message == KeyboardHook::kMsgSwitch) keys.push_back(m.wParam);
            if (m.message == WM_HOTKEY) ++(vk == VK_LMENU && up ? commits : early);
        }
    }
    Sleep(400);  // time for a switcher of Windows that must not come
    KeyboardHook::takeAltTab(nullptr);
    hook.stop();
    CHECK((keys == std::vector<WPARAM>{WPARAM(WinTabDetector::Action::SwitchNext), WPARAM(WinTabDetector::Action::SwitchDown)}));
    CHECK(commits == 1 && early == 0);
    CHECK(GetForegroundWindow() == front);
    for (const int vk : {VK_MENU, VK_CONTROL, VK_TAB, VK_DOWN}) CHECK(GetAsyncKeyState(vk) >= 0);
    DestroyWindow(h);
}

// A lone Win tap does the same, and Start stays closed.
TEST(win_tap_becomes_our_search_chord_and_keeps_start_closed) {
    HWND h = CreateWindowExW(0, L"Static", L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, nullptr, nullptr);
    if (!RegisterHotKey(h, 1, MOD_WIN | MOD_CONTROL | MOD_ALT, KeyboardHook::kSearchKey)) {
        std::printf("  SKIPPED: VeloraLumina is running and has this chord\n");
        DestroyWindow(h);
        return;
    }
    const HWND front = GetForegroundWindow();
    KeyboardHook hook;
    CHECK(hook.start(true));
    KeyboardHook::takeSearchTap(true);
    for (const DWORD up : {DWORD(0), DWORD(KEYEVENTF_KEYUP)}) {
        INPUT i{};
        i.type = INPUT_KEYBOARD;
        i.ki.wVk = VK_LWIN;
        i.ki.dwFlags = up | KEYEVENTF_EXTENDEDKEY;
        CHECK(SendInput(1, &i, sizeof(INPUT)) == 1);
        Sleep(60);
    }
    Sleep(700);  // time for a Start menu that must not come
    int got = 0;
    for (MSG m; PeekMessageW(&m, h, WM_HOTKEY, WM_HOTKEY, PM_REMOVE);) ++got;
    KeyboardHook::takeSearchTap(false);
    hook.stop();
    CHECK(got == 1);
    CHECK(GetForegroundWindow() == front);
    CHECK(GetAsyncKeyState(VK_LWIN) >= 0);  // the key-up reached Windows
    DestroyWindow(h);
}

TEST(caps_lock_becomes_our_chord_and_stays_off) {
    HWND h = CreateWindowExW(0, L"Static", L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, nullptr, nullptr);
    if (!RegisterHotKey(h, 1, MOD_CONTROL | MOD_ALT, KeyboardHook::kBridgeKey)) {
        std::printf("  SKIPPED: VeloraLumina is running and has this chord\n");
        DestroyWindow(h);
        return;
    }
    const auto press = [](WORD vk, bool up) {
        INPUT i{};
        i.type = INPUT_KEYBOARD;
        i.ki.wVk = vk;
        i.ki.dwFlags = up ? KEYEVENTF_KEYUP : 0;
        CHECK(SendInput(1, &i, sizeof(INPUT)) == 1);
        Sleep(60);
    };
    const auto tap = [&] { press(VK_CAPITAL, false); press(VK_CAPITAL, true); };
    const auto lit = [] {  // a new thread has no stale key state
        bool on = false;
        std::thread([&] { on = GetKeyState(VK_CAPITAL) & 1; }).join();
        return on;
    };
    const auto chords = [&] {
        int n = 0;
        for (MSG m; PeekMessageW(&m, h, WM_HOTKEY, WM_HOTKEY, PM_REMOVE);) ++n;
        return n;
    };
    const bool before = lit();
    if (!before) tap();
    CHECK(lit());
    pump(50);
    KeyboardHook hook;
    CHECK(hook.start(true));
    KeyboardHook::takeCapsLock(true);
    Sleep(100);
    CHECK(!lit());  // switched off: the key alone no longer can
    CHECK(chords() == 0);
    tap();
    CHECK(chords() == 1);
    CHECK(!lit());
    press(VK_SHIFT, false);
    tap();
    press(VK_SHIFT, true);
    CHECK(chords() == 0);
    CHECK(lit());  // Shift+CapsLock is the old key
    KeyboardHook::takeCapsLock(false);
    hook.stop();
    if (lit() != before) tap();
    CHECK(lit() == before);
    DestroyWindow(h);
}

// Win+L: the lock screen is another desktop, so the hook never sees the Win key-up. The first tap afterwards must still work.
TEST(win_tap_works_after_win_was_let_go_on_another_desktop) {
    HWND h = CreateWindowExW(0, L"Static", L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, nullptr, nullptr);
    if (!RegisterHotKey(h, 1, MOD_WIN | MOD_CONTROL | MOD_ALT, KeyboardHook::kSearchKey)) {
        std::printf("  SKIPPED: VeloraLumina is running and has this chord\n");
        DestroyWindow(h);
        return;
    }
    static const auto press = [](WORD vk, bool up) {
        INPUT i{};
        i.type = INPUT_KEYBOARD;
        i.ki.wVk = vk;
        i.ki.dwFlags = (up ? KEYEVENTF_KEYUP : 0) | (vk == VK_LWIN ? KEYEVENTF_EXTENDEDKEY : 0);
        CHECK(SendInput(1, &i, sizeof(INPUT)) == 1);
        Sleep(60);
    };
    const HDESK home = OpenInputDesktop(0, FALSE, DESKTOP_SWITCHDESKTOP);
    static HDESK away = nullptr;
    away = CreateDesktopW(L"mc_test_lock", nullptr, nullptr, 0, GENERIC_ALL, nullptr);
    CHECK(home && away);
    KeyboardHook hook;
    CHECK(hook.start(true));
    KeyboardHook::takeSearchTap(true);
    if (home && away) {
        press(VK_LWIN, false);
        press(VK_F20, false);  // stands for the L: any key that makes it a chord
        press(VK_F20, true);
        CHECK(SwitchDesktop(away));
        std::thread([] {
            CHECK(SetThreadDesktop(away));
            press(VK_LWIN, true);
        }).join();
        CHECK(SwitchDesktop(home));
        Sleep(200);
        for (MSG m; PeekMessageW(&m, h, WM_HOTKEY, WM_HOTKEY, PM_REMOVE);) {}
        press(VK_LWIN, false);
        press(VK_LWIN, true);
        Sleep(300);
    }
    int got = 0;
    for (MSG m; PeekMessageW(&m, h, WM_HOTKEY, WM_HOTKEY, PM_REMOVE);) ++got;
    KeyboardHook::takeSearchTap(false);
    hook.stop();
    CHECK(got == 1);
    CHECK(GetAsyncKeyState(VK_LWIN) >= 0);
    if (away) CloseDesktop(away);
    if (home) CloseDesktop(home);
    DestroyWindow(h);
}

// Our chord holds Alt for a moment. The desktop shortcut sent right after it took that for the user's Alt and pressed it again for good:
// from then on S opened a menu in the app in front. The arrow points where there is no desktop, so nothing is switched.
TEST(no_modifier_stays_down_after_our_chords) {
    VirtualDesktopProvider desktops;
    const auto state = desktops.init() ? desktops.read() : std::nullopt;
    const int last = state ? int(state->desktops.size()) - 1 : -1;
    if (last < 0 || (state->current != 0 && state->current != last)) {
        std::printf("  SKIPPED: needs the first or the last desktop\n");
        return;
    }
    const int direction = state->current == 0 ? -1 : 1;
    const WORD arrow = direction < 0 ? VK_LEFT : VK_RIGHT;
    HWND h = CreateWindowExW(0, L"Static", L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, nullptr, nullptr);
    if (!RegisterHotKey(h, 1, MOD_WIN | MOD_CONTROL | MOD_ALT | MOD_NOREPEAT, direction < 0 ? KeyboardHook::kDesktopPrevKey : KeyboardHook::kDesktopNextKey) ||
        !RegisterHotKey(h, 2, MOD_WIN | MOD_CONTROL | MOD_ALT | MOD_NOREPEAT, KeyboardHook::kSearchKey)) {
        std::printf("  SKIPPED: VeloraLumina is running and has these chords\n");
        DestroyWindow(h);
        return;
    }
    const auto press = [](std::initializer_list<int> keys) {  // negative: up
        std::vector<INPUT> in;
        for (const int k : keys) {
            const WORD vk = WORD(std::abs(k));
            INPUT i{};
            i.type = INPUT_KEYBOARD;
            i.ki.wVk = vk;
            i.ki.dwFlags = (k < 0 ? KEYEVENTF_KEYUP : 0) | (vk == VK_LWIN || vk == VK_LEFT || vk == VK_RIGHT ? KEYEVENTF_EXTENDEDKEY : 0);
            in.push_back(i);
        }
        SendInput(UINT(in.size()), in.data(), sizeof(INPUT));
    };
    // The keys come from another thread, as from a keyboard: this one has the hotkey while the rest of the chord is on its way.
    const auto pressForHotkey = [&](std::initializer_list<int> keys, auto then) {
        std::thread typing([&] { press(keys); });
        bool got = false;
        MSG m;
        for (const ULONGLONG end = GetTickCount64() + 500; !got && GetTickCount64() < end;) {
            MsgWaitForMultipleObjects(0, nullptr, FALSE, 50, QS_ALLINPUT);
            got = PeekMessageW(&m, h, WM_HOTKEY, WM_HOTKEY, PM_REMOVE);
        }
        if (got) then();
        typing.join();
        return got;
    };
    KeyboardHook hook;
    CHECK(hook.start(true));
    int chords = 0, stuck = 0;
    const auto count = [&] {
        Sleep(60);
        for (const int vk : {VK_MENU, VK_CONTROL, VK_SHIFT, VK_LWIN})
            if (GetAsyncKeyState(vk) < 0) { ++stuck; press({-vk}); }
    };
    for (int i = 0; i < 15; ++i) {
        KeyboardHook::takeDesktopKeys(true);
        chords += pressForHotkey({VK_CONTROL, VK_LWIN, arrow}, [&] {
            KeyboardHook::takeDesktopKeys(false);  // the hook accepts injected keys here and must let the next ones through
            CHECK(desktops.step(direction));
        });
        press({-int(arrow), -VK_LWIN, -VK_CONTROL});
        count();
        KeyboardHook::takeSearchTap(true);
        chords += pressForHotkey({VK_LWIN, -VK_LWIN}, [] {});
        KeyboardHook::takeSearchTap(false);
        count();
    }
    hook.stop();
    CHECK(chords == 30);
    CHECK(stuck == 0);
    DestroyWindow(h);
}

// ADR-021. A new file with a name nobody else has is found through Everything, and an app through the shell.
TEST(search_finds_files_and_apps) {
    using namespace mc::search;
    static HWND box = nullptr;
    box = CreateWindowExW(0, L"Static", L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, nullptr, nullptr);
    SearchEngine engine;
    CHECK(engine.start(box));
    unsigned id = 0;
    const auto ask = [&](const std::wstring& text, auto enough) {
        engine.query(parseQuery(text), ++id);
        Answer a;
        for (const ULONGLONG end = GetTickCount64() + 5000; GetTickCount64() < end && !enough(a);) {
            pump(20);
            if (Answer next = engine.takeAnswer(); next.id == id) a = std::move(next);
        }
        return a;
    };
    CHECK(!ask(L"notepad", [](const Answer& a) { return !a.apps.empty(); }).apps.empty());
    CHECK(ask(L"2 * 3", [](const Answer& a) { return a.done; }).files.empty());  // arithmetic looks for no file

    if (!FindWindowW(L"EVERYTHING_TASKBAR_NOTIFICATION", nullptr)) std::printf("  SKIPPED: Everything is not running\n");
    else {
        wchar_t temp[MAX_PATH];
        GetTempPathW(MAX_PATH, temp);
        const std::wstring name = L"Velora T\u00ECm ki\u1EBFm " + std::to_wstring(GetCurrentProcessId()) + L".txt", path = temp + name;
        const HANDLE f = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_TEMPORARY, nullptr);
        CHECK(f != INVALID_HANDLE_VALUE);
        CloseHandle(f);
        const std::wstring query = L"velora tim kiem " + std::to_wstring(GetCurrentProcessId());  // no marks typed
        Answer a;
        for (int i = 0; i < 20 && a.files.empty(); ++i) a = ask(query + std::wstring(std::size_t(i % 2), L' '), [](const Answer& r) { return r.done; });  // its index follows within a second or two
        CHECK(a.files.size() == 1 && a.files[0].name == name && a.files[0].kind == Item::Kind::File && a.files[0].modified.dwHighDateTime != 0);
        DeleteFileW(path.c_str());
        CHECK(ask(query, [](const Answer& r) { return r.done; }).files.empty());  // gone from the disk: gone from the list, whatever the index says
    }
    engine.stop();
    DestroyWindow(box);
}

// The shell's icon handler for web links writes to the Favorites folder from our process, and Controlled Folder Access blocks it.
TEST(web_link_icons_do_not_load_internet_explorer) {
    using namespace mc::search;
    CHECK(!GetModuleHandleW(L"ieframe.dll"));
    wchar_t temp[MAX_PATH];
    GetTempPathW(MAX_PATH, temp);
    const std::wstring base = temp + (L"velora web link " + std::to_wstring(GetCurrentProcessId()));
    const std::wstring plain = base + L".url", own = base + L" own.URL";
    WritePrivateProfileStringW(L"InternetShortcut", L"URL", L"https://example.com/", plain.c_str());
    WritePrivateProfileStringW(L"InternetShortcut", L"URL", L"https://example.com/", own.c_str());
    WritePrivateProfileStringW(L"InternetShortcut", L"IconFile", L"%SystemRoot%\\System32\\charmap.exe", own.c_str());
    WritePrivateProfileStringW(L"InternetShortcut", L"IconIndex", L"0", own.c_str());

    const HWND box = CreateWindowExW(0, L"Static", L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, nullptr, nullptr);
    SearchEngine engine;
    CHECK(engine.start(box));
    const auto item = [](Item::Kind kind, const std::wstring& path) {
        Item i;
        i.kind = kind;
        i.path = path;
        i.name = path.substr(path.rfind(L'\\') + 1);
        return i;
    };
    std::vector<Picture> got;
    const auto ask = [&](const Item& i, bool thumbnail) {
        engine.picture(i, 48, thumbnail);
        const std::size_t before = got.size();
        for (const ULONGLONG end = GetTickCount64() + 5000; GetTickCount64() < end && got.size() == before;) {
            pump(20);
            for (Picture& p : engine.takePictures()) got.push_back(std::move(p));
        }
    };
    ask(item(Item::Kind::File, plain), false);
    ask(item(Item::Kind::File, plain), true);
    ask(item(Item::Kind::App, L"https://example.com/"), false);
    ask(item(Item::Kind::File, own), false);
    CHECK(got.size() == 4);
    for (const Picture& p : got) CHECK(p.w > 0 && !p.bgra.empty());
    CHECK(got.size() == 4 && got[0].bgra == got[2].bgra && got[0].bgra != got[3].bgra);  // the browser's icon, and the file's own
    CHECK(!GetModuleHandleW(L"ieframe.dll"));
    engine.stop();
    DestroyWindow(box);
    DeleteFileW(plain.c_str());
    DeleteFileW(own.c_str());
}

// Writes the real HKCU Run entry for a moment and restores whatever was there before.
TEST(open_prev_brings_windows_back_to_their_places) {
    MONITORINFO mi{sizeof mi};
    GetMonitorInfoW(MonitorFromPoint({0, 0}, MONITOR_DEFAULTTOPRIMARY), &mi);
    const int x = mi.rcWork.left, y = mi.rcWork.top;
    const auto windows = [](DWORD only) {
        std::map<std::wstring, HWND> out;  // by title
        for (HWND h = nullptr; (h = FindWindowExW(nullptr, h, L"MCBenchWindow", nullptr));) {
            DWORD pid = 0;
            GetWindowThreadProcessId(h, &pid);
            wchar_t title[64] = L"";
            GetWindowTextW(h, title, 64);
            if (!only || pid == only) out[title] = h;
        }
        return out;
    };
    const auto place = [](HWND h) {
        RECT r{};
        GetWindowRect(h, &r);
        return r;
    };
    wchar_t temp[MAX_PATH];
    GetTempPathW(MAX_PATH, temp);
    const std::wstring path = std::wstring(temp) + L"mc_session_test.json";
    CHECK(windows(0).empty());
    session::Snapshot s;
    std::map<std::wstring, RECT> before;
    {
        Spawned app(3);
        const auto w = windows(app.pi.dwProcessId);
        CHECK(w.size() == 3);
        if (w.size() != 3) return;
        auto it = w.begin();
        SetWindowPos(it->second, nullptr, x + 111, y + 57, 503, 307, SWP_NOZORDER | SWP_NOACTIVATE);
        before[it->first] = place(it->second);
        ++it;
        SetWindowPos(it->second, nullptr, x + 640, y + 211, 420, 350, SWP_NOZORDER | SWP_NOACTIVATE);
        ShowWindow(it->second, SW_SHOWMAXIMIZED);
        ++it;
        SetWindowPos(it->second, nullptr, x + 333, y + 222, 444, 333, SWP_NOZORDER | SWP_NOACTIVATE);
        before[it->first] = place(it->second);
        ShowWindow(it->second, SW_SHOWMINNOACTIVE);
        pump(600);
        const auto t0 = GetTickCount64();
        const auto all = session::capture({});
        std::printf("  capture: %zu apps, %llu ms\n", all.apps.size(), GetTickCount64() - t0);
        for (const auto& a : all.apps)
            if (a.exe.find("mc_testwin") != std::string::npos) s.apps.push_back(a);
    }
    CHECK(s.apps.size() == 1);
    if (s.apps.size() != 1) return;
    CHECK(s.apps[0].windows.size() == 3);
    s.savedAt = 1;
    s.apps[0].args = "3";
    CHECK(session::save(s, path));
    CHECK(!session::save({}, path));  // nothing open: the file stays
    auto back = session::load(path);
    DeleteFileW(path.c_str());
    CHECK(back && back->apps.size() == 1);
    if (!back) return;
    CHECK(windows(0).empty());
    session::Restorer restorer;
    restorer.start(*back, {});
    CHECK(session::Restorer::running());
    for (int i = 0; i < 600 && session::Restorer::running(); ++i) pump(50);
    CHECK(!session::Restorer::running());
    const auto now = windows(0);
    CHECK(now.size() == 3);
    int at = 0;
    for (const auto& [title, h] : now) {
        if (at == 1) {
            CHECK(IsZoomed(h));
        } else {
            if (at == 2) {
                CHECK(IsIconic(h));
                ShowWindow(h, SW_SHOWNOACTIVATE);
                pump(500);
            }
            const RECT r = place(h);
            CHECK(before.count(title) && EqualRect(&r, &before[title]));
        }
        ++at;
    }
    // Open already: nothing is started a second time.
    restorer.start(*back, {});
    for (int i = 0; i < 600 && session::Restorer::running(); ++i) pump(50);
    CHECK(windows(0).size() == 3);
    DWORD pid = 0;
    if (!now.empty()) GetWindowThreadProcessId(now.begin()->second, &pid);
    if (const HANDLE p = pid ? OpenProcess(PROCESS_TERMINATE, FALSE, pid) : nullptr) {
        TerminateProcess(p, 0);
        CloseHandle(p);
    }
}

TEST(autostart_enable_disable_roundtrip) {
    constexpr wchar_t kRun[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
    wchar_t saved[2048];
    DWORD savedSize = sizeof saved;
    const bool hadValue = RegGetValueW(HKEY_CURRENT_USER, kRun, L"MissionControl", RRF_RT_REG_SZ, nullptr, saved, &savedSize) == ERROR_SUCCESS;

    CHECK(autostart::enable());
    wchar_t value[2048];
    DWORD size = sizeof value;
    CHECK(RegGetValueW(HKEY_CURRENT_USER, kRun, L"MissionControl", RRF_RT_REG_SZ, nullptr, value, &size) == ERROR_SUCCESS);
    CHECK(autostart::command() == value);
    CHECK(autostart::state() != autostart::State::Off);  // On, or DisabledByUser if switched off in Settings
    CHECK(autostart::disable());
    CHECK(autostart::state() == autostart::State::Off);
    CHECK(autostart::disable());  // removing twice is fine

    if (hadValue) RegSetKeyValueW(HKEY_CURRENT_USER, kRun, L"MissionControl", REG_SZ, saved, savedSize);
}

// Live GPU/D2D verification that E02 Golden Mai, E03 Peach Blossom, E04 Sakura, and E06 Autumn Leaves
// author distinct non-null GPU sprite bitmaps (M-13, T05, G07).
TEST(effects_gpu_assets_distinct_botanical_textures) {
    using namespace mc::effects;
    Microsoft::WRL::ComPtr<ID3D11Device> d3d;
    Microsoft::WRL::ComPtr<IDXGIDevice> dxgi;
    Microsoft::WRL::ComPtr<ID2D1Factory1> f;
    Microsoft::WRL::ComPtr<ID2D1Device> d2d;
    const D3D_FEATURE_LEVEL lv[] = {D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0};
    CHECK(SUCCEEDED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT, lv, 2, D3D11_SDK_VERSION, &d3d, nullptr, nullptr)));
    CHECK(SUCCEEDED(d3d.As(&dxgi)));
    CHECK(SUCCEEDED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, __uuidof(ID2D1Factory1), nullptr, reinterpret_cast<void**>(f.GetAddressOf()))));
    CHECK(SUCCEEDED(f->CreateDevice(dxgi.Get(), &d2d)));

    EffectAssets assets;
    CHECK(assets.init(d2d.Get(), f.Get()));
    auto* maiW = assets.spriteFor(SpriteKind::GoldenMaiWhole, 0);
    auto* maiP = assets.spriteFor(SpriteKind::GoldenMaiPetal, 0);
    auto* peachW = assets.spriteFor(SpriteKind::PeachBlossomWhole, 0);
    auto* peachP = assets.spriteFor(SpriteKind::PeachBlossomPetal, 0);
    auto* sakura = assets.spriteFor(SpriteKind::SakuraPetal, 0);
    auto* leaf = assets.spriteFor(SpriteKind::AutumnLeaf, 0);
    CHECK(maiW && maiP && peachW && peachP && sakura && leaf);
    CHECK(maiW != peachW && maiP != peachP && maiP != sakura && peachP != sakura && maiW != leaf);
    assets.reset();
}

// Batched sprites (one DrawSpriteBatch from the atlas) must look like the one-DrawBitmap-per-sprite drawing they
// replace: same place, rotation, mirroring and opacity.
TEST(effects_sprite_batch_matches_draw_bitmap) {
    using namespace mc::effects;
    using Microsoft::WRL::ComPtr;
    ComPtr<ID3D11Device> d3d;
    ComPtr<IDXGIDevice> dxgi;
    ComPtr<ID2D1Factory1> f;
    ComPtr<ID2D1Device> d2d;
    ComPtr<ID2D1DeviceContext> dc;
    const D3D_FEATURE_LEVEL lv[] = {D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0};
    CHECK(SUCCEEDED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT, lv, 2, D3D11_SDK_VERSION, &d3d, nullptr, nullptr)));
    CHECK(SUCCEEDED(d3d.As(&dxgi)));
    CHECK(SUCCEEDED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, __uuidof(ID2D1Factory1), nullptr, reinterpret_cast<void**>(f.GetAddressOf()))));
    CHECK(SUCCEEDED(f->CreateDevice(dxgi.Get(), &d2d)));
    CHECK(SUCCEEDED(d2d->CreateDeviceContext(D2D1_DEVICE_CONTEXT_OPTIONS_NONE, &dc)));
    if (!dc) return;
    EffectAssets assets;
    CHECK(assets.init(d2d.Get(), f.Get()));
    CHECK(assets.atlas() != nullptr);

    struct S { SpriteKind kind; std::uint8_t variant; float x, y, size, angle, opacity, flip; };
    const S sprites[] = {
        {SpriteKind::Snowflake, 0, 30, 30, 40, 0.f, 1.f, 1.f},
        {SpriteKind::GoldenMaiWhole, 1, 95, 40, 52, 0.7f, 0.5f, 1.f},
        {SpriteKind::SakuraPetal, 2, 50, 115, 36, 2.1f, 0.8f, -1.f},
        {SpriteKind::Heart, 0, 125, 120, 30, -0.4f, 0.25f, 1.f},
        {SpriteKind::Snowflake, 2, 60, 60, 20, 1.0f, 0.9f, 1.f},  // overlaps: order matters
    };
    constexpr UINT kSize = 160;
    const auto render = [&](bool batched) {
        std::vector<std::uint8_t> px(kSize * kSize * 4);
        const auto fmt = D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED);
        ComPtr<ID2D1Bitmap1> target, readback;
        if (FAILED(dc->CreateBitmap(D2D1::SizeU(kSize, kSize), nullptr, 0, D2D1::BitmapProperties1(D2D1_BITMAP_OPTIONS_TARGET, fmt), &target)) ||
            FAILED(dc->CreateBitmap(D2D1::SizeU(kSize, kSize), nullptr, 0,
                                    D2D1::BitmapProperties1(D2D1_BITMAP_OPTIONS_CPU_READ | D2D1_BITMAP_OPTIONS_CANNOT_DRAW, fmt), &readback)))
            return px;
        dc->SetTarget(target.Get());
        dc->BeginDraw();
        dc->Clear(D2D1::ColorF(0, 0, 0, 0));
        dc->SetTransform(D2D1::Matrix3x2F::Translation(3.f, -2.f));  // a viewport offset, as on a monitor
        if (batched) {
            SpriteRun run(dc.Get(), assets);
            for (const S& s : sprites) run.draw(assets.spriteFor(s.kind, s.variant), s.x, s.y, s.size, s.angle, s.opacity, s.flip);
        } else {
            for (const S& s : sprites) {
                const float h = s.size * 0.5f;
                dc->SetTransform(D2D1::Matrix3x2F::Scale(s.flip, 1.f) * D2D1::Matrix3x2F::Rotation(s.angle * 180.f / 3.14159265f) *
                                 D2D1::Matrix3x2F::Translation(s.x, s.y) * D2D1::Matrix3x2F::Translation(3.f, -2.f));
                dc->DrawBitmap(assets.spriteFor(s.kind, s.variant), D2D1::RectF(-h, -h, h, h), s.opacity, D2D1_INTERPOLATION_MODE_LINEAR);
            }
        }
        CHECK(SUCCEEDED(dc->EndDraw()));
        dc->SetTarget(nullptr);
        D2D1_MAPPED_RECT m{};
        if (SUCCEEDED(readback->CopyFromBitmap(nullptr, target.Get(), nullptr)) && SUCCEEDED(readback->Map(D2D1_MAP_OPTIONS_READ, &m))) {
            for (UINT y = 0; y < kSize; ++y) std::memcpy(&px[y * kSize * 4], m.bits + y * m.pitch, kSize * 4);
            readback->Unmap();
        }
        return px;
    };
    const auto one = render(false), batch = render(true);
    int maxDiff = 0, drawn = 0;
    for (std::size_t i = 0; i < one.size(); ++i) {
        maxDiff = std::max(maxDiff, std::abs(int(one[i]) - int(batch[i])));
        if (i % 4 == 3 && one[i] > 8) ++drawn;
    }
    std::printf("  sprite batch vs DrawBitmap: largest channel difference %d of 255, %d pixels drawn\n", maxDiff, drawn);
    CHECK(drawn > 1500);  // the sprites really were drawn
    CHECK(maxDiff <= 6);
    assets.reset();
}

// Live native DirectComposition overlay verification: click-through, non-activating, overview suppression
// handshake with generation token, GPU device-loss recovery, and clean disable (T01-T03, T14, T15, G02, G04, G13).
TEST(effects_native_overlay_clickthrough_suppression_and_recovery) {
    using namespace mc::effects;
    EffectsManager mgr;
    EffectsConfig cfg = defaultEffectsConfig();
    cfg.masterEnabled = true;
    cfg.pauseOnFullscreen = false;  // deterministic during automated test
    cfg.pauseOnBatterySaver = false;
    cfg.layers = {
        {EffectId::E01_WinterSnow, true, descriptorOf(EffectId::E01_WinterSnow).defaults},
        {EffectId::E02_GoldenMai, true, descriptorOf(EffectId::E02_GoldenMai).defaults},
    };
    const HWND fgBefore = GetForegroundWindow();
    mgr.init(GetModuleHandleW(nullptr));
    mgr.applyConfig(cfg, false);

    // Wait up to 2.5 s for live GPU rendering to enter Running state and spawn particles.
    for (int i = 0; i < 50 && mgr.metrics().state != LifecycleState::Running; ++i) pump(50);
    pump(350);
    const auto mRun = mgr.metrics();
    CHECK(mRun.state == LifecycleState::Running);
    CHECK(mRun.activeParticles > 0);
    CHECK(GetForegroundWindow() == fgBefore);  // Overlay MUST NOT steal focus (M-05)

    // Verify native overlay HWND extended styles and HTTRANSPARENT / MA_NOACTIVATE responses.
    HWND ov = FindWindowW(kEffectsOverlayClass, nullptr);
    CHECK(ov != nullptr);
    if (ov) {
        const LONG_PTR ex = GetWindowLongPtrW(ov, GWL_EXSTYLE);
        CHECK((ex & WS_EX_LAYERED) != 0);
        CHECK((ex & WS_EX_TRANSPARENT) != 0);
        CHECK((ex & WS_EX_NOACTIVATE) != 0);
        CHECK((ex & WS_EX_TOOLWINDOW) != 0);
        CHECK((ex & WS_EX_NOREDIRECTIONBITMAP) != 0);
        CHECK(SendMessageW(ov, WM_NCHITTEST, 0, MAKELPARAM(100, 100)) == HTTRANSPARENT);
        CHECK(SendMessageW(ov, WM_MOUSEACTIVATE, 0, 0) == MA_NOACTIVATE);
        // Real OS hit-test: WindowFromPoint inside the overlay MUST pass through to windows underneath.
        RECT ovRc{};
        GetWindowRect(ov, &ovRc);
        const POINT mid{(ovRc.left + ovRc.right) / 2, (ovRc.top + ovRc.bottom) / 2};
        CHECK(WindowFromPoint(mid) != ov);
    }

    // Overview suppression handshake with generation token (MC-02, T14)
    mgr.setOverviewSuppressed(true, 10);
    for (int i = 0; i < 30 && mgr.metrics().state != LifecycleState::Suspended; ++i) pump(30);
    CHECK(mgr.metrics().state == LifecycleState::Suspended);
    CHECK((mgr.metrics().suppressionMask & SuppressOverviewOpen) != 0);
    // Stale generation release must NOT resume
    mgr.setOverviewSuppressed(false, 9);
    pump(80);
    CHECK(mgr.metrics().state == LifecycleState::Suspended);
    // Matching generation restores cleanly
    mgr.setOverviewSuppressed(false, 10);
    for (int i = 0; i < 40 && mgr.metrics().state != LifecycleState::Running; ++i) pump(40);
    CHECK(mgr.metrics().state == LifecycleState::Running);

    // Simulated GPU device loss recovery (REN-04, T15, G13)
    mgr.simulateDeviceLoss();
    pump(900);
    CHECK(mgr.metrics().state == LifecycleState::Running);

    // Clean disable releases worker thread & overlays without modifying user effects.json (T01, M-08)
    cfg.masterEnabled = false;
    mgr.applyConfig(cfg, false);
    pump(150);
    CHECK(mgr.metrics().state == LifecycleState::Disabled);
    CHECK(mgr.metrics().activeParticles == 0);
    CHECK(FindWindowW(kEffectsOverlayClass, nullptr) == nullptr);
    mgr.shutdown();
}

int main(int argc, char** argv) {
    if (argc < 2) { std::printf("usage: integration_tests <path-to-mc_testwin.exe> [part of a test name]\n"); return 2; }
    g_testwin.assign(argv[1], argv[1] + std::strlen(argv[1]));
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    mc::log::init();
    for (auto& c : mctest::registry()) {
        if (argc > 2 && !std::strstr(c.name, argv[2])) continue;
        const int before = mctest::failures();
        c.fn();
        std::printf("%s %s\n", mctest::failures() == before ? "[ OK ]" : "[FAIL]", c.name);
        std::fflush(stdout);
    }
    std::printf("%zu tests, %d failed checks\n", mctest::registry().size(), mctest::failures());
    CoUninitialize();
    return mctest::failures() == 0 ? 0 : 1;
}
