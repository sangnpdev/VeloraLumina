#include "app/glass_panel.h"

#include <DispatcherQueue.h>
#include <d2d1effects.h>
#include <dwmapi.h>
#include <initguid.h>
#include <oleacc.h>
#include <uiautomation.h>
#include <windows.graphics.effects.interop.h>
#include <winrt/Windows.Graphics.DirectX.h>
#include <winrt/Windows.Graphics.Effects.h>

#include <algorithm>
#include <array>
#include <cmath>

#include "core/windows_build.h"

namespace mc {

namespace abi = ABI::Windows::UI::Composition;
namespace wfn = winrt::Windows::Foundation::Numerics;
namespace wge = winrt::Windows::Graphics::Effects;
namespace awge = ABI::Windows::Graphics::Effects;

D2D1_COLOR_F rgba(int r, int g, int b, float a) { return {float(r) / 255.f, float(g) / 255.f, float(b) / 255.f, a}; }

D2D1_RECT_F toRc(const Rect& r) { return {float(r.x), float(r.y), float(r.right()), float(r.bottom())}; }
D2D1_ROUNDED_RECT toRr(const Rect& r, double rad) { return {toRc(r), float(rad), float(rad)}; }
winrt::Windows::UI::Color toUi(const D2D1_COLOR_F& c) {
    const auto b = [](float v) { return std::uint8_t(std::lround(v * 255.f)); };
    return {b(c.a), b(c.r), b(c.g), b(c.b)};
}

namespace {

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

}  // namespace

void makeLiveRegion(HWND label) {
    ComPtr<IAccPropServices> props;
    if (FAILED(CoCreateInstance(CLSID_AccPropServices, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&props)))) return;
    VARIANT polite{};
    polite.vt = VT_I4;
    polite.lVal = Polite;
    props->SetHwndProp(label, DWORD(OBJID_CLIENT), CHILDID_SELF, LiveSetting_Property_GUID, polite);
}

double GlassPanel::now() {
    static const double freq = [] { LARGE_INTEGER f; QueryPerformanceFrequency(&f); return double(f.QuadPart); }();
    LARGE_INTEGER c;
    QueryPerformanceCounter(&c);
    return double(c.QuadPart) / freq;
}

bool GlassPanel::reduced() {
    BOOL on = TRUE;
    SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &on, 0);
    return !on;
}

void GlassPanel::buildGlass(HWND hwnd) {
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
    frame = compositor.CreateShapeVisual();
    for (const auto& v : {glass, tint}) v.RelativeSizeAdjustment({1.f, 1.f});
    clipShape = compositor.CreateRoundedRectangleGeometry();
    frameShape = compositor.CreateRoundedRectangleGeometry();
    panel.Clip(compositor.CreateGeometricClip(clipShape));
    frameLine = compositor.CreateSpriteShape(frameShape);
    frame.Shapes().Append(frameLine);
    for (const auto& v : std::initializer_list<wuc::Visual>{glass, tint, frame}) panel.Children().InsertAtTop(v);
    stage.Children().InsertAtTop(shadow);
    stage.Children().InsertAtTop(panel);
    root.Children().InsertAtTop(stage);
    target.Root(root);
}

void GlassPanel::dropGlass() {
    frameLine = nullptr;
    clipShape = frameShape = nullptr;
    frame = nullptr;
    shadow = glass = tint = nullptr;
    root = stage = panel = nullptr;
    graphics = nullptr;
    target = nullptr;
    compositor = nullptr;
    d2d.Reset();
    d3d.Reset();
    builtScale = 0;
}

wuc::CompositionDrawingSurface GlassPanel::makeSurface(double w, double h) const {
    return graphics.CreateDrawingSurface({float(w), float(h)}, winrt::Windows::Graphics::DirectX::DirectXPixelFormat::B8G8R8A8UIntNormalized,
                                         winrt::Windows::Graphics::DirectX::DirectXAlphaMode::Premultiplied);
}

// White light along a line across the panel. from, to: parts of its size; stops: place and opacity.
wuc::CompositionBrush GlassPanel::shine(wfn::float2 from, wfn::float2 to, std::initializer_list<std::pair<float, float>> stops) const {
    const auto b = compositor.CreateLinearGradientBrush();
    b.StartPoint(from);
    b.EndPoint(to);
    for (const auto& [at, alpha] : stops) b.ColorStops().Append(compositor.CreateColorGradientStop(at, toUi(rgba(255, 255, 255, alpha))));
    return b;
}

bool GlassPanel::prepareGlass(HWND hwnd) {
    light = personalize(L"AppsUseLightTheme") != 0;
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
    if (builtScale == scale) return false;
    builtScale = scale;
    const float line = float(std::max(1.0, px(1)));
    frameLine.StrokeThickness(line);
    const double r = px(kGlassRadius);
    clipShape.CornerRadius({float(r), float(r)});
    frameShape.CornerRadius({float(r - line / 2), float(r - line / 2)});
    frameShape.Offset({line / 2, line / 2});
    drawShadow();
    return true;
}

void GlassPanel::placeGlass(double x, double y, double w, double h, double alpha, double grow) const {
    const float fw = float(w), fh = float(h);
    stage.Offset({float(x), float(y), 0.f});
    stage.CenterPoint({fw / 2, fh / 2, 0.f});
    const float s = float(0.965 + 0.035 * grow);
    stage.Scale({s, s, 1.f});
    stage.Opacity(float(alpha));
    panel.Size({fw, fh});
    clipShape.Size({fw, fh});
    const float line = frameLine.StrokeThickness();
    frame.Size({fw, fh});
    frameShape.Size({fw - line, fh - line});
    shadow.Size({float(w + 2 * px(kGlassMargin)), float(h + 2 * px(kGlassMargin))});
}

void GlassPanel::drawShadow() {
    const double m = px(kGlassMargin), r = px(kGlassRadius), side = 2 * (m + r) + px(8);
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

}  // namespace mc
