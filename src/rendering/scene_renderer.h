#pragma once
// GPU chrome of the overview, drawn with Direct2D into DirectComposition surfaces. Static content
// (wallpaper backdrop, labels, desktop strip, focus ring) is rasterized once when it changes; every
// frame only sets offsets, transforms and opacity. Window thumbnails are above all of this: as visuals in
// cardLayer_ (ADR-011), or drawn by DWM.
// Owned and used by the compositor thread only.
#include <windows.h>
#include <d2d1_1.h>
#include <d3d11.h>
#include <dcomp.h>
#include <dwrite.h>
#include <wincodec.h>
#include <wrl/client.h>

#include <cmath>
#include <string>
#include <vector>

#include "core/geometry.h"
#include "preview/thumbnail.h"
#include "ui/traffic_lights.h"

namespace mc {

using Microsoft::WRL::ComPtr;

struct BackdropSpec {
    Rect monitor;            // full monitor rect, overlay coordinates
    std::wstring wallpaper;  // image file; empty = solid color
    COLORREF color = 0;      // used when there is no image or it fails to load
    bool operator==(const BackdropSpec&) const = default;
};

struct BackdropStyle {
    double dim = 0.55;          // black over the wallpaper, 0..1
    bool blur = false;
    double blurIntensity = 0;   // 0..1
    double parallax = 0.25;     // fraction of the monitor width the backdrop can shift
    bool operator==(const BackdropStyle&) const = default;
};

struct StripContent {
    Rect band;                       // overlay coordinates
    std::vector<Rect> tiles;         // overlay coordinates
    std::vector<std::wstring> names;
    Rect plus;                       // empty = no button
    std::vector<Rect> closes;        // "remove desktop" buttons, one per tile (empty = none)
    int hot = -1;                    // tile under the mouse: shows its close button
    int drop = -1;                   // tile a dragged card would go to: highlighted; tiles.size() = the "+" button
    int current = -1;
    float dpiScale = 1.0f;
    bool operator==(const StripContent&) const = default;
};

class SceneRenderer {
public:
    struct Label {
        ComPtr<IDCompositionVisual2> visual;
        ComPtr<IDCompositionVisual3> visual3;
        float w = 0, h = 0;
        float groupW = 0;  // width of icon + title, centered in w
        // What it was drawn from: the same inputs need no new drawing.
        std::wstring title;
        HICON icon = nullptr;
        float dpiScale = 0, slotW = 0;
        bool cut = false;  // the title did not fit

        bool shows(const std::wstring& t, HICON i, float dpi) const { return visual && title == t && icon == i && dpiScale == dpi; }
        bool fits(float width) const { return groupW <= width + 1 && (!cut || std::abs(width - slotW) < 1); }
    };

    bool init(HWND overlay, int width, int height);
    void reset();
    bool ready() const { return device_ != nullptr; }
    ThumbnailLayer thumbnailLayer() const { return {device_.Get(), cardLayer_.Get()}; }  // valid until the next init()/reset()

    // Static content; each call is cheap when its inputs did not change.
    void setBackdrops(const std::vector<BackdropSpec>& specs, const BackdropStyle& style);
    void setStrip(const StripContent& strip);  // a change of `hot`, `drop` or `current` alone does not redraw
    // Close button of the hovered card (overlay coordinates; empty = hidden), brighter while the mouse is on it.
    void setCardClose(const Rect& r, float dpiScale);  // rasterize the close button of a card for this size
    Label createLabel(const std::wstring& title, HICON icon, float width, float height, float dpiScale);
    void destroyLabel(Label& label);
    void parkLabel(Label& label);    // off screen, kept for the next open
    void unparkLabel(Label& label);  // back, still invisible
    // Parts of the screen that can show the bare wallpaper (placeBackdrop's `bare`): where every window has a card.
    // The Focus Dimmer's veil covers the same areas.
    void setBareAreas(const std::vector<Rect>& areas);
    // Black over the bare areas that stands in for the Focus Dimmer while the overview comes and goes: it darkens
    // everything below `card` (a thumbnail visual; null = above every card), the card itself and the ones above stay bright.
    void setVeilBelow(IDCompositionVisual2* card);
    void placeVeil(double opacity);
    void setFocusChrome(const Rect& cardRect, float dpiScale);  // rasterize ring + shadow for this size
    // Close/minimize/zoom circles. `hot` = hovered button (-1 none); glyphs show while any is hot.
    void setTrafficLights(const TrafficLights& tl, float dpiScale, int hot);
    // Spotlight-style search pill for Type-to-Filter. Empty `text` hides and frees the surface immediately.
    void setSearchPill(const std::wstring& text, const Rect& monitor, float dpiScale);

    // Per-frame properties.
    // page: which desktop is shown, counted in desktops; between two whole numbers their pictures drift and cross-fade.
    // bare: opacity of the wallpaper that hides the windows in the bare areas.
    void placeBackdrop(double presence, double page, double bare);
    // `rest`: where the card is going to stay. The label lands on whole pixels there (sharp text) and moves in sub-pixels.
    void placeLabel(Label& label, const Rect& cardRect, const Rect& rest, double opacity, float gap);
    void placeFocus(const Rect& cardRect, double opacity);
    void placeTraffic(double opacity);
    void placeCardClose(const Rect& r, double presence, double hot);  // both 0..1; hot = the mouse is on it
    void placeStrip(double presence, double ringX, double shiftX);  // shiftX: the whole strip, while its tiles make room
    double stripTileX(int index) const;  // ring x for tile `index` (overlay coordinates)
    bool commit();                       // false = device lost; call init() again
    bool frameStatistics(DCOMPOSITION_FRAME_STATISTICS& s) const { return device_ && SUCCEEDED(device_->GetFrameStatistics(&s)); }
    void waitForCommit();                // until DWM has taken over the last commit
    void trim();                         // after the overview closed: release driver scratch memory

private:
    struct Backdrop {
        BackdropSpec spec;
        ComPtr<IDCompositionVisual2> container;               // clipped to the monitor
        ComPtr<IDCompositionVisual2> outgoing, incoming;      // same surface, crossfaded during a slide
        ComPtr<IDCompositionVisual3> outgoing3, incoming3;
        ComPtr<IDCompositionVisual2> bare;                    // below them: the wallpaper, not dimmed, clipped to the bare area
        ComPtr<IDCompositionVisual3> bare3;
        bool hasBareArea = false;
        ComPtr<IDCompositionSurface> surface;
        float overscan = 0;  // physical px on each side
    };

    ComPtr<ID2D1Bitmap1> loadImage(const std::wstring& path, UINT w, UINT h, bool cover);
    ComPtr<ID2D1Bitmap1> iconBitmap(HICON icon);
    ComPtr<IDCompositionSurface> beginSurface(UINT w, UINT h, ComPtr<ID2D1DeviceContext>& dc, bool opaque = false);
    bool endSurface(IDCompositionSurface* s);
    ComPtr<IDCompositionVisual2> visual(IDCompositionVisual2* parent);
    void placeStripClose();  // shows the close button on strip_.hot, hides it otherwise

    HWND overlay_ = nullptr;
    ComPtr<ID3D11Device> d3d_;
    ComPtr<ID2D1Factory1> d2dFactory_;
    ComPtr<ID2D1Device> d2d_;
    ComPtr<IDWriteFactory> dwrite_;
    ComPtr<IWICImagingFactory> wic_;
    ComPtr<IDCompositionDesktopDevice> device_;
    ComPtr<IDCompositionTarget> target_;
    ComPtr<IDCompositionVisual2> root_, backdropLayer_, focusLayer_, labelLayer_, trafficLayer_, stripLayer_, cardLayer_, controlLayer_;

    std::vector<Backdrop> backdrops_;
    BackdropStyle style_;
    ComPtr<IDCompositionSurface> veilSurface_;  // a few black pixels, stretched over each area
    std::vector<ComPtr<IDCompositionVisual2>> veil_;
    std::vector<ComPtr<IDCompositionVisual3>> veil3_;
    std::vector<Rect> veilAreas_;
    ComPtr<IDWriteTextFormat> labelFormat_;
    float labelFormatScale_ = 0;

    ComPtr<IDCompositionVisual2> focus_;
    ComPtr<IDCompositionVisual3> focus3_;
    Rect focusRaster_;   // card size the focus chrome was rasterized for
    float focusMargin_ = 0;

    ComPtr<IDCompositionVisual2> traffic_;
    ComPtr<IDCompositionVisual3> traffic3_;
    Rect trafficRaster_;  // zone the circles were rasterized for
    int trafficHot_ = -2;
    float trafficDpi_ = 0;

    StripContent strip_;
    ComPtr<ID2D1Bitmap1> stripPreview_;  // wallpaper at tile size
    std::wstring stripPreviewPath_;
    ComPtr<IDCompositionVisual2> stripVisual_, stripRing_, stripClose_, stripDrop_, stripDropPlus_;
    ComPtr<IDCompositionVisual3> stripVisual3_, stripClose3_, stripDrop3_, stripDropPlus3_;
    ComPtr<IDCompositionVisual2> cardClose_;   // built on first use, rebuilt when its size changes
    ComPtr<IDCompositionVisual3> cardCloseLook_[2];  // at rest; under the mouse, on top of it
    float cardClosePad_ = 0;                         // room for the shadow
    UINT cardCloseSize_ = 0;
    float stripRingPad_ = 0;
    ComPtr<IDCompositionVisual2> searchPill_;
    std::wstring searchPillText_;
};

}  // namespace mc
