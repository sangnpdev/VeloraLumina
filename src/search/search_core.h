#pragma once
// Pure logic of the search panel (ADR-021): what a typed text means, how well a name matches, what is remembered.
// No <windows.h>.
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace mc::search {

// Lower case without diacritics ("Báo cáo Đồ án" -> "bao cao do an").
std::wstring fold(std::wstring_view s);

struct Query {
    std::wstring text;                 // trimmed, as typed
    std::wstring folded;
    std::vector<std::wstring> tokens;  // words of `folded`; every one must be found in a name
    bool raw = false;                  // uses Everything's own syntax (* ? | " < > : ! \): passed on as typed
    bool math = false;                 // arithmetic, finished or not: no file is looked for
};
Query parseQuery(std::wstring_view typed);

// "248 * 4" -> 992. Knows + - * / ^ % ( ) and x × ÷, a trailing "=", "1,000" and "3,5". Empty when it is no
// calculation: a lone number, a missing operand, a division by zero.
std::optional<double> calculate(std::wstring_view expression);
std::wstring formatNumber(double v);

// The place in "weather in Tokyo", "Tokyo weather", "thời tiết ở Hà Nội" (with or without marks). Nothing else reaches the network.
std::optional<std::wstring> weatherPlace(std::wstring_view typed);

// How well `foldedName` matches: 0 = not at all, 100 = it is the query. Initials ("vsc") count for apps only.
int matchScore(const Query& q, std::wstring_view foldedName, bool initials = false);

struct Use { int count = 0; std::int64_t day = 0; };  // day: days since any fixed date
class History {
public:
    void add(const std::wstring& id, std::int64_t today);
    int bonus(const std::wstring& id, std::int64_t today) const;  // 0..40, less when it was long ago
    void clear() { uses_.clear(); }
    bool empty() const { return uses_.empty(); }
    const std::map<std::wstring, Use>& uses() const { return uses_; }
    // One "count<TAB>day<TAB>id" per line. Damaged lines are skipped.
    std::wstring save() const;
    void load(std::wstring_view text);
private:
    std::map<std::wstring, Use> uses_;
};

struct Places {           // folded, each with a trailing backslash
    std::wstring home, windows;
    std::vector<std::wstring> own;  // Desktop, Documents, Downloads, ...
};
// What the folder and the kind of a file say about how likely it is wanted.
int placeScore(const Places& p, std::wstring_view foldedDir, std::wstring_view foldedName, bool folder);
int recencyScore(double ageDays);

// Everything searches, in the order they are sent. `quiet` leaves out folders that hold machine-made files.
std::wstring prefixSearch(const Query& q);
std::wstring quietTerms(std::wstring_view windowsDir);

// The arguments that make Arke (a file manager) open a folder, or show a file or folder selected in the folder it is in.
std::wstring arkeArguments(const std::wstring& path, bool select);

}  // namespace mc::search
