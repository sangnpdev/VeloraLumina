#include "session/session_core.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <iterator>

#include "config/json.h"

namespace mc::session {

namespace {

constexpr int kHeavyMb = 1024;

std::string lowerName(std::string_view path) {
    const auto cut = path.find_last_of("\\/");
    std::string name(cut == std::string_view::npos ? path : path.substr(cut + 1));
    for (char& c : name)
        if (c >= 'A' && c <= 'Z') c = char(c - 'A' + 'a');
    return name;
}

template <std::size_t N>
bool oneOf(const std::string& s, const char* const (&all)[N]) {
    return std::any_of(std::begin(all), std::end(all), [&](const char* a) { return s == a; });
}

json::Value number(double v) {
    json::Value j;
    j.type = json::Value::Type::Number;
    j.number = v;
    return j;
}
json::Value string(std::string s) {
    json::Value j;
    j.type = json::Value::Type::String;
    j.string = std::move(s);
    return j;
}
json::Value boolean(bool b) {
    json::Value j;
    j.type = json::Value::Type::Bool;
    j.boolean = b;
    return j;
}
json::Value box(const Box& b) {
    json::Value j;
    j.type = json::Value::Type::Array;
    for (const int v : {b.x, b.y, b.w, b.h}) j.array.push_back(number(v));
    return j;
}

bool read(const json::Value& o, std::string_view key, std::string& out) {
    const auto* v = o.find(key);
    if (!v || v->type != json::Value::Type::String) return false;
    out = v->string;
    return true;
}
bool toInt(const json::Value& v, int& out) {
    if (v.type != json::Value::Type::Number || !(std::abs(v.number) < 1e6)) return false;
    out = int(v.number);
    return true;
}
bool read(const json::Value& o, std::string_view key, Box& out) {
    const auto* v = o.find(key);
    return v && v->type == json::Value::Type::Array && v->array.size() == 4 && toInt(v->array[0], out.x) && toInt(v->array[1], out.y) &&
           toInt(v->array[2], out.w) && toInt(v->array[3], out.h) && out.w >= 0 && out.h >= 0;
}
bool flag(const json::Value& o, std::string_view key) {
    const auto* v = o.find(key);
    return v && v->type == json::Value::Type::Bool && v->boolean;
}

}  // namespace

std::string toJson(const Snapshot& s) {
    json::Value root, apps;
    root.type = json::Value::Type::Object;
    apps.type = json::Value::Type::Array;
    for (const App& a : s.apps) {
        json::Value app, windows;
        app.type = json::Value::Type::Object;
        windows.type = json::Value::Type::Array;
        for (const Window& w : a.windows) {
            json::Value j;
            j.type = json::Value::Type::Object;
            char hash[17];
            std::snprintf(hash, sizeof hash, "%016llx", static_cast<unsigned long long>(w.title));  // a JSON number holds 53 bits
            j.object = {{"title", string(hash)}, {"rect", box(w.rect)}, {"restored", box(w.restored)}};
            if (w.minimized) j.object.emplace_back("minimized", boolean(true));
            if (w.maximized) j.object.emplace_back("maximized", boolean(true));
            if (!w.desktop.empty()) j.object.emplace_back("desktop", string(w.desktop));
            windows.array.push_back(std::move(j));
        }
        app.object = {{"key", string(a.key)}, {"exe", string(a.exe)}, {"file", string(a.file)}, {"args", string(a.args)},
                      {"memoryMb", number(a.memoryMb)}, {"windows", std::move(windows)}};
        apps.array.push_back(std::move(app));
    }
    root.object = {{"version", number(1)}, {"savedAt", number(double(s.savedAt))}, {"apps", std::move(apps)}};
    return json::stringify(root);
}

std::optional<Snapshot> fromJson(std::string_view text) {
    const auto parsed = json::parse(text);
    if (!parsed.value || parsed.value->type != json::Value::Type::Object) return {};
    const auto *version = parsed.value->find("version"), *saved = parsed.value->find("savedAt"), *apps = parsed.value->find("apps");
    if (!version || version->number != 1 || !saved || saved->type != json::Value::Type::Number || !(std::abs(saved->number) < 1e12) ||
        !apps || apps->type != json::Value::Type::Array) return {};
    Snapshot s;
    s.savedAt = std::int64_t(saved->number);
    for (const auto& j : apps->array) {
        App a;
        const auto* windows = j.find("windows");
        if (!read(j, "key", a.key) || !read(j, "exe", a.exe) || !read(j, "file", a.file) || !read(j, "args", a.args) || a.file.empty() ||
            !windows || windows->type != json::Value::Type::Array) return {};
        if (const auto* m = j.find("memoryMb")) toInt(*m, a.memoryMb);
        for (const auto& k : windows->array) {
            Window w;
            std::string hash;
            if (!read(k, "title", hash) || !read(k, "rect", w.rect) || !read(k, "restored", w.restored)) return {};
            w.title = std::strtoull(hash.c_str(), nullptr, 16);
            w.minimized = flag(k, "minimized");
            w.maximized = flag(k, "maximized");
            read(k, "desktop", w.desktop);
            a.windows.push_back(std::move(w));
        }
        s.apps.push_back(std::move(a));
    }
    return s;
}

std::uint64_t titleHash(std::wstring_view title) {  // FNV-1a
    std::uint64_t h = 14695981039346656037ull;
    for (const wchar_t c : title)
        for (const unsigned b : {unsigned(c) & 0xFFu, (unsigned(c) >> 8) & 0xFFu}) h = (h ^ b) * 1099511628211ull;
    return h;
}

bool isBrowser(const App& a) {
    static constexpr const char* kBrowsers[] = {"brave.exe", "chrome.exe", "msedge.exe", "firefox.exe", "opera.exe", "vivaldi.exe",
                                                "chromium.exe", "zen.exe", "librewolf.exe", "arc.exe", "thorium.exe"};
    return oneOf(lowerName(a.exe), kBrowsers) && a.args.find("--app") == std::string::npos && a.file.find("AppsFolder") == std::string::npos;
}

Weight weightOf(const App& a) {
    if (isBrowser(a)) return Weight::Browser;
    static constexpr const char* kHeavy[] = {
        "code.exe", "code - insiders.exe", "cursor.exe", "windsurf.exe", "antigravity.exe", "devenv.exe", "idea64.exe", "pycharm64.exe",
        "webstorm64.exe", "rider64.exe", "clion64.exe", "goland64.exe", "phpstorm64.exe", "rubymine64.exe", "datagrip64.exe",
        "studio64.exe", "eclipse.exe", "docker desktop.exe", "vmware.exe", "virtualbox.exe", "photoshop.exe", "illustrator.exe",
        "afterfx.exe", "adobe premiere pro.exe", "resolve.exe", "blender.exe", "unity.exe", "unity hub.exe", "unrealeditor.exe",
        "obs64.exe", "steam.exe", "steamwebhelper.exe", "figma.exe", "ssms.exe"};
    if (oneOf(lowerName(a.exe), kHeavy)) return Weight::Heavy;
    // The memory of a page installed as an app is that of its whole browser: it says nothing.
    App whole = a;
    whole.args.clear();
    whole.file.clear();
    return a.memoryMb >= kHeavyMb && !isBrowser(whole) ? Weight::Heavy : Weight::Normal;
}

void sortForStart(std::vector<App>& apps) {
    std::stable_sort(apps.begin(), apps.end(), [](const App& x, const App& y) {
        const Weight a = weightOf(x), b = weightOf(y);
        return a != b ? a < b : x.memoryMb < y.memoryMb;
    });
}

std::vector<int> matchWindows(const std::vector<std::uint64_t>& wanted, const std::vector<std::uint64_t>& live) {
    std::vector<int> out(wanted.size(), -1);
    std::vector<bool> used(live.size(), false);
    for (const bool sameTitle : {true, false})
        for (std::size_t i = 0; i < wanted.size(); ++i)
            for (std::size_t k = 0; out[i] < 0 && k < live.size(); ++k)
                if (!used[k] && (!sameTitle || live[k] == wanted[i])) {
                    out[i] = int(k);
                    used[k] = true;
                }
    return out;
}

bool isOpenPrevious(std::wstring_view folded) {
    constexpr std::wstring_view kFull = L"open previous session";
    return folded.size() >= 6 && (kFull.starts_with(folded) || folded == L"open prev session");
}

}  // namespace mc::session
