#include "app/app_switcher.h"

#include <dwmapi.h>
#include <shellscalingapi.h>
#include <windowsx.h>

#include <algorithm>
#include <cmath>
#include <map>
#include <mutex>
#include <string>
#include <thread>

#include "animation/animation.h"
#include "app/glass_panel.h"
#include "diagnostics/log.h"
#include "input/keyboard_hook.h"
#include "preview/thumbnail.h"
#include "rendering/frame_pacer.h"
#include "ui/switcher_layout.h"
#include "window/app_identity.h"

namespace mc {

namespace {

constexpr wchar_t kSwitcherClass[] = L"VeloraAppSwitcher";
constexpr UINT_PTR kTimerShow = 1, kTimerWatch = 2;
constexpr UINT kShowMs = 90;     // a quick Alt+Tab changes the app and shows nothing
constexpr UINT kWatchMs = 200;   // only while switching: is Alt still down, are the windows still there
constexpr UINT kMsgLooks = WM_APP + 1;  // names and icons are here
constexpr int kIconPx = 128;
constexpr anim::SpringParams kMove{900.0, 0.90, 1.0, 0.0}, kSize{620.0, 0.92, 1.0, 0.0}, kAppear{700.0, 0.88, 1.0, 0.0};

}  // namespace

struct AppSwitcher::Impl : GlassPanel {
    struct Look { std::wstring name; Pixels icon; };
    struct App {
        std::wstring key, id, exe;
        std::vector<WindowInfo> windows;
    };

    HINSTANCE inst = nullptr;
    HWND hwnd = nullptr, voice = nullptr;
    std::function<std::vector<WindowInfo>()> list;
    std::function<void()> join;
    HWINEVENTHOOK frontHook = nullptr;
    HWND lastFront = nullptr;  // the last window in front that was not Windows' switcher or ours
    HWND from = nullptr;      // in front when the switching began
    bool taking = false;      // from Windows' switcher
    HWND highest = nullptr;   // of the windows to choose from, those that are always on top left out
    bool focusDue = false;    // we are about to take the focus from it
    bool tookFocus = false;   // this time we did
    static inline Impl* self_ = nullptr;
    bool active = false;   // between Alt+Tab and the end of it
    bool shown = false, closing = false;
    std::vector<App> apps;
    ui::SwitcherPick pick;
    ui::SwitcherLayout layout;
    double wide = 0, tall = 0;  // the largest the panel becomes this time
    RECT work{};
    POINT mouseAt{};

    std::map<HWND, std::pair<DWORD, AppIdentity>> identities;  // with the process, since handles are used again
    std::map<std::wstring, Look> looks;
    std::map<std::wstring, ComPtr<ID2D1Bitmap1>> icons;
    std::thread loader;
    std::mutex mutex;
    std::map<std::wstring, Look> loaded;  // under `mutex`, on its way from the loader
    bool loading = false;

    std::vector<Thumbnail> thumbs;  // of the chosen app
    int thumbsOf = -1;
    ComPtr<IDWriteTextFormat> fName, fTitle;
    wuc::SpriteVisual iconRow{nullptr}, info{nullptr};
    wuc::ShapeVisual marks{nullptr};
    wuc::CompositionRoundedRectangleGeometry markShape{nullptr}, ringShape{nullptr};
    wuc::CompositionSpriteShape mark{nullptr}, ring{nullptr};
    wuc::CompositionDrawingSurface iconSurface{nullptr}, infoSurface{nullptr};
    anim::AnimatedValue width, height, appear, markX, reveal, ringX, ringW;

    // ---------- setup ----------
    bool create() {
        WNDCLASSEXW wc{sizeof wc};
        wc.lpfnWndProc = &Impl::wndProc;
        wc.hInstance = inst;
        wc.lpszClassName = kSwitcherClass;
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        RegisterClassExW(&wc);
        hwnd = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_NOREDIRECTIONBITMAP, kSwitcherClass, L"App switcher", WS_POPUP,
                               0, 0, 10, 10, nullptr, nullptr, inst, this);
        if (!hwnd) { log::lastError("switcher: window"); return false; }
        voice = CreateWindowExW(0, L"STATIC", L"", WS_CHILD | WS_VISIBLE, 0, 0, 1, 1, hwnd, nullptr, inst, nullptr);
        makeLiveRegion(voice);
        const BOOL yes = TRUE;
        DwmSetWindowAttribute(hwnd, DWMWA_TRANSITIONS_FORCEDISABLED, &yes, sizeof yes);
        try {
            build();
        } catch (const winrt::hresult_error& e) {
            log::write("ERROR switcher: composition 0x%08lX", static_cast<unsigned long>(e.code()));
            return false;
        }
        collect();  // the icons of what is open now
        apps.clear();
        self_ = this;
        lastFront = GetForegroundWindow();
        frontHook = SetWinEventHook(EVENT_SYSTEM_FOREGROUND, EVENT_SYSTEM_FOREGROUND, nullptr,
            [](HWINEVENTHOOK, DWORD, HWND h, LONG, LONG, DWORD, DWORD) { if (self_) self_->onFront(h); }, 0, 0, WINEVENT_OUTOFCONTEXT);
        if (!frontHook) log::lastError("switcher: foreground hook");
        return true;
    }

    void destroy() {
        if (frontHook) UnhookWinEvent(frontHook);
        frontHook = nullptr;
        if (self_ == this) self_ = nullptr;
        end();
        if (loader.joinable()) loader.join();
        drop();
        if (hwnd) DestroyWindow(hwnd);
        hwnd = voice = nullptr;
    }

    void build() {
        buildGlass(hwnd);
        iconRow = compositor.CreateSpriteVisual();
        info = compositor.CreateSpriteVisual();
        marks = compositor.CreateShapeVisual();
        markShape = compositor.CreateRoundedRectangleGeometry();
        ringShape = compositor.CreateRoundedRectangleGeometry();
        mark = compositor.CreateSpriteShape(markShape);
        ring = compositor.CreateSpriteShape(ringShape);
        marks.Shapes().Append(mark);
        marks.Shapes().Append(ring);
        for (const auto& v : std::initializer_list<wuc::Visual>{marks, info, iconRow}) panel.Children().InsertBelow(v, frame);
    }

    void drop() {
        thumbs.clear();
        thumbsOf = -1;
        icons.clear();
        iconSurface = infoSurface = nullptr;
        mark = ring = nullptr;
        markShape = ringShape = nullptr;
        marks = nullptr;
        iconRow = info = nullptr;
        dropGlass();
    }

    // The GPU was reset or taken away: everything is made anew the next time. The choice goes on, only unseen.
    void fail(const winrt::hresult_error& e) {
        log::write("ERROR switcher: 0x%08lX, hiding it", static_cast<unsigned long>(e.code()));
        drop();
        shown = closing = false;
        ShowWindow(hwnd, SW_HIDE);
    }

    // ---------- what there is to choose from ----------
    const AppIdentity& identity(HWND h) {
        DWORD pid = 0;
        // The frame of a UWP app belongs to ApplicationFrameHost.exe, the same for all of them; the app is the process of its CoreWindow.
        const HWND core = FindWindowExW(h, nullptr, L"Windows.UI.Core.CoreWindow", nullptr);
        GetWindowThreadProcessId(core ? core : h, &pid);
        auto& [known, a] = identities[h];
        if (known != pid || a.exe.empty()) {
            a = identifyWindow(h);
            if (core && a.id.find(L'!') == std::wstring::npos) a = identifyWindow(core);
            known = pid;
        }
        return a;
    }

    void collect() {
        apps.clear();
        const auto windows = list();
        const auto top = std::find_if(windows.begin(), windows.end(), [](const WindowInfo& w) { return !(GetWindowLongPtrW(w.hwnd, GWL_EXSTYLE) & WS_EX_TOPMOST); });
        highest = top == windows.end() ? nullptr : top->hwnd;
        std::erase_if(identities, [&](const auto& i) { return std::none_of(windows.begin(), windows.end(), [&](const WindowInfo& w) { return w.hwnd == i.first; }); });
        for (const auto& w : windows) {
            const AppIdentity& a = identity(w.hwnd);
            std::wstring key = a.id.empty() ? a.exe : a.id;
            if (key.empty()) key = L"window " + std::to_wstring(reinterpret_cast<std::uintptr_t>(w.hwnd));
            else CharLowerBuffW(key.data(), DWORD(key.size()));
            auto it = std::find_if(apps.begin(), apps.end(), [&](const App& o) { return o.key == key; });
            if (it == apps.end()) it = apps.insert(apps.end(), {std::move(key), a.id, a.exe, {}});
            it->windows.push_back(w);
        }
        loadLooks();
    }

    void loadLooks() {
        if (loading) return;
        std::vector<App> missing;
        for (const App& a : apps)
            if (!looks.contains(a.key)) missing.push_back({a.key, a.id, a.exe, {}});
        if (missing.empty()) return;
        if (loader.joinable()) loader.join();  // it has posted its last message
        loading = true;
        loader = std::thread([this, missing = std::move(missing), w = hwnd] {
            const HRESULT com = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
            std::map<std::wstring, Look> out;
            for (const App& a : missing) out[a.key] = {appName(a.id, a.exe), appIcon(a.id, a.exe, kIconPx)};
            { std::lock_guard l(mutex); loaded = std::move(out); }
            if (SUCCEEDED(com)) CoUninitialize();
            PostMessageW(w, kMsgLooks, 0, 0);
        });
    }

    void onLooks() {
        loading = false;
        { std::lock_guard l(mutex); looks.merge(loaded); loaded.clear(); }
        if (!shown || closing) return;
        loadLooks();  // an app that opened meanwhile
        guarded([&] { drawIcons(); drawInfo(); });
    }

    std::wstring nameOf(const App& a) const {
        if (const auto it = looks.find(a.key); it != looks.end() && !it->second.name.empty()) return it->second.name;
        return a.windows.empty() ? L"" : a.windows[0].title;
    }

    // ---------- instead of Windows' own ----------
    // Alt+Tab in front of an elevated window: the hook does not see it and Explorer starts its switcher. Its window comes to the
    // front some 50 ms before anything is drawn. If these class names ever change, Windows' switcher simply stays.
    void onFront(HWND h) {
        if (h == hwnd) {
            if (focusDue) takeOver();
            return;
        }
        wchar_t name[64]{};
        GetClassNameW(h, name, int(std::size(name)));
        const std::wstring_view cls = name;
        if (cls != L"ForegroundStaging" && cls != L"XamlExplorerHostIslandWindow") {
            lastFront = h;
            return;
        }
        const auto down = [](int vk) { return GetAsyncKeyState(vk) < 0; };
        if (taking || (active && !tookFocus) || !KeyboardHook::takesAltTab() || !down(VK_MENU) || down(VK_LWIN) || down(VK_RWIN)) return;
        if (!focusDue && down(VK_CONTROL)) return;  // Ctrl+Alt+Tab is Windows' own; later on it is the Ctrl of our chord
        focusDue = true;
        // Windows mostly says no, and yes once our chord has come through. The chord's WM_HOTKEY can get lost here, so our own
        // window coming to the front counts as well.
        if (!takeFocus()) KeyboardHook::sendBridge(KeyboardHook::kFocusKey);
    }

    bool takeFocus() {
        if (!focusDue || (GetForegroundWindow() != hwnd && !SetForegroundWindow(hwnd))) return false;
        takeOver();
        return true;
    }

    void takeOver() {
        focusDue = false;
        if (active || taking) return;  // Explorer had taken the focus back
        taking = true;                 // collect() lets messages in
        begin(GetAsyncKeyState(VK_SHIFT) < 0, nullptr);
        taking = false;
        tookFocus = true;
        if (!active) { end(); return; }  // nothing to choose from
        if (GetForegroundWindow() != hwnd) SetForegroundWindow(hwnd);
        join();
        SetTimer(hwnd, kTimerWatch, 40, nullptr);  // Alt may be up already; Windows' answer is not to be trusted in this very moment
    }

    // The window that was in front before Explorer's. Its event does not always come, so the order on screen decides, except for
    // a window that is always on top.
    HWND frontBefore() const {
        const bool onTop = IsWindowVisible(lastFront) && !IsIconic(lastFront) && GetWindowLongPtrW(lastFront, GWL_EXSTYLE) & WS_EX_TOPMOST;
        return onTop || !highest ? lastFront : highest;
    }

    // ---------- keys ----------
    void key(WinTabDetector::Action a) {
        using A = WinTabDetector::Action;
        const bool next = a == A::SwitchNext, prev = a == A::SwitchPrev;
        if (!active) {
            if (next || prev) begin(prev, GetForegroundWindow());
            return;
        }
        switch (a) {
        case A::SwitchNext: case A::SwitchPrev: pick.tab(prev); break;
        case A::SwitchLeft: pick.side(-1); break;
        case A::SwitchRight: pick.side(1); break;
        case A::SwitchDown: pick.down(); break;
        case A::SwitchUp: pick.up(); break;
        case A::SwitchClose: if (const HWND h = chosen()) PostMessageW(h, WM_CLOSE, 0, 0); return;  // watch() takes it out once it is gone
        case A::SwitchQuit:
            if (!pick.empty()) for (const auto& w : apps[std::size_t(pick.app)].windows) PostMessageW(w.hwnd, WM_CLOSE, 0, 0);
            return;
        case A::SwitchCancel: end(); return;
        default: return;
        }
        if (!shown) show();  // a second key: the user is choosing
        else changed();
    }

    HWND chosen() const {
        if (pick.empty()) return nullptr;
        return apps[std::size_t(pick.app)].windows[std::size_t(pick.window)].hwnd;
    }

    void begin(bool reverse, HWND fg) {
        if (shown) hidden();  // still fading out
        focusDue = tookFocus = false;
        collect();
        if (!fg) fg = frontBefore();
        from = fg;
        if (apps.empty()) return;
        // The app in front goes first: windows that are always on top are above it, but were not used last.
        bool front = false;
        for (std::size_t i = 0; i < apps.size() && !front; ++i)
            for (std::size_t k = 0; k < apps[i].windows.size() && !front; ++k)
                if (apps[i].windows[k].hwnd == fg) {
                    front = true;
                    std::rotate(apps[i].windows.begin(), apps[i].windows.begin() + std::ptrdiff_t(k), apps[i].windows.begin() + std::ptrdiff_t(k) + 1);
                    std::rotate(apps.begin(), apps.begin() + std::ptrdiff_t(i), apps.begin() + std::ptrdiff_t(i) + 1);
                }
        std::vector<int> counts;
        for (const App& a : apps) counts.push_back(int(a.windows.size()));
        pick.begin(std::move(counts), front, reverse);
        active = true;
        SetTimer(hwnd, kTimerShow, kShowMs, nullptr);
        SetTimer(hwnd, kTimerWatch, kWatchMs, nullptr);
    }

    void commit() {
        if (!active) return;
        const HWND h = chosen();
        end(false);
        const KeyboardHook::Quiet quiet;
        if (h && h != GetForegroundWindow()) WindowManager::activate(h);
    }

    void end(bool back = true) {
        active = false;
        if (back && from && GetForegroundWindow() == hwnd) {
            const KeyboardHook::Quiet quiet;
            WindowManager::activate(from);
        }
        KillTimer(hwnd, kTimerShow);
        KillTimer(hwnd, kTimerWatch);
        if (!shown || closing) return;
        closing = true;
        if (reduced()) appear.jump(0);
        else appear.easeTo(0, now(), 0.09, anim::easing::easeOut);
        step();
    }

    // Nobody tells us when Alt goes up in front of an elevated window, or when a window closes.
    void watch() {
        SetTimer(hwnd, kTimerWatch, kWatchMs, nullptr);
        if (GetAsyncKeyState(VK_MENU) >= 0) {
            if (GetForegroundWindow()) commit();
            else end();  // the lock screen
            return;
        }
        bool gone = false;
        for (std::size_t i = apps.size(); i-- > 0;)
            for (std::size_t k = apps[i].windows.size(); k-- > 0;)
                if (!IsWindow(apps[i].windows[k].hwnd)) {
                    apps[i].windows.erase(apps[i].windows.begin() + std::ptrdiff_t(k));
                    if (apps[i].windows.empty()) apps.erase(apps.begin() + std::ptrdiff_t(i));
                    pick.remove(int(i), int(k));
                    gone = true;
                    if (i >= apps.size() || apps[i].windows.empty()) break;
                }
        if (apps.empty()) { end(); return; }
        if (!gone || !shown) return;
        thumbs.clear();
        thumbsOf = -1;
        guarded([&] { drawIcons(); });
        changed();
    }

    // ---------- the picture ----------
    template <class F> void guarded(F f) {
        if (!compositor) return;
        try { f(); } catch (const winrt::hresult_error& e) { fail(e); }
    }

    std::vector<double> aspects(int app) const {
        std::vector<double> a;
        for (const auto& w : apps[std::size_t(app)].windows) a.push_back(w.bounds.h > 0 ? w.bounds.w / w.bounds.h : 1.6);
        return a;
    }
    double widest() const { return double(work.right - work.left) - 2 * px(40); }

    void show() {
        KillTimer(hwnd, kTimerShow);
        if (!active || shown) return;
        const HWND fg = from;
        GetCursorPos(&mouseAt);
        const HMONITOR mon = fg && fg != GetShellWindow() ? MonitorFromWindow(fg, MONITOR_DEFAULTTOPRIMARY) : MonitorFromPoint(mouseAt, MONITOR_DEFAULTTOPRIMARY);
        MONITORINFO mi{sizeof mi};
        GetMonitorInfoW(mon, &mi);
        work = mi.rcWork;
        UINT dx = 96, dy = 96;
        GetDpiForMonitor(mon, MDT_EFFECTIVE_DPI, &dx, &dy);
        scale = double(dx) / 96.0;
        try {
            if (!compositor) build();
            if (prepareGlass(hwnd)) {
                const auto font = [&](ComPtr<IDWriteTextFormat>& f, double size, DWRITE_FONT_WEIGHT weight) {
                    f.Reset();
                    winrt::check_hresult(dwrite->CreateTextFormat(L"Segoe UI Variable Text", nullptr, weight, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, float(size * scale), L"", &f));
                    f->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
                    f->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
                    f->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
                };
                font(fName, 14, DWRITE_FONT_WEIGHT_SEMI_BOLD);
                font(fTitle, 12, DWRITE_FONT_WEIGHT_REGULAR);
            }
            mark.FillBrush(compositor.CreateColorBrush(toUi(colors.selection)));
            ring.FillBrush(compositor.CreateColorBrush(toUi(colors.selection)));
            double w = 0, h = 0;
            for (int i = 0; i < int(apps.size()); ++i) {
                const auto l = ui::layoutSwitcher(int(apps.size()), aspects(i), widest(), scale);
                w = std::max(w, l.w);
                h = std::max(h, l.h);
            }
            if (!iconSurface || w != wide || h != tall) {
                wide = w;
                tall = h;
                iconSurface = makeSurface(wide, px(120));
                infoSurface = makeSurface(wide, tall);
                iconRow.Brush(compositor.CreateSurfaceBrush(iconSurface));
                info.Brush(compositor.CreateSurfaceBrush(infoSurface));
                iconRow.Size({float(wide), float(px(120))});
                info.Size({float(wide), float(tall)});
            }
            shown = true;
            closing = false;
            layout = {};
            const int m = int(px(kGlassMargin)), ww = int(wide) + 2 * m, hh = int(tall) + 2 * m;
            const int left = work.left + (work.right - work.left - ww) / 2, top = work.top + (work.bottom - work.top - hh) / 2;
            SetWindowPos(hwnd, HWND_TOPMOST, left, top, ww, hh, SWP_NOACTIVATE);
            relayout(true);
            drawIcons();
            drawInfo();
        } catch (const winrt::hresult_error& e) {
            fail(e);
            return;
        }
        appear.jump(reduced() ? 1 : 0);
        if (!reduced()) appear.springTo(1, now(), kAppear, 0.001);
        thumbs.clear();
        thumbsOf = -1;
        updateThumbs();
        step();
        ShowWindow(hwnd, SW_SHOWNOACTIVATE);
        speak();
    }

    void hidden() {
        ShowWindow(hwnd, SW_HIDE);
        shown = closing = false;
        thumbs.clear();
        thumbsOf = -1;
        apps.clear();
    }

    void changed() {
        if (!shown || closing || !compositor) return;
        guarded([&] { relayout(false); drawInfo(); });
        if (!shown) return;
        updateThumbs();
        step();
        speak();
    }

    void relayout(bool jump) {
        layout = ui::layoutSwitcher(int(apps.size()), aspects(pick.app), widest(), scale);
        const double t = now();
        const auto go = [&](anim::AnimatedValue& v, double to, const anim::SpringParams& p) {
            if (jump || reduced()) v.jump(to);
            else if (v.target() != to) v.springTo(to, t, p, 0.2);
        };
        go(width, layout.w, kSize);
        go(height, layout.h, kSize);
        if (pick.app < int(layout.cells.size())) go(markX, layout.cells[std::size_t(pick.app)].x, kMove);
        const bool ringed = pick.inWindows && pick.window < int(layout.tiles.size());
        if (ringed) {
            const Rect& r = layout.tiles[std::size_t(pick.window)];
            jump = jump || ringShape.Size().y == 0.f;  // it was not there
            go(ringX, r.x, kMove);
            go(ringW, r.w, kMove);
            ringShape.Size({float(r.w), float(r.h)});
        } else {
            ringShape.Size({0.f, 0.f});
        }
    }

    ID2D1Bitmap1* icon(const App& a) {
        auto& bmp = icons[a.key];
        const auto it = looks.find(a.key);
        if (!bmp && it != looks.end() && !it->second.icon.bgra.empty()) {
            const Pixels& p = it->second.icon;
            ComPtr<ID2D1DeviceContext> dc;
            const auto props = D2D1::BitmapProperties1(D2D1_BITMAP_OPTIONS_NONE, D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));
            if (SUCCEEDED(d2d->CreateDeviceContext(D2D1_DEVICE_CONTEXT_OPTIONS_NONE, &dc)))
                dc->CreateBitmap({UINT32(p.w), UINT32(p.h)}, p.bgra.data(), UINT32(p.w) * 4, &props, &bmp);
        }
        return bmp.Get();
    }

    void drawIcons() {
        const auto l = ui::layoutSwitcher(int(apps.size()), {}, widest(), scale);
        draw(iconSurface, [&](ID2D1DeviceContext* dc, ID2D1SolidColorBrush* b) {
            for (std::size_t i = 0; i < l.icons.size(); ++i) {
                Rect r = l.icons[i];
                r.x += wide / 2;
                if (ID2D1Bitmap1* bmp = icon(apps[i])) {
                    dc->DrawBitmap(bmp, toRc(r), 1.f, D2D1_INTERPOLATION_MODE_HIGH_QUALITY_CUBIC);
                    continue;
                }
                b->SetColor(colors.card);  // not here yet
                dc->FillRoundedRectangle(toRr(r, px(14)), b);
            }
        });
    }

    void say(ID2D1DeviceContext* dc, ID2D1SolidColorBrush* b, const std::wstring& s, IDWriteTextFormat* f, const Rect& r, const D2D1_COLOR_F& c) const {
        ComPtr<IDWriteTextLayout> l;
        if (s.empty() || r.empty() || FAILED(dwrite->CreateTextLayout(s.c_str(), UINT32(s.size()), f, float(r.w), float(r.h), &l))) return;
        ComPtr<IDWriteInlineObject> dots;
        dwrite->CreateEllipsisTrimmingSign(l.Get(), &dots);
        const DWRITE_TRIMMING trim{DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0};
        l->SetTrimming(&trim, dots.Get());
        b->SetColor(c);
        dc->DrawTextLayout({float(r.x), float(r.y)}, l.Get(), b, D2D1_DRAW_TEXT_OPTIONS_ENABLE_COLOR_FONT | D2D1_DRAW_TEXT_OPTIONS_CLIP);
    }

    // The name, the dots and what is around the pictures.
    void drawInfo() {
        const App& a = apps[std::size_t(pick.app)];
        const auto at = [&](Rect r) { r.x += wide / 2; return r; };
        const std::wstring name = nameOf(a);
        ComPtr<IDWriteTextLayout> line;
        DWRITE_TEXT_METRICS m{};
        if (SUCCEEDED(dwrite->CreateTextLayout(name.c_str(), UINT32(name.size()), fName.Get(), float(wide), float(layout.name.h), &line))) line->GetMetrics(&m);
        const double nameW = m.width + px(2);
        draw(infoSurface, [&](ID2D1DeviceContext* dc, ID2D1SolidColorBrush* b) {
            for (std::size_t i = 0; i < layout.cells.size(); ++i) {
                const int n = std::min(5, int(apps[i].windows.size()));
                if (n < 2) continue;
                b->SetColor(int(i) == pick.app ? colors.text : colors.dim);
                const double gap = px(7), x0 = wide / 2 + layout.cells[i].cx() - (n - 1) * gap / 2;
                for (int k = 0; k < n; ++k) dc->FillEllipse({{float(x0 + k * gap), float(layout.dotsY)}, float(2 * scale), float(2 * scale)}, b);
            }
            if (pick.app < int(layout.cells.size())) say(dc, b, name, fName.Get(), at(ui::switcherName(layout.name, layout.cells[std::size_t(pick.app)].cx(), nameW)), colors.text);
            for (std::size_t i = 0; i < layout.tiles.size() && i < a.windows.size(); ++i) {
                b->SetColor(colors.card);  // seen while the picture fades in, or when there is none
                dc->FillRectangle(toRc(at(layout.shots[i])), b);
                const bool on = pick.inWindows && int(i) == pick.window;
                say(dc, b, a.windows[i].title, fTitle.Get(), at(layout.titles[i]), on ? colors.selectionText : colors.text);
            }
        });
    }

    void updateThumbs() {
        if (thumbsOf == pick.app) return;
        thumbsOf = pick.app;
        thumbs.clear();
        const App& a = apps[std::size_t(pick.app)];
        for (std::size_t i = 0; i < layout.tiles.size() && i < a.windows.size(); ++i) {
            Thumbnail t;
            t.create(hwnd, a.windows[i].hwnd, a.windows[i].sourceInWindow);
            thumbs.push_back(std::move(t));
        }
        if (thumbs.empty()) return;
        // DWM draws them above everything of ours, unclipped: they come when the panel has grown to its size.
        reveal.jump(reduced() ? 1 : 0);
        if (!reduced()) reveal.easeTo(1, now(), 0.12, anim::easing::easeOut, 0.13);
    }

    void placeThumbs(double alpha) {
        const double m = px(kGlassMargin), t = now(), a = alpha * reveal.value(t);
        for (std::size_t i = 0; i < thumbs.size() && i < layout.shots.size(); ++i) {
            if (!thumbs[i]) continue;
            Rect r = layout.shots[i];
            const Rect& b = apps[std::size_t(pick.app)].windows[i].bounds;
            if (!b.empty()) {  // whole, in the middle
                const double s = std::min(r.w / b.w, r.h / b.h);
                r = {r.cx() - b.w * s / 2, r.cy() - b.h * s / 2, b.w * s, b.h * s};
            }
            r.x += m + wide / 2;
            r.y += m;
            thumbs[i].update(r, a);
        }
    }

    void step() {
        if (!shown || !stage) return;
        const double t = now(), w = std::round(width.value(t) / 2) * 2, h = std::round(height.value(t)), a = std::clamp(appear.value(t), 0.0, 1.0);
        const double m = px(kGlassMargin), left = (wide - w) / 2;
        placeGlass(m + left, m, w, h, a, appear.value(t));
        iconRow.Offset({float(-left), 0.f, 0.f});
        info.Offset({float(-left), 0.f, 0.f});
        marks.Size({float(w), float(h)});
        if (!layout.cells.empty()) {
            const Rect& c = layout.cells[0];
            markShape.Size({float(c.w), float(c.h)});
            markShape.CornerRadius({float(px(18)), float(px(18))});
            markShape.Offset({float(w / 2 + markX.value(t)), float(c.y)});
        }
        if (!layout.tiles.empty()) {
            ringShape.CornerRadius({float(px(12)), float(px(12))});
            ringShape.Size({ringShape.Size().y > 0.f ? float(ringW.value(t)) : 0.f, ringShape.Size().y});
            ringShape.Offset({float(w / 2 + ringX.value(t)), float(layout.tiles[0].y)});
        }
        placeThumbs(a);
        bool rest = true;
        for (const auto* v : {&width, &height, &appear, &markX, &ringX, &ringW}) rest = rest && v->settled(t);
        rest = rest && (thumbs.empty() || reveal.settled(t));
        if (!rest) frame_pacer::request(hwnd);
        else if (closing) hidden();
    }

    void speak() const {
        if (pick.empty()) return;
        const App& a = apps[std::size_t(pick.app)];
        SetWindowTextW(voice, pick.inWindows ? a.windows[std::size_t(pick.window)].title.c_str() : nameOf(a).c_str());
        NotifyWinEvent(EVENT_OBJECT_LIVEREGIONCHANGED, voice, OBJID_CLIENT, CHILDID_SELF);
    }

    // ---------- mouse ----------
    void mouse(UINT msg, LPARAM lp) {
        POINT p{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)}, screen{};
        GetCursorPos(&screen);
        if (msg == WM_MOUSEMOVE && screen.x == mouseAt.x && screen.y == mouseAt.y) return;  // the panel came up under it
        mouseAt = screen;
        const double x = p.x - px(kGlassMargin) - wide / 2, y = p.y - px(kGlassMargin);
        const auto hit = [&](const std::vector<Rect>& all) {
            const auto it = std::find_if(all.begin(), all.end(), [&](const Rect& r) { return r.contains(x, y); });
            return it == all.end() ? -1 : int(it - all.begin());
        };
        const int app = hit(layout.cells), window = hit(layout.tiles);
        if (app >= 0 && (app != pick.app || pick.inWindows)) {
            pick.app = app;
            pick.up();
            changed();
        } else if (window >= 0 && (!pick.inWindows || window != pick.window)) {
            pick.inWindows = true;
            pick.window = window;
            changed();
        }
        if (msg != WM_LBUTTONUP) return;
        if (app >= 0 || window >= 0) commit();
        else if (std::abs(x) > layout.w / 2 || y < 0 || y > layout.h) end();
    }

    static LRESULT CALLBACK wndProc(HWND w, UINT msg, WPARAM wp, LPARAM lp) {
        if (msg == WM_NCCREATE) SetWindowLongPtrW(w, GWLP_USERDATA, LONG_PTR(reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams));
        auto* self = reinterpret_cast<Impl*>(GetWindowLongPtrW(w, GWLP_USERDATA));
        return self && self->hwnd == w ? self->onMessage(msg, wp, lp) : DefWindowProcW(w, msg, wp, lp);
    }

    LRESULT onMessage(UINT msg, WPARAM wp, LPARAM lp) {
        switch (msg) {
        case frame_pacer::kMsgFrame: guarded([&] { step(); }); return 0;
        case kMsgLooks: onLooks(); return 0;
        case WM_TIMER:
            if (wp == kTimerShow) show();
            else if (wp == kTimerWatch) watch();
            return 0;
        case WM_MOUSEACTIVATE: return MA_NOACTIVATE;
        case WM_MOUSEMOVE: case WM_LBUTTONUP:
            if (active && shown && !closing) mouse(msg, lp);
            return 0;
        case WM_DISPLAYCHANGE: end(); return 0;
        }
        return DefWindowProcW(hwnd, msg, wp, lp);
    }
};

AppSwitcher::AppSwitcher() = default;
AppSwitcher::~AppSwitcher() { if (impl_) impl_->destroy(); }

void AppSwitcher::configure(HINSTANCE inst, bool on, std::function<std::vector<WindowInfo>()> windows, std::function<void()> join) {
    if (!on) {
        if (impl_) impl_->destroy();
        impl_.reset();
        return;
    }
    if (impl_) return;
    impl_ = std::make_unique<Impl>();
    impl_->inst = inst;
    impl_->list = std::move(windows);
    impl_->join = std::move(join);
    if (impl_->create()) return;
    impl_->destroy();
    impl_.reset();
}

void AppSwitcher::key(WinTabDetector::Action a) { if (impl_) impl_->key(a); }
void AppSwitcher::commit() { if (impl_) impl_->commit(); }
void AppSwitcher::takeFocus() { if (impl_) impl_->takeFocus(); }

}  // namespace mc
