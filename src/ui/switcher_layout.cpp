#include "ui/switcher_layout.h"

#include <algorithm>
#include <cmath>
#include <numeric>

namespace mc::ui {

namespace {
int wrap(int i, int n) { return n > 0 ? (i % n + n) % n : 0; }
}  // namespace

void SwitcherPick::begin(std::vector<int> counts, bool front, bool reverse) {
    *this = {};
    windows = std::move(counts);
    frontFirst = front;
    const int n = int(windows.size());
    app = reverse ? std::max(0, n - 1) : front && n > 1 ? 1 : 0;
}

void SwitcherPick::tab(bool reverse) {
    app = wrap(app + (reverse ? -1 : 1), int(windows.size()));
    up();
}

void SwitcherPick::side(int step) {
    if (!inWindows) tab(step < 0);
    else window = wrap(window + step, windows[std::size_t(app)]);
}

void SwitcherPick::down() {
    if (inWindows || empty() || windows[std::size_t(app)] < 2) return;
    inWindows = true;
    window = frontFirst && app == 0 ? 1 : 0;
}

void SwitcherPick::remove(int a, int w) {
    if (a < 0 || a >= int(windows.size())) return;
    if (--windows[std::size_t(a)] > 0) {
        if (a != app) return;
        if (window > w || window >= windows[std::size_t(a)]) window = std::max(0, window - 1);
        if (windows[std::size_t(a)] < 2) up();
        return;
    }
    windows.erase(windows.begin() + a);
    if (a == 0) frontFirst = false;
    if (a == app) up();
    if (app > a || app >= int(windows.size())) app = std::max(0, app - 1);
}

SwitcherLayout layoutSwitcher(int apps, const std::vector<double>& aspects, double maxW, double scale) {
    const auto px = [&](double d) { return std::round(d * scale); };
    SwitcherLayout l;
    const double pad = px(18), avail = std::max(px(200), maxW - 2 * pad);

    const double cell = std::clamp(std::floor(avail / std::max(1, apps)), px(48), px(92)), icon = std::round(cell * 64 / 92);
    const int shown = std::min(apps, int(avail / cell));
    const double rowW = shown * cell;
    for (int i = 0; i < shown; ++i) {
        l.cells.push_back({-rowW / 2 + i * cell, pad, cell, cell});
        l.icons.push_back({std::round(l.cells.back().cx() - icon / 2), std::round(pad + (cell - icon) / 2), icon, icon});
    }
    l.dotsY = pad + cell + px(8);
    double half = std::max(rowW, px(200)) / 2, y = pad + cell + px(14);
    l.name = {0, y, 0, px(24)};
    y += px(24);

    const std::size_t n = aspects.size() < 2 ? 0 : aspects.size();
    if (n > 0) {
        y += px(8);
        const double inner = px(6), titleH = px(24), gap = px(6);
        std::vector<double> widths;
        for (const double a : aspects) widths.push_back(std::clamp(a * px(kSwitcherShotH), px(96), px(248)));
        const double fixed = double(n) * (2 * inner + gap) - gap, sum = std::accumulate(widths.begin(), widths.end(), 0.0);
        const double shrink = std::clamp((avail - fixed) / sum, 0.5, 1.0), shotH = std::round(px(kSwitcherShotH) * shrink);
        double x = 0;
        for (double& w : widths) {
            w = std::floor(w * shrink);
            if (x + w + 2 * inner > avail && !l.tiles.empty()) break;
            l.tiles.push_back({x, y, w + 2 * inner, inner + shotH + titleH});
            l.shots.push_back({x + inner, y + inner, w, shotH});
            l.titles.push_back({x + inner, y + inner + shotH, w, titleH});
            x += w + 2 * inner + gap;
        }
        const double left = std::round((x - gap) / 2);
        for (auto* v : {&l.tiles, &l.shots, &l.titles})
            for (Rect& r : *v) r.x -= left;
        half = std::max(half, (x - gap) / 2);
        y += inner + shotH + titleH;
    }
    l.w = 2 * std::ceil(half + pad);
    l.h = y + px(n > 0 ? 14 : 12);

    l.name.x = -l.w / 2 + pad;
    l.name.w = l.w - 2 * pad;
    return l;
}

Rect switcherName(const Rect& row, double middle, double width) {
    const double w = std::min(std::ceil(width), row.w);
    return {std::round(std::clamp(middle - w / 2, row.x, row.right() - w)), row.y, w, row.h};
}

}  // namespace mc::ui
