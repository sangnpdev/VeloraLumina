#include "app/search_panel.h"

#include <DispatcherQueue.h>
#include <commctrl.h>
#include <d2d1_1.h>
#include <d2d1effects.h>
#include <d3d11.h>
#include <dwmapi.h>
#include <dwrite.h>
#include <initguid.h>
#include <knownfolders.h>
#include <oleacc.h>
#include <shellapi.h>
#include <shellscalingapi.h>
#include <shlobj.h>
#include <shlwapi.h>
#include <uiautomation.h>
#include <windows.graphics.effects.interop.h>
#include <windows.ui.composition.interop.h>
#include <windowsx.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Foundation.Numerics.h>
#include <winrt/Windows.Graphics.DirectX.h>
#include <winrt/Windows.Graphics.Effects.h>
#include <winrt/Windows.System.h>
#include <winrt/Windows.UI.Composition.Desktop.h>
#include <winrt/Windows.UI.Composition.h>
#include <winrt/Windows.UI.h>
#include <wrl/client.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <map>
#include <set>
#include <string>
#include <thread>
#include <vector>

#include "animation/animation.h"
#include "core/windows_build.h"
#include "diagnostics/log.h"
#include "rendering/frame_pacer.h"
#include "search/search_engine.h"
#include "ui/search_layout.h"

namespace mc {

using Microsoft::WRL::ComPtr;
using search::Item;
using search::SearchEngine;
namespace wuc = winrt::Windows::UI::Composition;
namespace abi = ABI::Windows::UI::Composition;
namespace wfn = winrt::Windows::Foundation::Numerics;
namespace wge = winrt::Windows::Graphics::Effects;
namespace awge = ABI::Windows::Graphics::Effects;

namespace {

constexpr wchar_t kPanelClass[] = L"VeloraSearchPanel";
constexpr UINT_PTR kTimerCaret = 1, kTimerPreview = 2, kTimerWeather = 3;
constexpr UINT kPreviewMs = 90;    // the selection rests: arrow keys held down load no thumbnails
constexpr UINT kWeatherMs = 450;   // typing stopped: no request per letter
constexpr double kMargin = 64;     // around the panel, for its shadow
constexpr double kRadius = 24;
constexpr anim::SpringParams kSize{520.0, 0.92, 1.0, 0.0}, kAppear{620.0, 0.86, 1.0, 0.0};

constexpr UINT kMsgElevated = WM_APP + 70;  // Windows' question about administrator rights was answered

enum class How { Open, Reveal, Admin };
enum MenuId { kMenuOpen = 1, kMenuAdmin, kMenuReveal, kMenuCopyPath, kMenuEverything, kMenuForget };

struct Colors {
    D2D1_COLOR_F text, dim, line, selection, selectionText, strong, strongText, card, tint, border;
};

D2D1_COLOR_F rgba(int r, int g, int b, float a) { return {float(r) / 255.f, float(g) / 255.f, float(b) / 255.f, a}; }
D2D1_COLOR_F sys(int index) { const COLORREF c = GetSysColor(index); return rgba(GetRValue(c), GetGValue(c), GetBValue(c), 1.f); }

DWORD personalize(const wchar_t* name) {
    DWORD v = 1, size = sizeof v;
    RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize", name, RRF_RT_REG_DWORD, nullptr, &v, &size);
    return v;
}

bool highContrast() {
    HIGHCONTRASTW hc{sizeof hc};
    return SystemParametersInfoW(SPI_GETHIGHCONTRAST, sizeof hc, &hc, 0) && (hc.dwFlags & HCF_HIGHCONTRASTON);
}

Colors makeColors(bool light) {
    if (highContrast()) {
        const auto text = sys(COLOR_WINDOWTEXT), back = sys(COLOR_WINDOW), hot = sys(COLOR_HIGHLIGHT), hotText = sys(COLOR_HIGHLIGHTTEXT);
        return {text, text, text, hot, hotText, hot, hotText, back, back, text};
    }
    // #87CEFA is a light colour: white on it is unreadable (1.7:1), so its text is dark in both themes.
    const auto accent = rgba(135, 206, 250, 1), onAccent = rgba(12, 14, 24, 1);
    if (light)
        return {rgba(18, 19, 28, 1), rgba(30, 34, 62, .80f), rgba(60, 64, 110, .16f), rgba(135, 206, 250, .85f), rgba(12, 14, 24, 1), accent,
                onAccent, rgba(255, 255, 255, .34f), rgba(232, 238, 251, 1), rgba(255, 255, 255, .78f)};
    return {rgba(255, 255, 255, 1), rgba(255, 255, 255, .68f), rgba(255, 255, 255, .17f), rgba(255, 255, 255, .19f), rgba(255, 255, 255, 1), accent,
            onAccent, rgba(255, 255, 255, .11f), rgba(30, 30, 46, 1), rgba(255, 255, 255, .30f)};
}

// The color of the glass: what is behind it, more saturated, times `gain`, plus a color. A plain tint on top would gray it.
struct GlassTone { float saturation, gain, r, g, b; };
constexpr GlassTone kLightGlass{2.0f, .37f, .60f, .64f, .80f}, kDarkGlass{1.8f, .55f, .05f, .055f, .10f};

// Direct2D's color matrix as a composition effect. Windows has the interface, only Win2D the ready-made classes.
struct ToneEffect : winrt::implements<ToneEffect, wge::IGraphicsEffect, wge::IGraphicsEffectSource, awge::IGraphicsEffectD2D1Interop> {
    std::array<winrt::Windows::Foundation::IInspectable, 3> values;
    wuc::CompositionEffectSourceParameter behind{L"behind"};
    winrt::hstring name;

    explicit ToneEffect(const GlassTone& t) {
        const float s = t.saturation, k = t.gain, r = .2126f * (1 - s), g = .7152f * (1 - s), b = .0722f * (1 - s);
        using V = winrt::Windows::Foundation::PropertyValue;
        values = {V::CreateSingleArray(std::array<float, 20>{(r + s) * k, r * k, r * k, 0, g * k, (g + s) * k, g * k, 0, b * k, b * k, (b + s) * k, 0, 0, 0, 0, 1, t.r, t.g, t.b, 0}),
                  V::CreateUInt32(D2D1_COLORMATRIX_ALPHA_MODE_PREMULTIPLIED), V::CreateBoolean(true)};
    }
    winrt::hstring Name() const { return name; }
    void Name(const winrt::hstring& n) { name = n; }
    HRESULT __stdcall GetEffectId(GUID* id) noexcept override { *id = CLSID_D2D1ColorMatrix; return S_OK; }
    HRESULT __stdcall GetNamedPropertyMapping(LPCWSTR, UINT*, awge::GRAPHICS_EFFECT_PROPERTY_MAPPING*) noexcept override { return E_INVALIDARG; }
    HRESULT __stdcall GetPropertyCount(UINT* n) noexcept override { *n = UINT(values.size()); return S_OK; }
    HRESULT __stdcall GetProperty(UINT i, ABI::Windows::Foundation::IPropertyValue** v) noexcept override {
        return i < values.size() ? HRESULT(values[i].as(__uuidof(ABI::Windows::Foundation::IPropertyValue), reinterpret_cast<void**>(v))) : E_BOUNDS;
    }
    HRESULT __stdcall GetSource(UINT i, awge::IGraphicsEffectSource** s) noexcept override {
        return i == 0 ? HRESULT(behind.as(__uuidof(awge::IGraphicsEffectSource), reinterpret_cast<void**>(s))) : E_BOUNDS;
    }
    HRESULT __stdcall GetSourceCount(UINT* n) noexcept override { *n = 1; return S_OK; }
};

D2D1_RECT_F toRc(const Rect& r) { return {float(r.x), float(r.y), float(r.right()), float(r.bottom())}; }
D2D1_ROUNDED_RECT toRr(const Rect& r, double rad) { return {toRc(r), float(rad), float(rad)}; }
winrt::Windows::UI::Color toUi(const D2D1_COLOR_F& c) {
    const auto b = [](float v) { return std::uint8_t(std::lround(v * 255.f)); };
    return {b(c.a), b(c.r), b(c.g), b(c.b)};
}

std::wstring lastFolder(const std::wstring& dir) {
    const auto at = dir.rfind(L'\\');
    return at == std::wstring::npos || at + 1 >= dir.size() ? dir : dir.substr(at + 1);
}

void setClipboard(HWND owner, const std::wstring& text) {
    if (!OpenClipboard(owner)) return;
    EmptyClipboard();
    if (HGLOBAL g = GlobalAlloc(GMEM_MOVEABLE, (text.size() + 1) * sizeof(wchar_t))) {
        std::copy_n(text.c_str(), text.size() + 1, static_cast<wchar_t*>(GlobalLock(g)));
        GlobalUnlock(g);
        if (!SetClipboardData(CF_UNICODETEXT, g)) GlobalFree(g);
    }
    CloseClipboard();
}

// Starting a program can take a while (SmartScreen, a slow drive): never on the UI thread.
template <class F> void inShellThread(F f) {
    AllowSetForegroundWindow(ASFW_ANY);  // we have the foreground now and give it up at once
    std::thread([f = std::move(f)] {
        const HRESULT com = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
        f();
        if (SUCCEEDED(com)) CoUninitialize();
    }).detach();
}

bool execute(const std::wstring& file, const std::wstring& args, const std::wstring& dir) {
    SHELLEXECUTEINFOW e{sizeof e};
    e.fMask = SEE_MASK_NOASYNC;
    e.lpFile = file.c_str();
    e.lpParameters = args.empty() ? nullptr : args.c_str();
    e.lpDirectory = dir.empty() ? nullptr : dir.c_str();
    e.nShow = SW_SHOWNORMAL;
    if (ShellExecuteExW(&e)) return true;
    log::lastError("search: open");
    return false;
}

void launch(const std::wstring& file, const std::wstring& args = {}, const std::wstring& dir = {}) {
    inShellThread([file, args, dir] { execute(file, args, dir); });
}

// Windows asks the user first. It asks in front only while our window is still the foreground window, so the panel stays until then.
void launchAsAdmin(HWND panel, const std::wstring& file, const std::wstring& dir) {
    inShellThread([panel, file, dir] {
        SHELLEXECUTEINFOW e{sizeof e};
        e.fMask = SEE_MASK_NOASYNC;
        e.hwnd = panel;
        e.lpVerb = L"runas";
        e.lpFile = file.c_str();
        e.lpDirectory = dir.empty() ? nullptr : dir.c_str();
        e.nShow = SW_SHOWNORMAL;
        if (!ShellExecuteExW(&e) && GetLastError() != ERROR_CANCELLED) log::lastError("search: run as administrator");
        PostMessageW(panel, kMsgElevated, 0, 0);
    });
}

std::wstring explorerExe() {
    wchar_t dir[MAX_PATH];
    return std::wstring(dir, GetWindowsDirectoryW(dir, MAX_PATH)) + L"\\explorer.exe";
}

// Arke writes its Start menu shortcut anew at every start, so it names the copy in use. Empty: not installed.
std::wstring arkeExe() {
    PWSTR programs = nullptr;
    const HRESULT found = SHGetKnownFolderPath(FOLDERID_Programs, 0, nullptr, &programs);
    const std::wstring shortcut = SUCCEEDED(found) ? std::wstring(programs) + L"\\Arke.lnk" : L"";
    CoTaskMemFree(programs);
    ComPtr<IShellLinkW> link;
    ComPtr<IPersistFile> file;
    wchar_t exe[MAX_PATH]{};
    if (shortcut.empty() || FAILED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&link))) ||
        FAILED(link.As(&file)) || FAILED(file->Load(shortcut.c_str(), STGM_READ)) || link->GetPath(exe, MAX_PATH, nullptr, 0) != S_OK ||
        GetFileAttributesW(exe) == INVALID_FILE_ATTRIBUTES) return {};
    return exe;
}

bool inArke(const std::wstring& path, bool select) {
    const std::wstring exe = arkeExe();
    return !exe.empty() && execute(exe, search::arkeArguments(path, select), {});
}

void openFolder(const std::wstring& path) {
    inShellThread([path] { if (!inArke(path, false)) execute(path, {}, {}); });
}

void reveal(const std::wstring& path) {
    inShellThread([path] {
        if (inArke(path, true)) return;
        if (PIDLIST_ABSOLUTE id = ILCreateFromPathW(path.c_str())) {
            SHOpenFolderAndSelectItems(id, 0, nullptr, 0);
            ILFree(id);
        }
    });
}

const wchar_t* weatherText(int code) {
    struct W { int upTo; const wchar_t* text; };
    for (const W& w : {W{0, L"Clear"}, W{1, L"Mostly clear"}, W{2, L"Partly cloudy"}, W{3, L"Cloudy"},
                       W{48, L"Fog"}, W{57, L"Drizzle"}, W{67, L"Rain"}, W{77, L"Snow"},
                       W{82, L"Showers"}, W{86, L"Snow showers"}})
        if (code <= w.upTo) return w.text;
    return L"Thunderstorm";
}

const wchar_t* weatherSymbol(int code) {
    return code == 0 ? L"\u2600\uFE0F" : code <= 2 ? L"\u26C5" : code <= 48 ? L"\u2601\uFE0F" : code <= 67 ? L"\U0001F327\uFE0F"
         : code <= 77 ? L"\U0001F328\uFE0F" : code <= 82 ? L"\U0001F327\uFE0F" : code <= 86 ? L"\U0001F328\uFE0F" : L"\u26C8\uFE0F";
}

}  // namespace

struct SearchPanel::Impl {
    // ----- what is shown -----
    struct Shown {
        search::Query query;
        std::wstring calc;          // the result, empty = none
        bool weather = false;       // a weather question
        std::optional<search::WeatherAnswer> forecast;  // empty = not here yet
        search::Answer answer;
        bool blank() const { return !weather && calc.empty() && query.tokens.empty(); }
    };

    HINSTANCE inst = nullptr;
    HWND hwnd = nullptr, edit = nullptr, voice = nullptr;
    HWND previous = nullptr;
    HFONT font = nullptr;  // of the edit control
    bool open = false, closing = false, tracking = false, moved = false, dragText = false;
    std::function<void()> onClosed, onOpenPrevious;
    SearchEngine engine;
    double scale = 1;
    RECT work{};
    unsigned id = 0;                // of the latest query
    std::wstring text;              // as in the edit control
    std::wstring weatherPlace;
    Shown shown;
    ui::SearchLayout layout;
    int selected = 0;               // calculation, apps, files
    int hot = -1;                   // hovered button (Button)
    bool elevating = false;
    enum Button { kOpen, kAdmin, kReveal, kMore, kAll, kWeatherMore, kWeatherGo };
    Rect allRect;                   // "n files" in the heading of the files
    LARGE_INTEGER freq{};
    anim::AnimatedValue width, height, appear;
    std::wstring previewKey;
    std::map<std::wstring, ComPtr<ID2D1Bitmap1>> icons;  // null = asked for
    ComPtr<ID2D1Bitmap1> thumb;
    std::wstring thumbKey;
    bool thumbIsIcon = false;

    // ----- devices and visuals -----
    ComPtr<ID3D11Device> d3d;
    ComPtr<ID2D1Factory1> d2dFactory;
    ComPtr<ID2D1Device> d2d;
    ComPtr<IDWriteFactory> dwrite;
    ComPtr<IDWriteTextFormat> fBar, fApp, fName, fSmall, fHead, fTitle, fButton, fBig, fCalc, fTemp, fSymbol, fGlyph, fGlyphBig;
    ComPtr<IDWriteTextLayout> barText;
    double barScroll = 0;
    winrt::Windows::System::DispatcherQueueController queue{nullptr};
    wuc::Compositor compositor{nullptr};
    wuc::Desktop::DesktopWindowTarget target{nullptr};
    wuc::CompositionGraphicsDevice graphics{nullptr};
    wuc::ContainerVisual root{nullptr}, stage{nullptr}, panel{nullptr};
    wuc::SpriteVisual shadow{nullptr}, glass{nullptr}, tint{nullptr}, bar{nullptr}, body{nullptr}, caret{nullptr};
    wuc::ShapeVisual frame{nullptr};
    wuc::CompositionRoundedRectangleGeometry clipShape{nullptr}, frameShape{nullptr};
    wuc::CompositionSpriteShape frameLine{nullptr};
    wuc::CompositionDrawingSurface barSurface{nullptr}, bodySurface{nullptr};
    double builtScale = 0;
    bool glassOn = false;
    Colors colors{};

    double px(double d) const { return std::round(d * scale); }
    double now() const { LARGE_INTEGER c; QueryPerformanceCounter(&c); return double(c.QuadPart) / double(freq.QuadPart); }
    static bool reduced() { BOOL on = TRUE; SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &on, 0); return !on; }

    // ---------- setup ----------
    bool create() {
        QueryPerformanceFrequency(&freq);
        WNDCLASSEXW wc{sizeof wc};
        wc.style = CS_DBLCLKS;
        wc.lpfnWndProc = &Impl::wndProc;
        wc.hInstance = inst;
        wc.lpszClassName = kPanelClass;
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        RegisterClassExW(&wc);
        // No redirection bitmap: only the composition tree is seen. The edit control in it works (IME, clipboard, undo, screen
        // readers) but its own drawing goes nowhere; we draw its text.
        hwnd = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOREDIRECTIONBITMAP, kPanelClass, L"Search", WS_POPUP, 0, 0, 10, 10,
                               nullptr, nullptr, inst, this);
        if (!hwnd) { log::lastError("search: window"); return false; }
        CreateWindowExW(0, L"STATIC", L"Search", WS_CHILD, 0, 0, 1, 1, hwnd, nullptr, inst, nullptr);  // the name of the edit control
        edit = CreateWindowExW(0, L"EDIT", L"", WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL, 0, 0, 10, 10, hwnd, nullptr, inst, nullptr);
        voice = CreateWindowExW(0, L"STATIC", L"", WS_CHILD | WS_VISIBLE, 0, 0, 1, 1, hwnd, nullptr, inst, nullptr);
        SendMessageW(edit, EM_LIMITTEXT, 256, 0);
        SetWindowSubclass(edit, &Impl::editProc, 1, DWORD_PTR(this));
        makeVoiceLive();
        const BOOL yes = TRUE;
        DwmSetWindowAttribute(hwnd, DWMWA_TRANSITIONS_FORCEDISABLED, &yes, sizeof yes);
        if (!engine.start(hwnd)) return false;
        try {
            buildScene();
        } catch (const winrt::hresult_error& e) {
            log::write("ERROR search: composition 0x%08lX", static_cast<unsigned long>(e.code()));
            return false;
        }
        return true;
    }

    // The chosen row is only a picture; a live region says it to screen readers.
    void makeVoiceLive() const {
        ComPtr<IAccPropServices> props;
        if (FAILED(CoCreateInstance(CLSID_AccPropServices, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&props)))) return;
        VARIANT polite{};
        polite.vt = VT_I4;
        polite.lVal = Polite;
        props->SetHwndProp(voice, DWORD(OBJID_CLIENT), CHILDID_SELF, LiveSetting_Property_GUID, polite);
    }

    void destroy() {
        engine.stop();
        dropScene();
        if (hwnd) DestroyWindow(hwnd);
        hwnd = edit = voice = nullptr;
        if (font) DeleteObject(font);
        font = nullptr;
        open = closing = false;
    }

    void dropScene() {
        icons.clear();
        thumb.Reset();
        thumbKey.clear();
        barText.Reset();
        barSurface = bodySurface = nullptr;
        frameLine = nullptr;
        clipShape = frameShape = nullptr;
        frame = nullptr;
        shadow = glass = tint = bar = body = caret = nullptr;
        root = stage = panel = nullptr;
        graphics = nullptr;
        target = nullptr;
        compositor = nullptr;
        d2d.Reset();
        d3d.Reset();
        builtScale = 0;
    }

    void buildScene() {
        using winrt::check_hresult;
        if (!queue && !winrt::Windows::System::DispatcherQueue::GetForCurrentThread()) {
            const DispatcherQueueOptions o{sizeof o, DQTYPE_THREAD_CURRENT, DQTAT_COM_NONE};
            check_hresult(CreateDispatcherQueueController(o, reinterpret_cast<ABI::Windows::System::IDispatcherQueueController**>(winrt::put_abi(queue))));
        }
        if (!d2dFactory) check_hresult(D2D1CreateFactory(D2D1_FACTORY_TYPE_MULTI_THREADED, __uuidof(ID2D1Factory1), nullptr, reinterpret_cast<void**>(d2dFactory.GetAddressOf())));
        if (!dwrite) check_hresult(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory), reinterpret_cast<IUnknown**>(dwrite.GetAddressOf())));
        ComPtr<IDXGIDevice> dxgi;
        check_hresult(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT, nullptr, 0, D3D11_SDK_VERSION, &d3d, nullptr, nullptr));
        check_hresult(d3d.As(&dxgi));
        check_hresult(d2dFactory->CreateDevice(dxgi.Get(), &d2d));

        compositor = wuc::Compositor();
        check_hresult(compositor.as<abi::Desktop::ICompositorDesktopInterop>()->CreateDesktopWindowTarget(
            hwnd, TRUE, reinterpret_cast<abi::Desktop::IDesktopWindowTarget**>(winrt::put_abi(target))));
        check_hresult(compositor.as<abi::ICompositorInterop>()->CreateGraphicsDevice(d2d.Get(), reinterpret_cast<abi::ICompositionGraphicsDevice**>(winrt::put_abi(graphics))));

        root = compositor.CreateContainerVisual();
        stage = compositor.CreateContainerVisual();   // scales and fades as one
        panel = compositor.CreateContainerVisual();   // clipped to the rounded shape
        shadow = compositor.CreateSpriteVisual();
        glass = compositor.CreateSpriteVisual();
        tint = compositor.CreateSpriteVisual();
        bar = compositor.CreateSpriteVisual();
        body = compositor.CreateSpriteVisual();
        caret = compositor.CreateSpriteVisual();
        frame = compositor.CreateShapeVisual();
        for (const auto& v : {glass, tint}) v.RelativeSizeAdjustment({1.f, 1.f});
        clipShape = compositor.CreateRoundedRectangleGeometry();
        frameShape = compositor.CreateRoundedRectangleGeometry();
        panel.Clip(compositor.CreateGeometricClip(clipShape));
        frameLine = compositor.CreateSpriteShape(frameShape);
        frame.Shapes().Append(frameLine);
        for (const auto& v : std::initializer_list<wuc::Visual>{glass, tint, bar, body, caret, frame}) panel.Children().InsertAtTop(v);
        stage.Children().InsertAtTop(shadow);
        stage.Children().InsertAtTop(panel);
        root.Children().InsertAtTop(stage);
        target.Root(root);
    }

    wuc::CompositionDrawingSurface makeSurface(double w, double h) const {
        return graphics.CreateDrawingSurface({float(w), float(h)}, winrt::Windows::Graphics::DirectX::DirectXPixelFormat::B8G8R8A8UIntNormalized,
                                             winrt::Windows::Graphics::DirectX::DirectXAlphaMode::Premultiplied);
    }

    template <class F> void draw(const wuc::CompositionDrawingSurface& s, F paint) {
        const auto interop = s.as<abi::ICompositionDrawingSurfaceInterop>();
        ComPtr<ID2D1DeviceContext> dc;
        POINT at{};
        const auto size = s.Size();
        const RECT all{0, 0, LONG(size.Width), LONG(size.Height)};
        winrt::check_hresult(interop->BeginDraw(&all, __uuidof(ID2D1DeviceContext), reinterpret_cast<void**>(dc.GetAddressOf()), &at));
        dc->SetDpi(96.f, 96.f);
        dc->SetTransform(D2D1::Matrix3x2F::Translation(float(at.x), float(at.y)));
        dc->PushAxisAlignedClip({0.f, 0.f, size.Width, size.Height}, D2D1_ANTIALIAS_MODE_ALIASED);
        dc->Clear({0.f, 0.f, 0.f, 0.f});
        dc->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
        ComPtr<ID2D1SolidColorBrush> brush;
        dc->CreateSolidColorBrush({0.f, 0.f, 0.f, 1.f}, &brush);
        paint(dc.Get(), brush.Get());
        dc->PopAxisAlignedClip();
        winrt::check_hresult(interop->EndDraw());
    }

    // White light along a line across the panel. from, to: parts of its size; stops: place and opacity.
    wuc::CompositionBrush shine(wfn::float2 from, wfn::float2 to, std::initializer_list<std::pair<float, float>> stops) const {
        const auto b = compositor.CreateLinearGradientBrush();
        b.StartPoint(from);
        b.EndPoint(to);
        for (const auto& [at, alpha] : stops) b.ColorStops().Append(compositor.CreateColorGradientStop(at, toUi(rgba(255, 255, 255, alpha))));
        return b;
    }

    // What depends on the theme or the scale of the screen.
    void prepare() {
        const bool light = personalize(L"AppsUseLightTheme") != 0;
        glassOn = personalize(L"EnableTransparency") != 0 && !highContrast() && windowsBuild() >= 22000;
        colors = makeColors(light);
        const BOOL behind = glassOn;
        DwmSetWindowAttribute(hwnd, 17 /*DWMWA_USE_HOSTBACKDROPBRUSH*/, &behind, sizeof behind);
        if (glassOn) {
            const auto toned = compositor.CreateEffectFactory(winrt::make<ToneEffect>(light ? kLightGlass : kDarkGlass)).CreateBrush();
            toned.SetSourceParameter(L"behind", compositor.CreateHostBackdropBrush());
            glass.Brush(toned);
            tint.Brush(shine({0.f, 0.f}, {0.f, 1.f}, {{0.f, light ? .34f : .12f}, {.3f, light ? .08f : .03f}, {1.f, light ? .10f : .02f}}));
            // Light from the top left: it catches that edge and, through the glass, the opposite one.
            frameLine.StrokeBrush(shine({0.f, 0.f}, {1.f, 1.f}, {{0.f, 1.f}, {.35f, light ? .70f : .30f}, {.65f, light ? .55f : .20f}, {1.f, light ? 1.f : .70f}}));
        } else {
            glass.Brush(nullptr);
            tint.Brush(compositor.CreateColorBrush(toUi(colors.tint)));
            frameLine.StrokeBrush(compositor.CreateColorBrush(toUi(colors.border)));
        }
        caret.Brush(compositor.CreateColorBrush(toUi(light ? rgba(20, 120, 190, 1) : colors.text)));
        if (builtScale == scale) return;
        builtScale = scale;
        icons.clear();
        const float line = float(std::max(1.0, px(1)));
        frameLine.StrokeThickness(line);
        const double r = px(kRadius);
        clipShape.CornerRadius({float(r), float(r)});
        frameShape.CornerRadius({float(r - line / 2), float(r - line / 2)});
        frameShape.Offset({line / 2, line / 2});

        const wchar_t* glyphs = windowsBuild() >= 22000 ? L"Segoe Fluent Icons" : L"Segoe MDL2 Assets";
        const auto mk = [&](ComPtr<IDWriteTextFormat>& f, double size, DWRITE_FONT_WEIGHT weight, DWRITE_TEXT_ALIGNMENT align = DWRITE_TEXT_ALIGNMENT_LEADING, const wchar_t* font = L"Segoe UI Variable Text") {
            f.Reset();
            winrt::check_hresult(dwrite->CreateTextFormat(font, nullptr, weight, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, float(size * scale), L"", &f));
            f->SetTextAlignment(align);
            f->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
            f->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
        };
        const auto regular = DWRITE_FONT_WEIGHT_REGULAR, medium = DWRITE_FONT_WEIGHT_MEDIUM, semi = DWRITE_FONT_WEIGHT_SEMI_BOLD;
        const auto mid = DWRITE_TEXT_ALIGNMENT_CENTER;
        mk(fBar, 24, regular, DWRITE_TEXT_ALIGNMENT_LEADING, L"Segoe UI Variable Display");
        mk(fApp, 15, medium);
        mk(fName, 14, semi);
        mk(fSmall, 12.5, regular);
        mk(fHead, 12.5, semi);
        mk(fTitle, 16.5, semi);
        fTitle->SetWordWrapping(DWRITE_WORD_WRAPPING_WRAP);
        mk(fButton, 13, semi, mid);
        mk(fCalc, 14, regular);
        mk(fBig, 30, DWRITE_FONT_WEIGHT_BOLD, DWRITE_TEXT_ALIGNMENT_LEADING, L"Segoe UI Variable Display");
        mk(fTemp, 44, medium, DWRITE_TEXT_ALIGNMENT_LEADING, L"Segoe UI Variable Display");
        mk(fSymbol, 54, regular, mid, L"Segoe UI Emoji");
        mk(fGlyph, 14, regular, mid, glyphs);
        mk(fGlyphBig, 22, regular, mid, glyphs);

        const double w = px(ui::kSearchWideW), bodyH = px(ui::kSearchBodyH);
        barSurface = makeSurface(w, px(ui::kSearchBarH));
        bodySurface = makeSurface(w, bodyH);
        bar.Brush(compositor.CreateSurfaceBrush(barSurface));
        body.Brush(compositor.CreateSurfaceBrush(bodySurface));
        bar.Size({float(w), float(px(ui::kSearchBarH))});
        body.Size({float(w), float(bodyH)});
        body.Offset({0.f, float(px(ui::kSearchBarH)), 0.f});
        drawShadow();
    }

    void drawShadow() {
        const double m = px(kMargin), r = px(kRadius), side = 2 * (m + r) + px(8);
        const auto surface = makeSurface(side, side);
        draw(surface, [&](ID2D1DeviceContext* dc, ID2D1SolidColorBrush* brush) {
            const Rect shape{m, m, side - 2 * m, side - 2 * m};
            ComPtr<ID2D1CommandList> list;
            ComPtr<ID2D1Image> before;
            D2D1_MATRIX_3X2_F place;
            dc->GetTarget(&before);
            dc->GetTransform(&place);
            winrt::check_hresult(dc->CreateCommandList(&list));
            ComPtr<ID2D1DeviceContext> other;  // the drawing surface's own context must keep its target
            winrt::check_hresult(d2d->CreateDeviceContext(D2D1_DEVICE_CONTEXT_OPTIONS_NONE, &other));
            other->SetTarget(list.Get());
            other->BeginDraw();
            ComPtr<ID2D1SolidColorBrush> solid;
            other->CreateSolidColorBrush({0.f, 0.f, 0.f, 1.f}, &solid);
            other->FillRoundedRectangle(toRr(shape, r), solid.Get());
            winrt::check_hresult(other->EndDraw());
            winrt::check_hresult(list->Close());
            for (const auto& [blur, drop, strength] : {std::array{19.0, 14.0, .34}, std::array{3.0, 1.0, .16}}) {
                ComPtr<ID2D1Effect> soft;
                winrt::check_hresult(dc->CreateEffect(CLSID_D2D1Shadow, &soft));
                soft->SetInput(0, list.Get());
                soft->SetValue(D2D1_SHADOW_PROP_BLUR_STANDARD_DEVIATION, float(blur * scale));
                soft->SetValue(D2D1_SHADOW_PROP_COLOR, D2D1_VECTOR_4F{.03f, .03f, .12f, float(strength)});
                dc->DrawImage(soft.Get(), D2D1_POINT_2F{0.f, float(px(drop))});
            }
            // Not below the glass: it would darken it.
            dc->SetPrimitiveBlend(D2D1_PRIMITIVE_BLEND_COPY);
            brush->SetColor({0.f, 0.f, 0.f, 0.f});
            dc->FillRoundedRectangle(toRr(shape, r), brush);
            dc->SetPrimitiveBlend(D2D1_PRIMITIVE_BLEND_SOURCE_OVER);
        });
        const auto grid = compositor.CreateNineGridBrush();
        const auto whole = compositor.CreateSurfaceBrush(surface);
        whole.Stretch(wuc::CompositionStretch::Fill);  // else the nine parts are not taken from the edges
        grid.Source(whole);
        grid.SetInsets(float(m + r));
        shadow.Brush(grid);
        shadow.Offset({float(-m), float(-m), 0.f});
    }

    // ---------- open and close ----------
    void show() {
        if (open && !closing) return;
        const HWND fg = GetForegroundWindow();
        previous = fg == hwnd ? previous : fg;
        POINT pt{};
        GetCursorPos(&pt);
        const HMONITOR mon = fg && fg != hwnd && fg != GetShellWindow() ? MonitorFromWindow(fg, MONITOR_DEFAULTTOPRIMARY) : MonitorFromPoint(pt, MONITOR_DEFAULTTOPRIMARY);
        MONITORINFO mi{sizeof mi};
        GetMonitorInfoW(mon, &mi);
        work = mi.rcWork;
        UINT dx = 96, dy = 96;
        GetDpiForMonitor(mon, MDT_EFFECTIVE_DPI, &dx, &dy);
        scale = double(dx) / 96.0;
        try {
            if (!compositor) buildScene();
            prepare();
            open = true;
            closing = false;
            shown = {};
            selected = 0;
            hot = -1;
            moved = false;
            ++id;
            KillTimer(hwnd, kTimerPreview);
            KillTimer(hwnd, kTimerWeather);
            text.clear();  // first: the change below is then no news
            SetWindowTextW(edit, L"");
            layout = ui::layoutSearch({}, scale);
            width.jump(layout.w);
            height.jump(layout.h);
            appear.jump(0);
            placeWindow(true);
            if (font) DeleteObject(font);
            LOGFONTW lf{};
            lf.lfHeight = -LONG(px(24));  // where the IME puts its windows
            wcscpy_s(lf.lfFaceName, L"Segoe UI Variable Display");
            SendMessageW(edit, WM_SETFONT, WPARAM(font = CreateFontIndirectW(&lf)), FALSE);
            drawBar();
            draw(bodySurface, [](auto*, auto*) {});
        } catch (const winrt::hresult_error& e) {
            fail(e);
            return;
        }
        if (reduced()) appear.jump(1);
        else appear.springTo(1, now(), kAppear, 0.001);
        step();
        ShowWindow(hwnd, SW_SHOW);
        SetForegroundWindow(hwnd);
        SetFocus(edit);
    }

    void hide(bool back) {
        if (!open || closing) return;
        closing = true;
        elevating = false;
        for (const UINT_PTR t : {kTimerCaret, kTimerPreview, kTimerWeather}) KillTimer(hwnd, t);
        engine.rest();
        ++id;
        if (back && previous && IsWindow(previous) && GetForegroundWindow() == hwnd) SetForegroundWindow(previous);
        if (reduced()) appear.jump(0);
        else appear.easeTo(0, now(), 0.10, anim::easing::easeOut);
        step();
    }

    void hidden() {
        ShowWindow(hwnd, SW_HIDE);
        open = closing = false;
        shown = {};
        thumb.Reset();
        thumbKey.clear();
        previewKey.clear();
        if (icons.size() > 150) icons.clear();
        if (onClosed) onClosed();
    }

    // The GPU was reset or taken away: everything is made anew the next time.
    void fail(const winrt::hresult_error& e) {
        log::write("ERROR search: 0x%08lX, closing the panel", static_cast<unsigned long>(e.code()));
        const bool was = open;
        dropScene();
        closing = false;
        if (was) hidden();
    }

    // The window is as wide as the widest panel and as tall as the panel becomes; at rest nothing below it is covered.
    void placeWindow(bool force) const {
        const double m = px(kMargin), h = std::max(height.target(), height.value(now()));
        const int w = int(px(ui::kSearchWideW) + 2 * m), full = int(px(ui::kSearchBarH + ui::kSearchBodyH));
        const int workW = work.right - work.left, workH = work.bottom - work.top;
        const int top = work.top + std::max(0, std::min(workH / 5, (workH - full) / 2));
        RECT is{};
        GetWindowRect(hwnd, &is);
        const RECT want{work.left + (workW - w) / 2, top - int(m), work.left + (workW - w) / 2 + w, top + int(std::ceil(h) + m)};
        if (!force && EqualRect(&is, &want)) return;
        SetWindowPos(hwnd, HWND_TOPMOST, want.left, want.top, want.right - want.left, want.bottom - want.top, SWP_NOACTIVATE);
    }

    void step() {
        if (!open || !stage) return;
        const double t = now(), w = std::round(width.value(t)), h = std::round(height.value(t)), a = std::clamp(appear.value(t), 0.0, 1.0), grow = appear.value(t);
        const double m = px(kMargin), x = std::round((px(ui::kSearchWideW) - w) / 2) + m;
        const float fw = float(w), fh = float(h);
        stage.Offset({float(x), float(m), 0.f});
        stage.CenterPoint({fw / 2, fh / 2, 0.f});
        const float s = float(0.965 + 0.035 * grow);
        stage.Scale({s, s, 1.f});
        stage.Opacity(float(a));
        panel.Size({fw, fh});
        clipShape.Size({fw, fh});
        const float line = frameLine.StrokeThickness();
        frame.Size({fw, fh});
        frameShape.Size({fw - line, fh - line});
        shadow.Size({float(w + 2 * m), float(h + 2 * m)});
        const bool rest = width.settled(t) && height.settled(t) && appear.settled(t);
        if (!rest) frame_pacer::request(hwnd);
        else if (closing) hidden();
        else placeWindow(false);
    }

    // ---------- the search row ----------
    void drawBar() {
        DWORD from = 0, to = 0;
        SendMessageW(edit, EM_GETSEL, WPARAM(&from), LPARAM(&to));
        const std::wstring hint = L"Search";
        const std::wstring& s = text.empty() ? hint : text;
        barText.Reset();
        winrt::check_hresult(dwrite->CreateTextLayout(s.c_str(), UINT32(s.size()), fBar.Get(), 100000.f, float(layout.text.h), &barText));
        float cx = 0, cy = 0;
        DWRITE_HIT_TEST_METRICS hit{};
        if (!text.empty()) barText->HitTestTextPosition(UINT32(std::min<std::size_t>(to, text.size())), FALSE, &cx, &cy, &hit);
        // A long text scrolls so that the caret stays in sight.
        barScroll = std::clamp(barScroll, double(cx) - layout.text.w + px(4), double(cx));
        DWRITE_TEXT_METRICS tm{};
        barText->GetMetrics(&tm);
        barScroll = std::max(0.0, std::min(barScroll, std::max(0.0, double(tm.widthIncludingTrailingWhitespace) - layout.text.w + px(4))));
        draw(barSurface, [&](ID2D1DeviceContext* dc, ID2D1SolidColorBrush* b) {
            glyph(dc, b, L"\uE721", layout.icon, colors.dim, true);
            const D2D1_POINT_2F at{float(layout.text.x - barScroll), float(layout.text.y)};
            dc->PushAxisAlignedClip(toRc(layout.text), D2D1_ANTIALIAS_MODE_ALIASED);
            if (from != to && !text.empty()) {
                float x0 = 0, x1 = 0;
                barText->HitTestTextPosition(from, FALSE, &x0, &cy, &hit);
                barText->HitTestTextPosition(to, FALSE, &x1, &cy, &hit);
                b->SetColor(colors.selection);
                dc->FillRoundedRectangle(toRr({at.x + x0, layout.text.y + px(7), double(x1 - x0), layout.text.h - px(14)}, px(3)), b);
            }
            auto c = colors.text;
            if (text.empty()) c.a *= .42f;
            b->SetColor(c);
            dc->DrawTextLayout(at, barText.Get(), b, D2D1_DRAW_TEXT_OPTIONS_ENABLE_COLOR_FONT);
            dc->PopAxisAlignedClip();
        });
        const double ch = px(30);
        caret.Size({float(std::max(1.0, px(1.6))), float(ch)});
        caret.Offset({float(std::round(layout.text.x - barScroll + cx) + (text.empty() ? -px(2) : px(1))), float(std::round(layout.text.cy() - ch / 2)), 0.f});
        caret.Opacity(from == to ? 1.f : 0.f);
        const UINT blink = GetCaretBlinkTime();
        if (from == to && blink != INFINITE && blink > 0) SetTimer(hwnd, kTimerCaret, blink, nullptr);
        else KillTimer(hwnd, kTimerCaret);
    }

    void refreshBar() {
        if (!open || closing || !barSurface) return;
        try { drawBar(); } catch (const winrt::hresult_error& e) { fail(e); }
    }

    void textChanged() {
        std::wstring s(std::size_t(GetWindowTextLengthW(edit)) + 1, L'\0');
        s.resize(std::size_t(GetWindowTextW(edit, s.data(), int(s.size()))));
        if (s == text) return;
        text = std::move(s);
        refreshBar();
        if (!open || closing) return;
        moved = false;
        ++id;
        KillTimer(hwnd, kTimerWeather);
        waiting = {};
        search::Query q = search::parseQuery(text);
        if (const auto place = search::weatherPlace(text)) {
            weatherPlace = *place;
            Shown next;
            next.query = std::move(q);
            next.weather = true;
            if (shown.weather) next.forecast = shown.forecast;  // until the new one is here
            engine.query({}, id);
            present(std::move(next));
            SetTimer(hwnd, kTimerWeather, kWeatherMs, nullptr);
            return;
        }
        if (q.tokens.empty()) {
            engine.query({}, id);
            present({});
            return;
        }
        engine.query(q, id);
        waiting = std::move(q);
    }
    search::Query waiting;

    void onAnswer() {
        search::Answer a = engine.takeAnswer();
        if (!open || closing || a.id != id || waiting.tokens.empty()) return;
        Shown next;
        next.query = waiting;
        if (const auto v = search::calculate(text)) next.calc = search::formatNumber(*v);
        next.answer = std::move(a);
        // Better rows are on their way: no flash of an empty or a narrower panel in between.
        if (!next.answer.done && next.answer.engine == search::EngineState::Ready && next.answer.files.empty() && (layout.wide || (next.answer.apps.empty() && next.calc.empty()))) return;
        present(std::move(next));
    }

    // ---------- the results ----------
    int calcRows() const { return shown.calc.empty() ? 0 : 1; }
    int rowCount() const { return calcRows() + int(layout.rows.size()); }
    const Item* itemAt(int row) const {
        int i = row - calcRows();
        if (i < 0 || shown.weather) return nullptr;
        if (i < layout.apps) return &shown.answer.apps[std::size_t(i)];
        i -= layout.apps;
        return i < layout.files ? &shown.answer.files[std::size_t(i)] : nullptr;
    }

    void present(Shown next) {
        Item keep;
        const Item* was = moved ? itemAt(selected) : nullptr;
        if (was) keep = *was;
        shown = std::move(next);
        ui::SearchContent c;
        c.apps = int(shown.answer.apps.size());
        c.files = int(shown.answer.files.size());
        c.calc = !shown.calc.empty();
        c.weather = shown.weather;
        const bool nothing = !c.apps && !c.files && !c.calc && !shown.query.math;
        c.message = !shown.blank() && (nothing || shown.answer.engine != search::EngineState::Ready);
        layout = ui::layoutSearch(c, scale);
        selected = 0;
        if (was)
            for (int i = 0; i < rowCount(); ++i)
                if (const Item* it = itemAt(i); it && *it == keep) selected = i;
        const double t = now();
        if (reduced()) { width.jump(layout.w); height.jump(layout.h); }
        else {
            if (width.target() != layout.w) width.springTo(layout.w, t, kSize, 0.3);
            if (height.target() != layout.h) height.springTo(layout.h, t, kSize, 0.3);
        }
        placeWindow(false);
        askIcons();
        choose(selected);
        step();
    }

    void askIcons() {
        const auto ask = [&](const Item& i) {
            if (icons.try_emplace(SearchEngine::iconKey(i)).second) engine.picture(i, int(px(48)), false);
        };
        for (int i = 0; i < rowCount(); ++i)
            if (const Item* it = itemAt(i)) ask(*it);
    }

    void choose(int row) {
        selected = std::clamp(row, 0, std::max(0, rowCount() - 1));
        const Item* it = itemAt(selected);
        const std::wstring key = it && layout.wide ? (it->app() ? L"app:" : L"") + it->path : L"";
        if (key != previewKey) {
            previewKey = key;
            KillTimer(hwnd, kTimerPreview);
            if (!key.empty()) SetTimer(hwnd, kTimerPreview, kPreviewMs, nullptr);
        }
        announce();
        drawBody();
    }

    void announce() const {
        std::wstring s;
        if (shown.weather) {
            if (shown.forecast && shown.forecast->state == search::WeatherAnswer::State::Ok)
                s = shown.forecast->place + L", " + degrees() + L", " + weatherText(shown.forecast->code);
        } else if (calcRows() && selected == 0) s = shown.calc;
        else if (const Item* it = itemAt(selected)) s = it->app() ? it->name : it->name + L", " + lastFolder(it->dir);
        else if (!shown.blank()) s = message();
        SetWindowTextW(voice, s.c_str());
        if (!s.empty()) NotifyWinEvent(EVENT_OBJECT_LIVEREGIONCHANGED, voice, OBJID_CLIENT, CHILDID_SELF);
    }

    std::wstring degrees() const { return std::to_wstring(std::lround(shown.forecast->celsius)) + L"\u00B0"; }

    std::wstring message() const {
        switch (shown.answer.engine) {
        case search::EngineState::Loading: return L"Everything is reading its index\u2026";
        case search::EngineState::Missing: return L"Files need Everything (voidtools.com). Click here to get it.";
        default: return shown.answer.done ? L"Nothing found" : L"";
        }
    }

    std::wstring dayText(const FILETIME& ft, bool time) const {
        if (!ft.dwHighDateTime) return {};
        SYSTEMTIME utc{}, st{}, n{};
        FileTimeToSystemTime(&ft, &utc);
        SystemTimeToTzSpecificLocalTime(nullptr, &utc, &st);
        GetLocalTime(&n);
        const auto day = [](SYSTEMTIME s) {
            s.wHour = s.wMinute = s.wSecond = s.wMilliseconds = 0;
            FILETIME f{};
            SystemTimeToFileTime(&s, &f);
            return LONGLONG((ULONGLONG(f.dwHighDateTime) << 32 | f.dwLowDateTime) / 864000000000ULL);
        };
        const LONGLONG ago = day(n) - day(st);
        wchar_t buf[80]{}, clock[40]{};
        if (ago == 0) wcscpy_s(buf, L"Today");
        else if (ago == 1) wcscpy_s(buf, L"Yesterday");
        else GetDateFormatEx(LOCALE_NAME_USER_DEFAULT, DATE_SHORTDATE, &st, nullptr, buf, 80, nullptr);
        if (!time) return buf;
        GetTimeFormatEx(LOCALE_NAME_USER_DEFAULT, TIME_NOSECONDS, &st, nullptr, clock, 40);
        return std::wstring(buf) + L", " + clock;
    }

    void say(ID2D1DeviceContext* dc, ID2D1SolidColorBrush* b, const std::wstring& s, IDWriteTextFormat* f, const Rect& r, const D2D1_COLOR_F& c,
             DWRITE_TEXT_ALIGNMENT align = DWRITE_TEXT_ALIGNMENT_LEADING, bool path = false) const {
        if (s.empty() || r.empty()) return;
        ComPtr<IDWriteTextLayout> l;
        if (FAILED(dwrite->CreateTextLayout(s.c_str(), UINT32(s.size()), f, float(r.w), float(r.h), &l))) return;
        if (align != DWRITE_TEXT_ALIGNMENT_LEADING) l->SetTextAlignment(align);
        ComPtr<IDWriteInlineObject> dots;
        dwrite->CreateEllipsisTrimmingSign(l.Get(), &dots);
        const DWRITE_TRIMMING trim{DWRITE_TRIMMING_GRANULARITY_CHARACTER, path ? UINT32(L'\\') : 0u, path ? 1u : 0u};
        l->SetTrimming(&trim, dots.Get());
        b->SetColor(c);
        dc->DrawTextLayout({float(r.x), float(r.y)}, l.Get(), b, D2D1_DRAW_TEXT_OPTIONS_ENABLE_COLOR_FONT | D2D1_DRAW_TEXT_OPTIONS_CLIP);
    }

    double textWidth(const std::wstring& s, IDWriteTextFormat* f) const {
        ComPtr<IDWriteTextLayout> l;
        DWRITE_TEXT_METRICS m{};
        if (SUCCEEDED(dwrite->CreateTextLayout(s.c_str(), UINT32(s.size()), f, 10000.f, 100.f, &l))) l->GetMetrics(&m);
        return std::ceil(m.width) + 1;
    }

    void glyph(ID2D1DeviceContext* dc, ID2D1SolidColorBrush* b, const wchar_t* g, const Rect& r, const D2D1_COLOR_F& c, bool big = false) const {
        b->SetColor(c);
        dc->DrawTextW(g, UINT32(wcslen(g)), (big ? fGlyphBig : fGlyph).Get(), toRc(r), b);
    }

    void icon(ID2D1DeviceContext* dc, const Item& i, const Rect& r) const {
        const auto it = icons.find(SearchEngine::iconKey(i));
        if (it != icons.end() && it->second) picture(dc, it->second.Get(), r);
    }

    static void picture(ID2D1DeviceContext* dc, ID2D1Bitmap1* bmp, const Rect& r) {
        dc->DrawBitmap(bmp, toRc(r), 1.f, D2D1_INTERPOLATION_MODE_HIGH_QUALITY_CUBIC);
    }

    void button(ID2D1DeviceContext* dc, ID2D1SolidColorBrush* b, int which, const Rect& r, const wchar_t* label, bool isGlyph, bool strong) const {
        auto fill = strong ? colors.strong : colors.card;
        if (hot == which) fill.a = strong ? .8f : std::min(1.f, fill.a * 1.7f);
        b->SetColor(fill);
        dc->FillRoundedRectangle(toRr(r, px(9)), b);
        if (!strong) {
            b->SetColor(colors.line);
            dc->DrawRoundedRectangle(toRr({r.x + .5, r.y + .5, r.w - 1, r.h - 1}, px(9)), b, 1.f);
        }
        const auto c = strong ? colors.strongText : colors.text;
        if (isGlyph) glyph(dc, b, label, r, c);
        else say(dc, b, label, fButton.Get(), r, c, DWRITE_TEXT_ALIGNMENT_CENTER);
    }

    void drawBody() {
        if (!open || !bodySurface) return;
        try {
            draw(bodySurface, [&](ID2D1DeviceContext* dc, ID2D1SolidColorBrush* b) {
                D2D1_MATRIX_3X2_F m;
                dc->GetTransform(&m);
                dc->SetTransform(D2D1::Matrix3x2F::Translation(0.f, float(-layout.barH)) * *D2D1::Matrix3x2F::ReinterpretBaseType(&m));
                if (!shown.blank()) paint(dc, b);
            });
        } catch (const winrt::hresult_error& e) { fail(e); }
    }

    void paint(ID2D1DeviceContext* dc, ID2D1SolidColorBrush* b) {
        const auto hline = [&](double x, double y, double w) {
            b->SetColor(colors.line);
            dc->FillRectangle({float(x), float(y), float(x + w), float(y + std::max(1.0, px(1)))}, b);
        };
        if (layout.h > layout.barH) hline(px(14), layout.barH, layout.w - px(28));
        allRect = {};
        if (layout.weather.w > 0) { paintWeather(dc, b); return; }
        if (!layout.message.empty()) {
            say(dc, b, message(), fCalc.Get(), {layout.message.x + px(14), layout.message.y, layout.message.w - px(28), layout.message.h}, colors.dim);
        }
        const auto highlight = [&](const Rect& r, bool strong) {
            b->SetColor(strong ? colors.strong : colors.selection);
            dc->FillRoundedRectangle(toRr(r, px(12)), b);
        };
        if (!layout.calc.empty()) {
            const Rect& r = layout.calc;
            const bool on = selected == 0;
            if (on) highlight(r, false);
            const Rect tile{r.x + px(16), r.cy() - px(22), px(44), px(44)};
            b->SetColor(colors.card);
            dc->FillRoundedRectangle(toRr(tile, px(12)), b);
            glyph(dc, b, L"\uE8EF", tile, colors.text, true);
            const double x = tile.right() + px(18), w = r.right() - x - px(16);
            say(dc, b, shown.query.text + (shown.query.text.back() == L'=' ? L"" : L" ="), fCalc.Get(), {x, r.y + px(9), w, px(22)}, colors.dim);
            say(dc, b, shown.calc, fBig.Get(), {x, r.y + px(30), w, px(42)}, on ? colors.selectionText : colors.text);
        }
        if (!layout.appsHead.empty()) say(dc, b, L"Apps", fHead.Get(), layout.appsHead, colors.dim);
        if (!layout.filesHead.empty()) {
            const Rect& r = layout.filesHead;
            say(dc, b, L"Files", fHead.Get(), r, colors.dim);
            if (shown.answer.total > DWORD(layout.files)) {
                wchar_t n[32]{};
                const NUMBERFMTW nf{0, 0, 3, const_cast<LPWSTR>(L"."), const_cast<LPWSTR>(L","), 1};
                GetNumberFormatEx(LOCALE_NAME_INVARIANT, 0, std::to_wstring(shown.answer.total).c_str(), &nf, n, 32);
                const std::wstring s = std::wstring(L"All ") + n + L"  \u203A";
                const double w = textWidth(s, fSmall.Get());
                allRect = {r.right() - w, r.y, w, r.h};
                say(dc, b, s, fSmall.Get(), allRect, hot == kAll ? colors.text : colors.dim);
            }
        }
        for (int i = 0; i < int(layout.rows.size()); ++i) {
            const int row = i + calcRows();
            const Item& it = *itemAt(row);
            const Rect& r = layout.rows[std::size_t(i)];
            const bool on = row == selected;
            const bool strong = on && layout.wide;
            if (on) highlight(r, strong);
            else if (!it.app() && i + 1 < int(layout.rows.size()) && row + 1 != selected) hline(r.x + px(8), r.bottom() - 1, r.w - px(16));
            const auto name = strong ? colors.strongText : on ? colors.selectionText : colors.text;
            auto faint = strong ? colors.strongText : colors.dim;
            if (strong) faint.a = .82f;
            if (it.app()) {
                icon(dc, it, {r.x + px(16), r.cy() - px(15), px(30), px(30)});
                say(dc, b, it.name, fApp.Get(), {r.x + px(62), r.y, r.w - px(76), r.h}, name);
                continue;
            }
            icon(dc, it, {r.x + px(14), r.cy() - px(17), px(34), px(34)});
            const double x = r.x + px(62), dateW = px(82);
            say(dc, b, it.name, fName.Get(), {x, r.y + px(7), r.w - px(62 + 12) - dateW, px(21)}, name);
            glyph(dc, b, L"\uE8B7", {x, r.y + px(28), px(15), px(19)}, faint);
            const bool twin = std::count_if(shown.answer.files.begin(), shown.answer.files.begin() + layout.files, [&](const Item& o) { return o.name == it.name && lastFolder(o.dir) == lastFolder(it.dir); }) > 1;
            say(dc, b, twin ? it.dir : lastFolder(it.dir), fSmall.Get(), {x + px(21), r.y + px(28), r.w - px(62 + 21 + 12) - dateW, px(19)}, faint, DWRITE_TEXT_ALIGNMENT_LEADING, twin);
            say(dc, b, dayText(it.modified, false), fSmall.Get(), {r.right() - px(12) - dateW, r.y, dateW, r.h}, faint, DWRITE_TEXT_ALIGNMENT_TRAILING);
        }
        if (layout.wide) paintPane(dc, b);
    }

    void paintPane(ID2D1DeviceContext* dc, ID2D1SolidColorBrush* b) {
        b->SetColor(colors.line);
        const float lineW = float(std::max(1.0, px(1)));
        dc->FillRectangle({float(layout.paneX), float(layout.barH + px(10)), float(layout.paneX) + lineW, float(layout.h - px(12))}, b);
        const Item* it = itemAt(selected);
        if (!it) return;
        icon(dc, *it, layout.paneIcon);
        say(dc, b, it->name, fTitle.Get(), layout.paneTitle, colors.text);
        double y = layout.paneFacts.y;
        const auto fact = [&](const wchar_t* label, const std::wstring& value, bool path = false) {
            if (value.empty()) return;
            const double h = px(24), labelW = px(82);
            say(dc, b, label, fSmall.Get(), {layout.paneFacts.x, y, labelW, h}, colors.dim);
            say(dc, b, value, fSmall.Get(), {layout.paneFacts.x + labelW, y, layout.paneFacts.w - labelW, h}, colors.text, DWRITE_TEXT_ALIGNMENT_LEADING, path);
            y += h;
        };
        if (SearchEngine::command(*it)) {
            if (it->modified.dwHighDateTime) fact(L"Saved", dayText(it->modified, true));
            fact(L"Apps", it->dir);
        } else if (it->app()) fact(L"Kind", L"App");
        else {
            fact(L"Location", it->dir, true);
            fact(L"Modified", dayText(it->modified, true));
            wchar_t size[40]{};
            if (it->kind == Item::Kind::File && it->modified.dwHighDateTime) StrFormatByteSizeW(LONGLONG(it->size), size, 40);
            fact(L"Size", size);
        }
        b->SetColor(colors.line);
        dc->FillRectangle({float(layout.thumb.x), float(layout.thumb.y - px(8)), float(layout.thumb.right()), float(layout.thumb.y - px(8)) + lineW}, b);
        if (thumb && thumbKey == previewKey) {
            const auto s = thumb->GetSize();
            const double most = thumbIsIcon ? px(96) : std::min(layout.thumb.w, double(s.width));
            const Rect box = layout.thumb;
            const double k = std::min({most / double(s.width), (box.h - px(6)) / double(s.height), 1.0});
            const double w = std::round(double(s.width) * k), h = std::round(double(s.height) * k);
            const Rect r{std::round(box.cx() - w / 2), std::round(box.cy() - h / 2), w, h};
            if (thumbIsIcon) picture(dc, thumb.Get(), r);
            else {
                ComPtr<ID2D1BitmapBrush1> pic;
                const D2D1_BITMAP_BRUSH_PROPERTIES1 how{D2D1_EXTEND_MODE_CLAMP, D2D1_EXTEND_MODE_CLAMP, D2D1_INTERPOLATION_MODE_HIGH_QUALITY_CUBIC};
                const D2D1_BRUSH_PROPERTIES place{1.f, D2D1::Matrix3x2F::Scale(float(k), float(k)) * D2D1::Matrix3x2F::Translation(float(r.x), float(r.y))};
                if (SUCCEEDED(dc->CreateBitmapBrush(thumb.Get(), &how, &place, &pic))) dc->FillRoundedRectangle(toRr(r, px(8)), pic.Get());
                b->SetColor(colors.line);
                dc->DrawRoundedRectangle(toRr({r.x - .5, r.y - .5, r.w + 1, r.h + 1}, px(8)), b, 1.f);
            }
        }
        button(dc, b, kOpen, layout.open, L"Open", false, true);
        if (it->app()) {
            if (SearchEngine::canElevate(*it)) button(dc, b, kAdmin, adminRect(), L"Run as administrator", false, false);
            return;
        }
        button(dc, b, kReveal, layout.reveal, L"Show in folder", false, false);
        button(dc, b, kMore, layout.more, L"\uE712", true, false);
    }

    void paintWeather(ID2D1DeviceContext* dc, ID2D1SolidColorBrush* b) {
        const Rect& r = layout.weather;
        b->SetColor(colors.card);
        dc->FillRoundedRectangle(toRr(r, px(16)), b);
        b->SetColor(colors.line);
        dc->DrawRoundedRectangle(toRr({r.x + .5, r.y + .5, r.w - 1, r.h - 1}, px(16)), b, 1.f);
        using State = search::WeatherAnswer::State;
        const auto& f = shown.forecast;
        if (!f || f->state != State::Ok) {
            const wchar_t* s = !f ? L"Looking up the weather\u2026"
                             : f->state == State::NotFound ? L"No place of that name"
                                                           : L"The weather service does not answer";
            say(dc, b, s, fCalc.Get(), r, colors.dim, DWRITE_TEXT_ALIGNMENT_CENTER);
        } else {
            b->SetColor(colors.text);
            const wchar_t* sym = weatherSymbol(f->code);
            dc->DrawTextW(sym, UINT32(wcslen(sym)), fSymbol.Get(), toRc({r.x, r.y, px(140), r.h}), b, D2D1_DRAW_TEXT_OPTIONS_ENABLE_COLOR_FONT);
            b->SetColor(colors.line);
            dc->FillRectangle({float(r.x + px(140)), float(r.y + px(20)), float(r.x + px(141)), float(r.bottom() - px(20))}, b);
            const double x = r.x + px(162);
            say(dc, b, f->place, fTitle.Get(), {x, r.y + px(14), r.right() - x - px(16), px(26)}, colors.text);
            const std::wstring deg = degrees();
            const double w = textWidth(deg, fTemp.Get());
            say(dc, b, deg, fTemp.Get(), {x, r.y + px(42), w + px(4), px(64)}, colors.text);
            const double x2 = x + w + px(24);
            say(dc, b, weatherText(f->code), fApp.Get(), {x2, r.y + px(52), r.right() - x2 - px(12), px(22)}, colors.text);
            say(dc, b, L"Now", fCalc.Get(), {x2, r.y + px(75), r.right() - x2 - px(12), px(20)}, colors.dim);
        }
        const Rect& g = layout.weatherFooter;
        glyph(dc, b, L"\uE774", {g.x, g.y, px(18), g.h}, colors.dim);
        say(dc, b, L"Open-Meteo", fSmall.Get(), {g.x + px(26), g.y, g.w - px(26), g.h}, colors.dim);
        button(dc, b, kWeatherMore, layout.weatherMore, L"\uE712", true, false);
        button(dc, b, kWeatherGo, layout.weatherGo, L"\uE751", true, false);
    }

    // ---------- pictures ----------
    void onPictures() {
        bool redraw = false;
        for (auto& p : engine.takePictures()) {
            if (!open || !d2d) continue;
            ComPtr<ID2D1Bitmap1> bmp;
            if (!p.bgra.empty()) {
                ComPtr<ID2D1DeviceContext> dc;
                const auto props = D2D1::BitmapProperties1(D2D1_BITMAP_OPTIONS_NONE, D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));
                if (SUCCEEDED(d2d->CreateDeviceContext(D2D1_DEVICE_CONTEXT_OPTIONS_NONE, &dc)))
                    dc->CreateBitmap({UINT32(p.w), UINT32(p.h)}, p.bgra.data(), UINT32(p.w) * 4, &props, &bmp);
            }
            if (p.thumbnail) {
                if (p.key != previewKey) continue;
                thumb = bmp;
                thumbKey = p.key;
                thumbIsIcon = p.icon;
            } else icons[p.key] = bmp;
            redraw = true;
        }
        if (redraw && !closing) drawBody();
    }

    // ---------- actions ----------
    void openWeb(const std::wstring& url) { launch(url); hide(false); }

    Rect adminRect() const { return {layout.reveal.x, layout.reveal.y, layout.more.right() - layout.reveal.x, layout.reveal.h}; }

    void act(How how) {
        if (elevating) return;
        if (shown.weather) {
            std::wstring q;
            for (const wchar_t c : text) { if (c == L' ') q += L'+'; else if (!wcschr(L"&#%+?\"", c)) q += c; }
            openWeb(L"https://www.google.com/search?q=" + q);
            return;
        }
        if (calcRows() && selected == 0) { setClipboard(hwnd, shown.calc); hide(true); return; }
        const Item* it = itemAt(selected);
        if (!it) {
            getEverything();
            return;
        }
        const Item item = *it;
        if (SearchEngine::command(item)) {
            hide(true);
            if (onOpenPrevious) onOpenPrevious();
            return;
        }
        engine.opened(item);
        if (how == How::Admin && SearchEngine::canElevate(item)) {
            elevating = true;
            launchAsAdmin(hwnd, (item.app() ? L"shell:AppsFolder\\" : L"") + item.path, item.dir);
            return;
        }
        if (item.app()) launch(SearchEngine::webLink(item) ? item.path : L"shell:AppsFolder\\" + item.path);
        else if (how == How::Reveal) reveal(item.path);
        else if (SearchEngine::webLink(item)) launch(explorerExe(), L"\"" + item.path + L"\"");  // see webLinkIcon in search_engine.cpp
        else if (item.kind == Item::Kind::Folder) openFolder(item.path);
        else launch(item.path, {}, item.dir);
        hide(false);
    }

    void getEverything() {
        if (shown.answer.engine == search::EngineState::Missing) openWeb(L"https://www.voidtools.com/downloads/");
    }

    void copy() {
        if (shown.weather) {
            if (shown.forecast && shown.forecast->state == search::WeatherAnswer::State::Ok)
                setClipboard(hwnd, shown.forecast->place + L": " + degrees() + L"C, " + weatherText(shown.forecast->code));
        } else if (calcRows() && selected == 0) setClipboard(hwnd, shown.calc);
        else if (const Item* it = itemAt(selected)) setClipboard(hwnd, it->app() ? it->name : it->path);
    }

    void openEverything() {
        const std::wstring exe = SearchEngine::everythingExe();
        std::wstring q;
        for (const wchar_t c : text) { if (c == L'"') q += L"\"\"\""; else q += c; }  // Everything's own escape for a quote
        if (!exe.empty()) launch(exe, L"-search \"" + q + L"\"");
        hide(false);
    }

    void menu(const Rect& at) {
        const HMENU m = CreatePopupMenu();
        const Item* it = itemAt(selected);
        const bool file = it && !it->app();
        const auto add = [&](UINT cmd, const wchar_t* label) { AppendMenuW(m, MF_STRING, cmd, label); };
        if (shown.weather) {
            add(kMenuOpen, L"Open in the browser\tEnter");
            add(kMenuCopyPath, L"Copy\tCtrl+C");
        } else {
            add(kMenuOpen, L"Open\tEnter");
            if (it && SearchEngine::canElevate(*it)) add(kMenuAdmin, L"Run as administrator\tCtrl+Shift+Enter");
            if (file) add(kMenuReveal, L"Show in folder\tCtrl+Enter");
            if (file) add(kMenuCopyPath, L"Copy path\tCtrl+C");
            AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
            add(kMenuEverything, L"Search in Everything");
            add(kMenuForget, L"Forget what I opened");
        }
        POINT p{LONG(at.right()), LONG(at.bottom() + px(4))};
        toScreen(p);
        const int cmd = TrackPopupMenuEx(m, TPM_RETURNCMD | TPM_RIGHTALIGN | TPM_TOPALIGN, p.x, p.y, hwnd, nullptr);
        DestroyMenu(m);
        if (!open || closing) return;
        if (cmd == kMenuOpen) act(How::Open);
        else if (cmd == kMenuAdmin) act(How::Admin);
        else if (cmd == kMenuReveal) act(How::Reveal);
        else if (cmd == kMenuCopyPath) copy();
        else if (cmd == kMenuEverything) openEverything();
        else if (cmd == kMenuForget) engine.clearHistory();
    }

    // ---------- mouse ----------
    POINT panelOrigin() const { return {LONG(px(kMargin) + std::round((px(ui::kSearchWideW) - layout.w) / 2)), LONG(px(kMargin))}; }
    void toScreen(POINT& p) const { const POINT o = panelOrigin(); p.x += o.x; p.y += o.y; ClientToScreen(hwnd, &p); }

    int buttonAt(double x, double y) const {
        if (shown.weather) return layout.weatherMore.contains(x, y) ? kWeatherMore : layout.weatherGo.contains(x, y) ? kWeatherGo : -1;
        if (allRect.contains(x, y)) return kAll;
        const Item* it = layout.wide ? itemAt(selected) : nullptr;
        if (!it) return -1;
        if (layout.open.contains(x, y)) return kOpen;
        if (it->app()) return SearchEngine::canElevate(*it) && adminRect().contains(x, y) ? kAdmin : -1;
        return layout.reveal.contains(x, y) ? kReveal : layout.more.contains(x, y) ? kMore : -1;
    }

    int rowAt(double x, double y) const {
        if (calcRows() && layout.calc.contains(x, y)) return 0;
        for (std::size_t i = 0; i < layout.rows.size(); ++i)
            if (layout.rows[i].contains(x, y)) return int(i) + calcRows();
        return -1;
    }

    int charAt(double x) const {
        if (!barText || text.empty()) return 0;
        BOOL after = FALSE, inside = FALSE;
        DWRITE_HIT_TEST_METRICS h{};
        barText->HitTestPoint(float(x - layout.text.x + barScroll), float(layout.text.h / 2), &after, &inside, &h);
        return std::min(int(text.size()), int(h.textPosition + (after ? h.length : 0)));
    }
    int dragFrom = 0;

    void mouse(UINT msg, LPARAM lp) {
        const POINT o = panelOrigin();
        const double x = GET_X_LPARAM(lp) - o.x, y = GET_Y_LPARAM(lp) - o.y;
        if (msg == WM_MOUSEMOVE) {
            if (dragText) { SendMessageW(edit, EM_SETSEL, WPARAM(dragFrom), charAt(x)); refreshBar(); return; }
            if (!tracking) {
                TRACKMOUSEEVENT t{sizeof t, TME_LEAVE, hwnd, 0};
                tracking = TrackMouseEvent(&t) != FALSE;
            }
            setHot(buttonAt(x, y));
            return;
        }
        if (msg == WM_LBUTTONUP) {
            if (dragText) { dragText = false; ReleaseCapture(); }
            return;
        }
        if (x < 0 || y < 0 || x >= layout.w || y >= layout.h) { hide(true); return; }  // the shadow is outside
        if (y < layout.barH) {
            dragText = true;
            dragFrom = charAt(x);
            SetCapture(hwnd);
            SendMessageW(edit, EM_SETSEL, WPARAM(dragFrom), msg == WM_LBUTTONDBLCLK ? 0 : dragFrom);
            if (msg == WM_LBUTTONDBLCLK) { SendMessageW(edit, EM_SETSEL, 0, -1); dragText = false; ReleaseCapture(); }
            refreshBar();
            return;
        }
        switch (buttonAt(x, y)) {
        case kOpen: case kWeatherGo: act(How::Open); return;
        case kAdmin: act(How::Admin); return;
        case kReveal: act(How::Reveal); return;
        case kMore: menu(layout.more); return;
        case kWeatherMore: menu(layout.weatherMore); return;
        case kAll: openEverything(); return;
        }
        if (layout.message.contains(x, y)) { getEverything(); return; }
        const int row = rowAt(x, y);
        if (row < 0) return;
        const bool again = row == selected && msg == WM_LBUTTONDBLCLK;
        moved = true;
        if (row != selected) choose(row);
        if (again || !layout.wide) act(How::Open);  // the wide panel has a preview: the first click only shows it
    }

    void setHot(int b) {
        if (b == hot) return;
        hot = b;
        drawBody();
    }

    // ---------- keyboard ----------
    void deleteWord() {
        DWORD from = 0, to = 0;
        SendMessageW(edit, EM_GETSEL, WPARAM(&from), LPARAM(&to));
        if (from == to) {
            while (from > 0 && iswspace(text[from - 1])) --from;
            while (from > 0 && !iswspace(text[from - 1])) --from;
            SendMessageW(edit, EM_SETSEL, from, to);
        }
        SendMessageW(edit, EM_REPLACESEL, TRUE, LPARAM(L""));
    }

    // true: done with it, the edit control does not see it.
    bool key(WPARAM vk) {
        const bool ctrl = GetKeyState(VK_CONTROL) < 0;
        switch (vk) {
        case VK_ESCAPE: hide(true); return true;
        case VK_RETURN: act(!ctrl ? How::Open : GetKeyState(VK_SHIFT) < 0 ? How::Admin : How::Reveal); return true;
        case VK_TAB: return true;
        case VK_UP: case VK_DOWN:
            if (rowCount() > 0) { moved = true; choose(selected + (vk == VK_UP ? -1 : 1)); }
            return true;
        case 'A': if (ctrl) { SendMessageW(edit, EM_SETSEL, 0, -1); refreshBar(); } return ctrl;
        case VK_BACK: if (ctrl) deleteWord(); return ctrl;
        case 'C': {
            DWORD from = 0, to = 0;
            SendMessageW(edit, EM_GETSEL, WPARAM(&from), LPARAM(&to));
            if (!ctrl || from != to) return false;
            copy();
            return true;
        }
        }
        return false;
    }

    static LRESULT CALLBACK editProc(HWND w, UINT msg, WPARAM wp, LPARAM lp, UINT_PTR, DWORD_PTR ref) {
        auto* self = reinterpret_cast<Impl*>(ref);
        switch (msg) {
        case WM_NCHITTEST: return HTTRANSPARENT;  // the panel places the caret: the fonts differ
        case WM_KEYDOWN:
            if (self->key(wp)) return 0;
            break;
        case WM_CHAR:
            if (wp < 32 && wp != 8 && wp != 22 && wp != 24 && wp != 26 && wp != 3) return 0;  // no beep for Enter, Esc, Ctrl+A
            if (wp == 127) return 0;  // Ctrl+Backspace, done in key()
            break;
        }
        const LRESULT r = DefSubclassProc(w, msg, wp, lp);
        if (msg == WM_KEYDOWN || msg == WM_CHAR || msg == WM_KEYUP) {
            DWORD from = 0, to = 0;
            SendMessageW(w, EM_GETSEL, WPARAM(&from), LPARAM(&to));
            if (std::exchange(self->selKnown, std::pair(from, to)) != std::pair(from, to)) self->refreshBar();
        }
        return r;
    }
    std::pair<DWORD, DWORD> selKnown;

    static LRESULT CALLBACK wndProc(HWND w, UINT msg, WPARAM wp, LPARAM lp) {
        if (msg == WM_NCCREATE) SetWindowLongPtrW(w, GWLP_USERDATA, LONG_PTR(reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams));
        auto* self = reinterpret_cast<Impl*>(GetWindowLongPtrW(w, GWLP_USERDATA));
        return self && self->hwnd == w ? self->onMessage(msg, wp, lp) : DefWindowProcW(w, msg, wp, lp);
    }

    LRESULT onMessage(UINT msg, WPARAM wp, LPARAM lp) {
        switch (msg) {
        case frame_pacer::kMsgFrame: step(); return 0;
        case SearchEngine::kMsgAnswer: onAnswer(); return 0;
        case SearchEngine::kMsgPicture: onPictures(); return 0;
        case kMsgElevated:
            if (elevating) hide(false);
            return 0;
        case SearchEngine::kMsgWeather: {
            auto a = engine.takeWeather();
            if (open && !closing && shown.weather && a.id == id) { shown.forecast = std::move(a); choose(0); }
            return 0;
        }
        case WM_COMMAND:
            if (HIWORD(wp) == EN_CHANGE && HWND(lp) == edit) textChanged();
            return 0;
        case WM_ACTIVATE:
            if (LOWORD(wp) == WA_INACTIVE) hide(false);
            else SetFocus(edit);
            return 0;
        case WM_SETFOCUS: SetFocus(edit); return 0;
        case WM_TIMER:
            if (wp == kTimerCaret) { if (caret) caret.Opacity(caret.Opacity() > .5f ? 0.f : 1.f); return 0; }
            KillTimer(hwnd, wp);
            if (wp == kTimerPreview) { if (const Item* it = itemAt(selected)) engine.picture(*it, int(px(320)), true); }
            else if (wp == kTimerWeather) engine.weather(weatherPlace, id);
            return 0;
        case WM_MOUSEMOVE: case WM_LBUTTONDOWN: case WM_LBUTTONUP: case WM_LBUTTONDBLCLK:
            if (open && !closing) mouse(msg, lp);
            return 0;
        case WM_MOUSELEAVE:
            tracking = false;
            setHot(-1);
            return 0;
        case WM_MOUSEWHEEL:
            if (open && !closing && rowCount() > 0) { moved = true; choose(selected + (GET_WHEEL_DELTA_WPARAM(wp) > 0 ? -1 : 1)); }
            return 0;
        case WM_DPICHANGED:
            if (HIWORD(wp) / 96.0 == scale) return 0;  // late news of show(): it opened on another monitor than the last time
            [[fallthrough]];
        case WM_DISPLAYCHANGE: hide(false); return 0;
        case WM_CLOSE: hide(true); return 0;
        }
        return DefWindowProcW(hwnd, msg, wp, lp);
    }
};

SearchPanel::SearchPanel() = default;
SearchPanel::~SearchPanel() { if (impl_) impl_->destroy(); }

void SearchPanel::configure(HINSTANCE inst, bool on, std::function<void()> onClosed, std::function<void()> onOpenPrevious) {
    if (!on) {
        if (impl_) impl_->destroy();
        impl_.reset();
        return;
    }
    if (impl_) return;
    impl_ = std::make_unique<Impl>();
    impl_->inst = inst;
    impl_->onClosed = std::move(onClosed);
    impl_->onOpenPrevious = std::move(onOpenPrevious);
    if (impl_->create()) return;
    impl_->destroy();
    impl_.reset();
}

void SearchPanel::toggle() {
    if (!impl_) return;
    if (visible()) impl_->hide(true);
    else impl_->show();
}

void SearchPanel::hide() { if (impl_) impl_->hide(true); }
bool SearchPanel::visible() const { return impl_ && impl_->open && !impl_->closing; }

}  // namespace mc
