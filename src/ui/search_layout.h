#pragma once
// Pure layout of the search panel (ADR-021), physical pixels, origin at the panel's top left corner.
#include <vector>

#include "core/geometry.h"

namespace mc::ui {

struct SearchContent {
    int apps = 0, files = 0;     // found
    bool calc = false, weather = false;
    bool message = false;        // one line of text below the rows (nothing found, Everything is missing, ...)
};

struct SearchLayout {
    double w = 0, h = 0;         // of the whole panel
    bool wide = false;           // two columns: list and preview
    Rect icon, text;             // in the search row
    double barH = 0;
    int apps = 0, files = 0;     // shown
    Rect calc, weather, weatherFooter, weatherMore, weatherGo, message;
    Rect appsHead, filesHead;    // empty = no heading
    std::vector<Rect> rows;      // the apps, then the files
    double paneX = 0;            // the line between the columns
    Rect paneIcon, paneTitle, paneFacts, thumb, open, reveal, more;
};

constexpr double kSearchNarrowW = 640, kSearchWideW = 860, kSearchBodyH = 424, kSearchBarH = 64;  // at 96 DPI

SearchLayout layoutSearch(const SearchContent& c, double scale);

}  // namespace mc::ui
