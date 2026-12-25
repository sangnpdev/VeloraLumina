#pragma once
// The glass of the search panel and the app switcher: a rounded sheet with a shadow that shows what is behind it, blurred, in a
// Windows.UI.Composition tree on a window without a redirection bitmap. Physical pixels; everything on the window's thread.
// Its functions throw winrt::hresult_error (the GPU can go away at any time): the panel then drops the scene and closes.
#include <windows.h>

#include <d2d1_1.h>
#include <d3d11.h>
#include <dwrite.h>
#include <unknwn.h>
#include <windows.ui.composition.interop.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Foundation.Numerics.h>
#include <winrt/Windows.System.h>
#include <winrt/Windows.UI.Composition.Desktop.h>
#include <winrt/Windows.UI.Composition.h>
#include <winrt/Windows.UI.h>
#include <wrl/client.h>

#include <initializer_list>
#include <utility>

#include "core/geometry.h"

namespace mc {

using Microsoft::WRL::ComPtr;
namespace wuc = winrt::Windows::UI::Composition;

constexpr double kGlassMargin = 64;  // around the panel, for its shadow
constexpr double kGlassRadius = 24;

struct Colors {
    D2D1_COLOR_F text, dim, line, selection, selectionText, strong, strongText, card, tint, border;
};
D2D1_COLOR_F rgba(int r, int g, int b, float a);
D2D1_RECT_F toRc(const Rect& r);
D2D1_ROUNDED_RECT toRr(const Rect& r, double rad);
winrt::Windows::UI::Color toUi(const D2D1_COLOR_F& c);
void makeLiveRegion(HWND label);  // screen readers say its text when it changes

struct GlassPanel {
    double scale = 1;  // set before prepareGlass()
    bool light = false, glassOn = false;
    Colors colors{};

    ComPtr<ID3D11Device> d3d;
    ComPtr<ID2D1Factory1> d2dFactory;
    ComPtr<ID2D1Device> d2d;
    ComPtr<IDWriteFactory> dwrite;
    winrt::Windows::System::DispatcherQueueController queue{nullptr};
    wuc::Compositor compositor{nullptr};
    wuc::Desktop::DesktopWindowTarget target{nullptr};
    wuc::CompositionGraphicsDevice graphics{nullptr};
    wuc::ContainerVisual root{nullptr}, stage{nullptr}, panel{nullptr};
    wuc::SpriteVisual shadow{nullptr}, glass{nullptr}, tint{nullptr};
    wuc::ShapeVisual frame{nullptr};  // the topmost child of `panel`: contents go below it
    wuc::CompositionRoundedRectangleGeometry clipShape{nullptr}, frameShape{nullptr};
    wuc::CompositionSpriteShape frameLine{nullptr};
    double builtScale = 0;

    double px(double d) const { return std::round(d * scale); }
    static double now();
    static bool reduced();  // Windows' animations are off

    void buildGlass(HWND hwnd);
    void dropGlass();
    // The theme, and what depends on the scale of the screen. True: that is new, and the contents have to be made again too.
    bool prepareGlass(HWND hwnd);
    // x, y: of the panel in the window. grow: 0 to 1 while it appears.
    void placeGlass(double x, double y, double w, double h, double alpha, double grow) const;

    wuc::CompositionDrawingSurface makeSurface(double w, double h) const;
    template <class F> void draw(const wuc::CompositionDrawingSurface& s, F paint) {
        const auto interop = s.as<ABI::Windows::UI::Composition::ICompositionDrawingSurfaceInterop>();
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


private:
    wuc::CompositionBrush shine(winrt::Windows::Foundation::Numerics::float2 from, winrt::Windows::Foundation::Numerics::float2 to,
                                std::initializer_list<std::pair<float, float>> stops) const;
    void drawShadow();
};

}  // namespace mc
