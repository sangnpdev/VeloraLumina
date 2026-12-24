#include "ui/search_layout.h"

#include <algorithm>
#include <cmath>

namespace mc::ui {

SearchLayout layoutSearch(const SearchContent& c, double scale) {
    const auto px = [&](double d) { return std::round(d * scale); };
    SearchLayout l;
    l.wide = c.files > 0 && !c.weather;
    l.w = px(l.wide ? kSearchWideW : kSearchNarrowW);
    l.barH = l.h = px(kSearchBarH);
    l.icon = {px(24), px(21), px(22), px(22)};
    l.text = {px(62), px(8), l.w - px(62 + 24), l.barH - px(16)};

    const double pad = px(10);
    double y = l.barH + pad;
    const double listW = (l.wide ? px(480) : l.w) - pad * 2;
    if (c.weather) {
        l.weather = {pad, y, listW, px(124)};
        y += l.weather.h + px(6);
        l.weatherFooter = {pad + px(8), y, px(300), px(40)};
        l.weatherGo = {pad + listW - px(36), y + px(3), px(34), px(34)};
        l.weatherMore = l.weatherGo;
        l.weatherMore.x -= px(44);
        l.h = y + px(40) + pad;
        return l;
    }
    if (c.calc) {
        l.calc = {pad, y, listW, px(80)};
        y += l.calc.h + px(4);
    }
    // A wide panel keeps one height, so it does not jump while typing.
    const double bottom = l.barH + px(kSearchBodyH) - pad;
    const double head = px(26), appH = px(44), fileH = px(54);
    l.apps = c.files > 0 ? std::min(c.apps, 3) : std::min(c.apps, 6);
    if (l.apps && l.wide) { l.appsHead = {pad + px(6), y, listW - px(12), head}; y += head; }
    for (int i = 0; i < l.apps; ++i, y += appH) l.rows.push_back({pad, y, listW, appH});
    if (l.wide) {
        if (l.apps) y += px(4);
        l.filesHead = {pad + px(6), y, listW - px(12), head};
        y += head;
        l.files = std::min(c.files, std::max(1, int((bottom - y) / fileH)));
        for (int i = 0; i < l.files; ++i, y += fileH) l.rows.push_back({pad, y, listW, fileH});

        l.h = l.barH + px(kSearchBodyH);
        l.paneX = px(480);
        const double x = l.paneX + px(24), w = l.w - x - px(24), top = l.barH + px(18);
        l.paneIcon = {x, top, px(44), px(44)};
        l.paneTitle = {x + px(58), top, w - px(58), px(44)};
        l.paneFacts = {x, top + px(56), w, px(72)};
        const double buttons = l.h - px(18) - px(34);
        const double thumbY = l.paneFacts.bottom() + px(14);
        l.thumb = {x, thumbY, w, buttons - px(16) - thumbY};
        l.more = {x + w - px(40), buttons, px(40), px(34)};
        l.open = {x, buttons, px(110), px(34)};
        l.reveal = {l.open.right() + px(8), buttons, l.more.x - px(8) - l.open.right() - px(8), px(34)};
        return l;
    }
    if (c.message) {
        l.message = {pad, y, listW, px(48)};
        y += l.message.h;
    }
    if (y > l.barH + pad) l.h = y + pad;
    return l;
}

}  // namespace mc::ui
