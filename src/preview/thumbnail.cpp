#include "preview/thumbnail.h"

#include <d2d1_1helper.h>

#include <algorithm>
#include <cmath>
#include <utility>

#include "core/windows_build.h"
#include "diagnostics/log.h"

namespace mc {

namespace {

constexpr DWORD kAllowedBuild = 26200;  // add a build only after experiments/visual-thumbnail passes on it

// DwmpCreateSharedThumbnailVisual. Exported without a name; the ordinal is part of what the allow-list covers.
constexpr WORD kCreateVisualOrdinal = 147;
constexpr DWORD kTnpEnable3D = 0x4000000;
using CreateVisualFn = HRESULT(WINAPI*)(HWND dest, HWND source, DWORD flags, DWM_THUMBNAIL_PROPERTIES* props, void* dcompDevice, void** visual,
                                        HTHUMBNAIL* id);

CreateVisualFn createVisualFn() {
    static const CreateVisualFn fn = windowsBuild() == kAllowedBuild
        ? reinterpret_cast<CreateVisualFn>(GetProcAddress(GetModuleHandleW(L"dwmapi.dll"), MAKEINTRESOURCEA(kCreateVisualOrdinal)))
        : nullptr;
    return fn;
}

}  // namespace

bool thumbnailVisualsSupported() { return createVisualFn() != nullptr; }

void Thumbnail::swap(Thumbnail& o) noexcept {
    std::swap(h_, o.h_);
    std::swap(source_, o.source_);
    std::swap(srcRect_, o.srcRect_);
    std::swap(sourceInWindow_, o.sourceInWindow_);
    std::swap(sourceSize_, o.sourceSize_);
    std::swap(last_, o.last_);
    std::swap(applied_, o.applied_);
    visual_.Swap(o.visual_);
    parent_.Swap(o.parent_);
    visual3_.Swap(o.visual3_);
    std::swap(base_, o.base_);
    std::swap(lastDest_, o.lastDest_);
    std::swap(lastOpacity_, o.lastOpacity_);
    std::swap(clipped_, o.clipped_);
}

Thumbnail& Thumbnail::operator=(Thumbnail&& o) noexcept {
    if (this != &o) {
        reset();
        swap(o);
    }
    return *this;
}

void Thumbnail::cropToSource(const RECT& sourceInWindow) {
    srcRect_ = {};
    SIZE size{};
    if (IsRectEmpty(&sourceInWindow) || FAILED(DwmQueryThumbnailSourceSize(h_, &size)) || size.cx <= 0 || size.cy <= 0) return;
    // DWM reports the size without the invisible resize borders, but the crop is measured from the window's corner.
    const double sx = double(size.cx) / (sourceInWindow.right - sourceInWindow.left), sy = double(size.cy) / (sourceInWindow.bottom - sourceInWindow.top);
    srcRect_ = {LONG(std::lround(sourceInWindow.left * sx)), LONG(std::lround(sourceInWindow.top * sy)),
                LONG(std::lround(sourceInWindow.right * sx)), LONG(std::lround(sourceInWindow.bottom * sy))};
}

bool Thumbnail::create(HWND dest, HWND source, const RECT& sourceInWindow, const ThumbnailLayer& layer) {
    reset();
    source_ = source;
    sourceInWindow_ = sourceInWindow;
    if (layer.device && createVisual(dest, layer)) {
        cropToSource(sourceInWindow);
        if (!IsRectEmpty(&srcRect_)) {
            DWM_THUMBNAIL_PROPERTIES p{};
            p.dwFlags = DWM_TNP_RECTDESTINATION | DWM_TNP_RECTSOURCE | kTnpEnable3D;
            p.rcSource = srcRect_;
            base_ = {srcRect_.right - srcRect_.left, srcRect_.bottom - srcRect_.top};
            p.rcDestination = {0, 0, base_.cx, base_.cy};
            if (log::check(DwmUpdateThumbnailProperties(h_, &p), "DwmUpdateThumbnailProperties(visual crop)")) return true;
        } else {
            return true;
        }
        reset();  // fall back below
    }
    if (!log::check(DwmRegisterThumbnail(dest, source, &h_), "DwmRegisterThumbnail")) { h_ = nullptr; return false; }
    cropToSource(sourceInWindow);
    return true;
}

bool Thumbnail::createVisual(HWND dest, const ThumbnailLayer& layer) {
    const CreateVisualFn fn = createVisualFn();
    RECT wr{};
    if (!fn || !GetWindowRect(source_, &wr) || IsRectEmpty(&wr)) return false;
    DWM_THUMBNAIL_PROPERTIES p{};
    p.dwFlags = DWM_TNP_RECTDESTINATION | DWM_TNP_OPACITY | DWM_TNP_VISIBLE | DWM_TNP_SOURCECLIENTAREAONLY | kTnpEnable3D;
    p.rcDestination = {0, 0, wr.right - wr.left, wr.bottom - wr.top};
    p.opacity = 255;
    p.fVisible = TRUE;
    if (!log::check(fn(dest, source_, 2, &p, layer.device, reinterpret_cast<void**>(visual_.GetAddressOf()), &h_), "DwmpCreateSharedThumbnailVisual") ||
        !visual_ || !h_ || FAILED(visual_.As(&visual3_))) {
        visual_.Reset(); visual3_.Reset();
        h_ = nullptr;
        return false;
    }
    SIZE size{};
    if (SUCCEEDED(DwmQueryThumbnailSourceSize(h_, &size)) && size.cx > 0 && size.cy > 0 && (size.cx != p.rcDestination.right || size.cy != p.rcDestination.bottom)) {
        // Minimized or DPI-virtualized: the picture has another size than the window rect.
        p.rcDestination = {0, 0, size.cx, size.cy};
        log::check(DwmUpdateThumbnailProperties(h_, &p), "DwmUpdateThumbnailProperties(visual size)");
    }
    base_ = {p.rcDestination.right, p.rcDestination.bottom};
    sourceSize_ = size;
    visual_->SetBitmapInterpolationMode(DCOMPOSITION_BITMAP_INTERPOLATION_MODE_LINEAR);
    visual_->SetBorderMode(DCOMPOSITION_BORDER_MODE_SOFT);  // anti-aliased edges at sub-pixel positions
    visual3_->SetOpacity(0.0f);                             // until the first update
    parent_ = layer.parent;
    if (!log::check(parent_->AddVisual(visual_.Get(), FALSE, nullptr), "AddVisual(thumbnail)")) { reset(); return false; }
    return true;
}

bool Thumbnail::reusableFor(HWND source, const RECT& sourceInWindow) const {
    SIZE size{};
    return visual_ && source_ == source && EqualRect(&sourceInWindow_, &sourceInWindow) && SUCCEEDED(DwmQueryThumbnailSourceSize(h_, &size)) &&
           size.cx == sourceSize_.cx && size.cy == sourceSize_.cy;
}

bool Thumbnail::raise() {
    return visual_ && SUCCEEDED(parent_->RemoveVisual(visual_.Get())) && SUCCEEDED(parent_->AddVisual(visual_.Get(), FALSE, nullptr));
}

bool Thumbnail::update(const Rect& dest, double opacity, const Rect& within) {
    if (!h_) return false;
    if (visual_) {
        const bool cut = !within.empty() && dest.w > 0 && (dest.x < within.x || dest.right() > within.right());
        if (cut) {
            const double left = std::max(dest.x, within.x) - dest.x, right = std::min(dest.right(), within.right()) - dest.x, k = base_.cx / dest.w;
            if (right <= left) opacity = 0.0;
            else visual_->SetClip(D2D1::RectF(float(left * k), 0.f, float(right * k), float(base_.cy)));  // scaled together with the picture
        } else if (clipped_) {
            visual_->SetClip(static_cast<IDCompositionClip*>(nullptr));
        }
        clipped_ = cut;
        if (dest != lastDest_ || opacity != lastOpacity_) {
            visual_->SetTransform(D2D1::Matrix3x2F(float(dest.w / base_.cx), 0.f, 0.f, float(dest.h / base_.cy), float(dest.x), float(dest.y)));
            visual3_->SetOpacity(float(std::clamp(opacity, 0.0, 1.0)));
            lastDest_ = dest;
            lastOpacity_ = opacity;
        }
        return true;
    }
    if (!within.empty() && (dest.cx() < within.x || dest.cx() > within.right())) opacity = 0.0;
    DWM_THUMBNAIL_PROPERTIES p{};
    p.dwFlags = DWM_TNP_RECTDESTINATION | DWM_TNP_OPACITY | DWM_TNP_VISIBLE | DWM_TNP_SOURCECLIENTAREAONLY;
    p.rcDestination = {LONG(std::lround(dest.x)), LONG(std::lround(dest.y)), LONG(std::lround(dest.right())), LONG(std::lround(dest.bottom()))};
    p.opacity = BYTE(std::lround(std::clamp(opacity, 0.0, 1.0) * 255.0));
    p.fVisible = p.opacity > 0 && !dest.empty();
    p.fSourceClientAreaOnly = FALSE;
    if (!IsRectEmpty(&srcRect_)) {
        p.dwFlags |= DWM_TNP_RECTSOURCE;
        p.rcSource = srcRect_;
    }
    // Each call is a synchronous round trip to DWM; skip it when nothing visible changed.
    if (applied_ && EqualRect(&p.rcDestination, &last_.rcDestination) && p.opacity == last_.opacity && p.fVisible == last_.fVisible)
        return true;
    // Fails with E_INVALIDARG/DWM_E_* once the source window is gone; caller handles removal.
    if (FAILED(DwmUpdateThumbnailProperties(h_, &p))) return false;
    last_ = p;
    applied_ = true;
    return true;
}

void Thumbnail::reset() {
    if (visual_) {
        if (parent_) parent_->RemoveVisual(visual_.Get());  // gone with the next Commit()
        visual3_.Reset(); visual_.Reset(); parent_.Reset();  // the visual owns the thumbnail
    } else if (h_) {
        const HRESULT hr = DwmUnregisterThumbnail(h_);
        // DWM already dropped the thumbnail if the source window is gone; that failure is expected.
        if (IsWindow(source_)) log::check(hr, "DwmUnregisterThumbnail");
    }
    h_ = nullptr;
    srcRect_ = {};
    applied_ = false;
    lastOpacity_ = -1.0;
}

}  // namespace mc
