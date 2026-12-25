#include "search/search_core.h"

#include <algorithm>
#include <cmath>
#include <cwchar>
#include <cwctype>

namespace mc::search {

namespace {

// Base letters of U+00C0..U+017F and U+1EA0..U+1EF9 (Latin and Vietnamese), from the Unicode decompositions.
constexpr std::wstring_view kLatin =
    L"aaaaaaaceeeeiiiidnooooo ouuuuytsaaaaaaaceeeeiiiidnooooo ouuuuytyaaaaaaccccccccddddeeeeeeeeeegggg"
    L"gggghhhhiiiiiiiiii  jjkk llllll  llnnnnnn   oooooooorrrrrrssssssssttttttuuuuuuuuuuuuwwyyyzzzzzz ";
constexpr std::wstring_view kViet =
    L"aaaaaaaaaaaaaaaaaaaaaaaaeeeeeeeeeeeeeeeeiiiioooooooooooooooooooooooouuuuuuuuuuuuuuyyyyyyyy";

bool isDigit(wchar_t c) { return c >= L'0' && c <= L'9'; }
bool isWordChar(wchar_t c) { return std::iswalnum(c) != 0; }
bool wordStart(std::wstring_view s, std::size_t i) { return i == 0 || !isWordChar(s[i - 1]); }

std::wstring_view trim(std::wstring_view s) {
    while (!s.empty() && std::iswspace(s.front())) s.remove_prefix(1);
    while (!s.empty() && std::iswspace(s.back())) s.remove_suffix(1);
    return s;
}

bool isTimes(wchar_t c) { return c == L'*' || c == L'\u00D7' || c == L'x' || c == L'X'; }
bool isDivide(wchar_t c) { return c == L'/' || c == L'\u00F7'; }

class Calc {
public:
    explicit Calc(std::wstring_view s) : s_(s) {}
    std::optional<double> run() {
        const auto v = sum(0);
        skip();
        if (!v || at_ != s_.size() || !operators_ || !std::isfinite(*v)) return std::nullopt;
        return v;
    }

private:
    static constexpr int kMaxDepth = 32;
    void skip() { while (at_ < s_.size() && std::iswspace(s_[at_])) ++at_; }
    wchar_t peek() { skip(); return at_ < s_.size() ? s_[at_] : L'\0'; }

    std::optional<double> sum(int depth) {
        if (depth > kMaxDepth) return std::nullopt;
        auto left = product(depth);
        while (left) {
            const wchar_t op = peek();
            if (op != L'+' && op != L'-') return left;
            ++at_, ++operators_;
            percent_ = false;
            auto right = product(depth);
            if (!right) return std::nullopt;
            const double v = percent_ ? *left * *right : *right;  // 200 + 10 % = 220
            percent_ = false;
            left = op == L'+' ? *left + v : *left - v;
        }
        return left;
    }

    std::optional<double> product(int depth) {
        auto left = power(depth);
        while (left) {
            const wchar_t op = peek();
            const bool group = op == L'(';  // 2(3 + 4)
            if (!isTimes(op) && !isDivide(op) && !group) return left;
            if (!group) ++at_;
            ++operators_;
            const auto right = power(depth);
            if (!right || (isDivide(op) && *right == 0.0)) return std::nullopt;
            percent_ = false;
            left = isDivide(op) ? *left / *right : *left * *right;
        }
        return left;
    }

    std::optional<double> power(int depth) {
        if (depth > kMaxDepth) return std::nullopt;
        const wchar_t c = peek();
        if (c == L'-' || c == L'+') {
            ++at_;
            const auto v = power(depth + 1);
            if (!v) return v;
            return c == L'-' ? -*v : *v;
        }
        auto base = value(depth);
        if (!base) return base;
        if (peek() == L'%') {
            ++at_, ++operators_;
            *base /= 100.0;
            percent_ = true;
        }
        if (peek() != L'^') return base;
        ++at_, ++operators_;
        const auto exponent = power(depth + 1);
        if (!exponent) return std::nullopt;
        percent_ = false;
        return std::pow(*base, *exponent);
    }

    std::optional<double> value(int depth) {
        if (peek() == L'(') {
            ++at_;
            const auto v = sum(depth + 1);
            if (!v || peek() != L')') return std::nullopt;
            ++at_;
            percent_ = false;
            return v;
        }
        std::wstring n;
        bool dot = false;
        for (; at_ < s_.size(); ++at_) {
            const wchar_t c = s_[at_];
            if (isDigit(c)) { n += c; continue; }
            if (c != L'.' && c != L',') break;
            if (c == L',' && !n.empty() && !dot) {  // "1,000" groups, "3,5" is a decimal comma
                std::size_t digits = 0;
                while (at_ + 1 + digits < s_.size() && isDigit(s_[at_ + 1 + digits])) ++digits;
                if (digits == 3) continue;
            }
            if (dot) return std::nullopt;
            dot = true;
            n += L'.';
        }
        if (n.empty() || n == L".") return std::nullopt;
        return std::wcstod(n.c_str(), nullptr);
    }

    std::wstring_view s_;
    std::size_t at_ = 0;
    int operators_ = 0;
    bool percent_ = false;  // the operand just read was a bare percentage
};

bool looksLikeMath(std::wstring_view s) {
    bool digit = false, op = false;
    for (std::size_t i = 0; i < s.size(); ++i) {
        const wchar_t c = s[i];
        if (isDigit(c)) digit = true;
        // "-" and "x" also occur in dates and sizes (2024-10, 1920x1080): those stay file names as well.
        else if (c == L'*' || c == L'/' || c == L'^' || c == L'%' || c == L'\u00D7' || c == L'\u00F7' || c == L'(' || c == L')') op = true;
        else if (!std::iswspace(c) && !std::wcschr(L"+-.,=xX", c)) return false;
    }
    return digit && op;
}

bool startsWith(std::wstring_view s, std::wstring_view p) { return s.substr(0, p.size()) == p; }
bool endsWith(std::wstring_view s, std::wstring_view p) { return s.size() >= p.size() && s.substr(s.size() - p.size()) == p; }

}  // namespace

std::wstring fold(std::wstring_view s) {
    std::wstring out;
    out.reserve(s.size());
    for (const wchar_t c : s) {
        if (c >= L'A' && c <= L'Z') out += wchar_t(c + 32);
        else if (c < 0x80) out += c;
        else if (c >= 0x300 && c <= 0x36F) continue;  // combining marks (names from macOS)
        else if (c >= 0xC0 && c < 0xC0 + kLatin.size() && kLatin[c - 0xC0] != L' ') out += kLatin[c - 0xC0];
        else if (c >= 0x1EA0 && c < 0x1EA0 + kViet.size()) out += kViet[c - 0x1EA0];
        else if (c == 0x1A0 || c == 0x1A1) out += L'o';
        else if (c == 0x1AF || c == 0x1B0) out += L'u';
        else out += wchar_t(std::towlower(c));
    }
    return out;
}

Query parseQuery(std::wstring_view typed) {
    Query q;
    q.text = trim(typed);
    q.folded = fold(q.text);
    for (std::size_t i = 0; i < q.folded.size();) {
        while (i < q.folded.size() && std::iswspace(q.folded[i])) ++i;
        const std::size_t from = i;
        while (i < q.folded.size() && !std::iswspace(q.folded[i])) ++i;
        if (i > from) q.tokens.push_back(q.folded.substr(from, i - from));
    }
    q.math = looksLikeMath(q.text);
    q.raw = !q.math && q.text.find_first_of(L"*?|\"<>:!\\") != std::wstring::npos;
    return q;
}

std::optional<double> calculate(std::wstring_view expression) {
    expression = trim(expression);
    if (!expression.empty() && expression.back() == L'=') expression = trim(expression.substr(0, expression.size() - 1));
    if (expression.size() > 256) return std::nullopt;
    return Calc(expression).run();
}

std::wstring formatNumber(double v) {
    if (v == 0) v = 0;  // no "-0"
    wchar_t buf[64];
    std::swprintf(buf, 64, std::abs(v) < 1e15 ? L"%.12g" : L"%.6e", v);
    std::wstring s = buf;
    if (std::abs(v) < 1e15 && s.find(L'e') != std::wstring::npos) {
        if (std::abs(v) < 1) return s;
        std::swprintf(buf, 64, L"%.0f", v);  // whole numbers of 13 to 15 digits
        s = buf;
    }
    return s;
}

std::optional<std::wstring> weatherPlace(std::wstring_view typed) {
    const std::wstring_view t = trim(typed);
    const std::wstring f = fold(t);
    if (f.size() != t.size()) return std::nullopt;  // combining marks: the positions would not match
    std::size_t from = 0, to = t.size();
    if (startsWith(f, L"weather ")) from = 8;
    else if (startsWith(f, L"thoi tiet ")) from = 10;
    else if (endsWith(f, L" weather")) to -= 8;
    else return std::nullopt;
    for (const std::wstring_view word : {L"in ", L"at ", L"o ", L"tai "})
        if (from && startsWith(std::wstring_view(f).substr(from), word)) { from += word.size(); break; }
    const auto place = trim(t.substr(from, to - from));
    const std::wstring p = fold(place);
    if (p.size() < 2 || p.size() > 80 || p == L"in" || p == L"at" || p == L"tai") return std::nullopt;  // still typing
    return std::wstring(place);
}

int matchScore(const Query& q, std::wstring_view name, bool initials) {
    if (q.tokens.empty() || name.empty()) return 0;
    const auto dot = name.rfind(L'.');
    const std::wstring_view stem = dot != std::wstring_view::npos && dot > 0 ? name.substr(0, dot) : name;
    if (name == q.folded || stem == q.folded) return 100;
    const int extra = std::min(15, int(name.size() > q.folded.size() ? (name.size() - q.folded.size()) / 3 : 0));
    if (startsWith(name, q.folded)) return (name.size() > q.folded.size() && isWordChar(name[q.folded.size()]) ? 82 : 88) - extra;

    bool allStarts = true;
    for (const auto& t : q.tokens) {
        std::size_t at = name.find(t);
        if (at == std::wstring_view::npos) {
            if (!initials || q.tokens.size() != 1 || t.size() < 2) return 0;
            std::wstring first;
            for (std::size_t i = 0; i < name.size(); ++i)
                if (isWordChar(name[i]) && wordStart(name, i)) first += name[i];
            return startsWith(first, t) ? 72 - extra : 0;
        }
        while (at != std::wstring_view::npos && !wordStart(name, at)) at = name.find(t, at + 1);
        allStarts = allStarts && at != std::wstring_view::npos;
    }
    return (allStarts ? 66 : 42) - extra;
}

void History::add(const std::wstring& id, std::int64_t today) {
    constexpr std::size_t kMax = 300;
    if (id.empty() || id.find_first_of(L"\t\r\n") != std::wstring::npos) return;
    auto& u = uses_[id];
    u.count = std::min(u.count + 1, 100000);
    u.day = today;
    if (uses_.size() <= kMax) return;
    uses_.erase(std::min_element(uses_.begin(), uses_.end(), [&](const auto& a, const auto& b) {
        if ((a.first == id) != (b.first == id)) return b.first == id;
        return a.second.day != b.second.day ? a.second.day < b.second.day : a.second.count < b.second.count;
    }));
}

int History::bonus(const std::wstring& id, std::int64_t today) const {
    const auto it = uses_.find(id);
    if (it == uses_.end()) return 0;
    const double age = double(std::max<std::int64_t>(0, today - it->second.day));
    return int(std::min(40.0, 14.0 * std::log2(1.0 + it->second.count)) * std::pow(0.5, age / 30.0));
}

std::wstring History::save() const {
    std::wstring out;
    for (const auto& [id, u] : uses_) out += std::to_wstring(u.count) + L'\t' + std::to_wstring(u.day) + L'\t' + id + L'\n';
    return out;
}

void History::load(std::wstring_view text) {
    uses_.clear();
    while (!text.empty()) {
        const auto end = text.find(L'\n');
        const std::wstring line(text.substr(0, end));
        text = end == std::wstring_view::npos ? std::wstring_view{} : text.substr(end + 1);
        const auto a = line.find(L'\t'), b = a == std::wstring::npos ? a : line.find(L'\t', a + 1);
        if (b == std::wstring::npos) continue;
        const long count = std::wcstol(line.c_str(), nullptr, 10);
        const long long day = std::wcstoll(line.c_str() + a + 1, nullptr, 10);
        const std::wstring id = line.substr(b + 1);
        if (count > 0 && count <= 100000 && day >= 0 && !id.empty()) uses_[id] = {int(count), day};
    }
}

int placeScore(const Places& p, std::wstring_view dir, std::wstring_view name, bool folder) {
    int s = folder ? 4 : 0;
    if (!p.windows.empty() && startsWith(dir, p.windows)) s -= 40;
    else if (dir.find(L"\\appdata\\") != std::wstring_view::npos || dir.find(L"\\programdata\\") != std::wstring_view::npos ||
             dir.find(L"\\node_modules\\") != std::wstring_view::npos || dir.find(L"\\.") != std::wstring_view::npos ||
             dir.find(L"\\$recycle.bin\\") != std::wstring_view::npos) s -= 30;
    else if (std::any_of(p.own.begin(), p.own.end(), [&](const auto& o) { return startsWith(dir, o); })) s += 14;
    else if (!p.home.empty() && startsWith(dir, p.home)) s += 8;
    else if (dir.find(L"\\program files") != std::wstring_view::npos) s -= 15;
    for (const std::wstring_view made : {L"\\build", L"\\cmakefiles", L"\\obj\\", L"\\dist\\", L"\\out\\", L"\\target\\", L"\\cache", L"\\temp\\", L"\\backup", L"\\resources\\app\\", L"\\site-packages\\"})
        if (dir.find(made) != std::wstring_view::npos) { s -= 12; break; }
    s -= std::min<int>(10, int(std::count(dir.begin(), dir.end(), L'\\')));
    if (!folder)
        for (const std::wstring_view ext : {L".dll", L".tmp", L".log", L".sys", L".obj", L".pdb", L".mui", L".cache", L".lock", L".pyc", L".map", L".lnk"})
            if (endsWith(name, ext)) { s -= 14; break; }
    return s;
}

int recencyScore(double ageDays) { return ageDays < 1 ? 14 : ageDays < 7 ? 9 : ageDays < 30 ? 5 : ageDays < 180 ? 2 : 0; }

std::wstring prefixSearch(const Query& q) { return L"startwith:\"" + q.text + L"\""; }

std::wstring quietTerms(std::wstring_view windowsDir) {
    return L" !\"" + std::wstring(windowsDir) + L"\\\" !\\node_modules\\ !\\AppData\\ !\\. !\\ProgramData\\ !\\$Recycle.Bin\\";
}

namespace {
// As CommandLineToArgvW reads it back: backslashes count double in front of a quote.
std::wstring quoted(const std::wstring& arg) {
    std::wstring out = L"\"";
    std::size_t slashes = 0;
    for (const wchar_t c : arg) {
        if (c == L'"') out.append(slashes + 1, L'\\');
        slashes = c == L'\\' ? slashes + 1 : 0;
        out += c;
    }
    return out.append(slashes, L'\\') + L'"';
}
}  // namespace

std::wstring arkeArguments(const std::wstring& path, bool select) {
    const auto folder = [](std::wstring p) { return endsWith(p, L":") ? p + L'\\' : p; };  // "C:" alone is not the root
    const auto json = [](const std::wstring& s) {  // no file name has a quote or a control character
        std::wstring out = L"\"";
        for (const wchar_t c : s) out.append(c == L'\\' ? 2 : 1, c);
        return out + L'"';
    };
    const std::size_t cut = path.rfind(L'\\');
    if (!select || cut == std::wstring::npos || cut + 1 == path.size()) return quoted(folder(path));
    return L"--api " + quoted(L"{\"v\":1,\"cmd\":\"open\",\"new_tab\":true,\"path\":" + json(folder(path.substr(0, cut))) +
                              L",\"select\":[" + json(path.substr(cut + 1)) + L"]}");
}

}  // namespace mc::search
