#pragma once
#include <windows.h>
#include <dcomp.h>
#include <dwmapi.h>
#include <wrl/client.h>

#include "core/geometry.h"

namespace mc {

// True when thumbnails can be DirectComposition visuals here: an undocumented dwmapi export, so only on
// allow-listed Windows builds (ADR-011).
bool thumbnailVisualsSupported();

// Parent for thumbnails that are composition visuals. A null device means plain DWM thumbnails.
struct ThumbnailLayer {
    IDCompositionDevice2* device = nullptr;
    IDCompositionVisual2* parent = nullptr;
};

// RAII owner of one live window preview. Move-only. Must be used on a single thread.
// Either a composition visual (sub-pixel position, shown by the next Commit() together with everything else) or,
// as the fallback, a plain DWM thumbnail (whole pixels, one round trip to DWM per update, above all visuals).
class Thumbnail {
public:
    Thumbnail() = default;
    ~Thumbnail() { reset(); }
    Thumbnail(Thumbnail&& o) noexcept { swap(o); }
    Thumbnail& operator=(Thumbnail&& o) noexcept;
    Thumbnail(const Thumbnail&) = delete;
    Thumbnail& operator=(const Thumbnail&) = delete;

    // `sourceInWindow` empty = whole window. It is in GetWindowRect pixels and rescaled to the
    // thumbnail's source size (they differ for DPI-virtualized windows).
    bool create(HWND dest, HWND source, const RECT& sourceInWindow, const ThumbnailLayer& layer = {});
    // `dest` is in destination-window client coordinates. Skips the call (returns true) when nothing changed since
    // the last one, so a dead source is only detected on a change, and never for a visual (it just turns empty).
    // `within` not empty: nothing is shown left or right of it (a card sliding off its monitor must not cross the next one).
    // A plain DWM thumbnail is hidden instead once its middle is outside.
    bool update(const Rect& dest, double opacity, const Rect& within = {});
    // Puts a visual above its siblings. False for a DWM thumbnail: create it again instead.
    bool raise();
    bool hide() { return update(lastDest_, 0.0); }  // where it last was
    // Still right for `source`? A visual can be kept and shown again (creating one costs DWM frames, ADR-013), unless the
    // window was resized, minimized or destroyed since.
    bool reusableFor(HWND source, const RECT& sourceInWindow) const;
    void reset();

    explicit operator bool() const { return h_ != nullptr; }
    bool isVisual() const { return visual_ != nullptr; }
    IDCompositionVisual2* visual() const { return visual_.Get(); }  // null for a DWM thumbnail
    HWND source() const { return source_; }

private:
    bool createVisual(HWND dest, const ThumbnailLayer& layer);
    void cropToSource(const RECT& sourceInWindow);  // sets srcRect_
    void swap(Thumbnail& o) noexcept;

    HTHUMBNAIL h_ = nullptr;
    HWND source_ = nullptr;
    RECT srcRect_{};
    RECT sourceInWindow_{};  // what create() was given
    SIZE sourceSize_{};      // reported by DWM then
    DWM_THUMBNAIL_PROPERTIES last_{};  // last properties DWM accepted
    bool applied_ = false;

    Microsoft::WRL::ComPtr<IDCompositionVisual2> visual_, parent_;
    Microsoft::WRL::ComPtr<IDCompositionVisual3> visual3_;
    SIZE base_{};  // size of the visual at scale 1
    Rect lastDest_;
    double lastOpacity_ = -1.0;
    bool clipped_ = false;
};

}  // namespace mc
