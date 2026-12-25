#pragma once
// Pure logic of "open prev" (ADR-022): what is remembered of the open windows, its file, the order in which the apps start again
// and which new window is which old one. No <windows.h>. Strings are UTF-8.
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace mc::session {

struct Box {
    int x = 0, y = 0, w = 0, h = 0;
    bool operator==(const Box&) const = default;
};

struct Window {
    std::uint64_t title = 0;  // a hash: titles can say things that do not belong on the disk
    Box rect;                 // on screen (a snapped window is not at its restored place)
    Box restored;             // WINDOWPLACEMENT::rcNormalPosition
    bool minimized = false, maximized = false;  // both: maximized again when it is restored
    std::string desktop;      // virtual desktop, 32 hex digits; empty = unknown
};

struct App {
    std::string key;          // what its windows are recognized by
    std::string exe;
    std::string file, args;   // what starts it
    int memoryMb = 0;         // of all its processes
    std::vector<Window> windows;  // top to bottom; empty: it ran in the notification area
};

struct Snapshot {
    std::int64_t savedAt = 0;  // Unix time
    std::vector<App> apps;
};

std::string toJson(const Snapshot& s);
std::optional<Snapshot> fromJson(std::string_view text);  // empty when damaged

std::uint64_t titleHash(std::wstring_view title);

// A web browser itself, not a web page installed as an app.
bool isBrowser(const App& a);
enum class Weight { Browser, Normal, Heavy };
Weight weightOf(const App& a);
void sortForStart(std::vector<App>& apps);  // browsers, then the others from light to heavy

// For every wanted window the index of the live one: the same title first, then in order. -1 = there is none.
std::vector<int> matchWindows(const std::vector<std::uint64_t>& wanted, const std::vector<std::uint64_t>& live);

// "open prev" and up to "open previous session", from "open p" on. `folded`: search::Query::folded.
bool isOpenPrevious(std::wstring_view folded);

}  // namespace mc::session
