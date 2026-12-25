#include "search/search_engine.h"

#include <knownfolders.h>
#include <objbase.h>
#include <shlobj.h>
#include <shlwapi.h>
#include <shobjidl.h>
#include <wrl/client.h>

#include <algorithm>
#include <cstring>
#include <cwctype>
#include <filesystem>
#include <unordered_set>

#include "config/json.h"
#include "diagnostics/log.h"
#include "session/session.h"
#include "effects/weather_client.h"

using Microsoft::WRL::ComPtr;

namespace mc::search {

namespace {

constexpr wchar_t kWorkerClass[] = L"VeloraSearchWorker";
constexpr UINT kQuery = WM_APP + 1, kRest = WM_APP + 2, kOpened = WM_APP + 3, kClear = WM_APP + 4, kApps = WM_APP + 5, kNext = WM_APP + 6;
constexpr UINT_PTR kRetry = 1;
constexpr wchar_t kOpenPrevious[] = L"velora:open-previous";  // Item::path of the command
constexpr DWORD kMaxResults = 1000;   // per question; they come sorted by name
constexpr UINT kRetryMs = 250;
constexpr ULONGLONG kStartMs = 20000;  // Everything reads its index in 1 to 3 s; after this it is not coming

// Everything's IPC (everything_ipc.h of its SDK). All sizes and offsets are bytes from the start of the reply.
constexpr wchar_t kEverythingClass[] = L"EVERYTHING_TASKBAR_NOTIFICATION";
constexpr DWORD kCopyDataQueryW = 2;
constexpr UINT kEverythingIpc = WM_USER;
constexpr WPARAM kIsDbLoaded = 401;
constexpr DWORD kItemFolder = 1, kItemDrive = 2;
#pragma pack(push, 1)
struct IpcQuery { DWORD replyWindow, replyMessage, flags, offset, maxResults; };  // then the text, zero terminated
struct IpcItem { DWORD flags, nameOffset, pathOffset; };
struct IpcList { DWORD totalFolders, totalFiles, total, folders, files, count, offset; };  // then `count` items
#pragma pack(pop)

std::string narrow(std::wstring_view w) {
    std::string s(std::size_t(WideCharToMultiByte(CP_UTF8, 0, w.data(), int(w.size()), nullptr, 0, nullptr, nullptr)), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.data(), int(w.size()), s.data(), int(s.size()), nullptr, nullptr);
    return s;
}

std::wstring widen(std::string_view s) {
    std::wstring w(std::size_t(MultiByteToWideChar(CP_UTF8, 0, s.data(), int(s.size()), nullptr, 0)), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), int(s.size()), w.data(), int(w.size()));
    return w;
}

std::int64_t today() {
    FILETIME f;
    GetSystemTimeAsFileTime(&f);
    return std::int64_t((ULONGLONG(f.dwHighDateTime) << 32 | f.dwLowDateTime) / 864000000000ULL);
}

double ageDays(const FILETIME& t) {
    FILETIME f;
    GetSystemTimeAsFileTime(&f);
    const auto n = [](const FILETIME& x) { return double(ULONGLONG(x.dwHighDateTime) << 32 | x.dwLowDateTime); };
    return (n(f) - n(t)) / 864000000000.0;
}

std::wstring knownFolder(const KNOWNFOLDERID& id) {
    PWSTR p = nullptr;
    std::wstring s;
    if (SUCCEEDED(SHGetKnownFolderPath(id, KF_FLAG_DONT_VERIFY, nullptr, &p))) s = p;
    CoTaskMemFree(p);
    return s;
}

std::wstring withSlash(std::wstring s) {
    if (!s.empty() && s.back() != L'\\') s += L'\\';
    return s;
}

std::wstring joined(const std::wstring& dir, const std::wstring& name) {
    if (dir.empty()) return name.ends_with(L':') ? name + L'\\' : name;  // a drive: "C:" alone is its current folder
    return withSlash(dir) + name;
}
std::wstring historyId(const Item& i) { return (i.app() ? L"app:" : L"") + i.path; }
std::filesystem::path historyFile() { return log::directory() + L"\\search-history.txt"; }

// The zero-terminated text at `offset`, or null when the reply does not hold it entirely.
const wchar_t* textAt(const COPYDATASTRUCT& c, DWORD offset) {
    if (offset % sizeof(wchar_t) || offset >= c.cbData) return nullptr;
    const auto* s = reinterpret_cast<const wchar_t*>(static_cast<const BYTE*>(c.lpData) + offset);
    const std::size_t room = (c.cbData - offset) / sizeof(wchar_t);
    return wcsnlen(s, room) < room ? s : nullptr;
}

}  // namespace

// ---------- any thread ----------

bool SearchEngine::start(HWND notify) {
    if (running()) return true;
    notify_ = notify;
    quit_ = false;
    picturesWake_ = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    weatherWake_ = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    const HANDLE ready = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (!picturesWake_ || !weatherWake_ || !ready) { log::lastError("search: CreateEvent"); return false; }
    appsDue_ = true;
    worker_ = std::thread([this, ready] { runWorker(ready); });
    pictures_ = std::thread([this] { runPictures(); });
    WaitForSingleObject(ready, INFINITE);
    CloseHandle(ready);
    if (!window_) { stop(); return false; }
    return true;
}

void SearchEngine::stop() {
    {
        std::lock_guard l(mutex_);
        quit_ = true;
    }
    if (window_) PostMessageW(window_, WM_CLOSE, 0, 0);
    if (picturesWake_) SetEvent(picturesWake_);
    if (weatherWake_) SetEvent(weatherWake_);
    for (auto* t : {&worker_, &pictures_, &weather_})
        if (t->joinable()) t->join();
    for (HANDLE* h : {&picturesWake_, &weatherWake_})
        if (*h) { CloseHandle(*h); *h = nullptr; }
    apps_.reset();
    jobs_.clear();
    done_.clear();
}

void SearchEngine::query(Query q, unsigned id) {
    {
        std::lock_guard l(mutex_);
        pending_ = std::move(q);
        pendingId_ = id;
        if (!apps_ && !appsDue_) appsDue_ = true;
    }
    PostMessageW(window_, kQuery, 0, 0);
}

void SearchEngine::rest() {
    {
        std::lock_guard l(mutex_);
        jobs_.clear();
        done_.clear();
        appsDue_ = true;  // programs installed since then; read now, so the next search does not wait for it
    }
    PostMessageW(window_, kRest, 0, 0);
    SetEvent(picturesWake_);
}

void SearchEngine::picture(const Item& item, int size, bool thumbnail) {
    {
        std::lock_guard l(mutex_);
        if (thumbnail) std::erase_if(jobs_, [](const Job& j) { return j.thumbnail; });
        if (thumbnail) jobs_.push_back({item, size, true});
        else jobs_.insert(std::find_if(jobs_.begin(), jobs_.end(), [](const Job& j) { return j.thumbnail; }), {item, size, false});
    }
    SetEvent(picturesWake_);
}

void SearchEngine::weather(std::wstring place, unsigned id) {
    {
        std::lock_guard l(mutex_);
        weatherPlace_ = std::move(place);
        weatherId_ = id;
    }
    if (!weather_.joinable()) weather_ = std::thread([this] { runWeather(); });
    SetEvent(weatherWake_);
}

void SearchEngine::opened(const Item& item) {
    {
        std::lock_guard l(mutex_);
        openedItems_.push_back(item);
    }
    PostMessageW(window_, kOpened, 0, 0);
}

void SearchEngine::clearHistory() { PostMessageW(window_, kClear, 0, 0); }

Answer SearchEngine::takeAnswer() { std::lock_guard l(mutex_); return std::exchange(answer_, {}); }
std::vector<Picture> SearchEngine::takePictures() { std::lock_guard l(mutex_); return std::exchange(done_, {}); }
WeatherAnswer SearchEngine::takeWeather() { std::lock_guard l(mutex_); return std::exchange(weatherAnswer_, {}); }

std::wstring SearchEngine::iconKey(const Item& item) {
    if (item.kind != Item::Kind::File) return (item.app() ? L"app:" : L"") + item.path;
    const auto dot = item.name.rfind(L'.');
    const std::wstring ext = dot == std::wstring::npos ? L"." : fold(std::wstring_view(item.name).substr(dot));
    for (const wchar_t* own : {L".exe", L".lnk", L".url", L".ico", L".cur", L".ani", L".scr", L".msc", L".appref-ms"})
        if (ext == own) return item.path;
    return ext;
}

bool SearchEngine::webLink(const Item& item) {
    if (item.app()) return item.path.starts_with(L"http://") || item.path.starts_with(L"https://");
    const std::wstring name = fold(item.name);
    return item.kind == Item::Kind::File && (name.ends_with(L".url") || name.ends_with(L".website"));
}

bool SearchEngine::command(const Item& item) { return item.app() && item.path == kOpenPrevious; }

bool SearchEngine::canElevate(const Item& item) {
    if (command(item)) return false;
    const std::wstring name = fold(item.app() ? item.path : item.name);
    const auto ends = [&](std::initializer_list<const wchar_t*> all) { return std::any_of(all.begin(), all.end(), [&](const wchar_t* e) { return name.ends_with(e); }); };
    if (item.app())  // the id of a program, unless it is the path of a document from the Start menu
        return name.find(L"://") == std::wstring::npos && !ends({L".url", L".html", L".htm", L".chm", L".pdf", L".txt"});
    return item.kind == Item::Kind::File && ends({L".exe", L".lnk", L".bat", L".cmd", L".msc"});
}

std::wstring SearchEngine::everythingExe() {
    for (const auto& id : {FOLDERID_ProgramFiles, FOLDERID_ProgramFilesX86, FOLDERID_UserProgramFiles}) {
        const std::wstring exe = knownFolder(id) + L"\\Everything\\Everything.exe";
        if (GetFileAttributesW(exe.c_str()) != INVALID_FILE_ATTRIBUTES) return exe;
    }
    return {};
}

// ---------- queries ----------

void SearchEngine::runWorker(HANDLE ready) {
    WNDCLASSEXW wc{sizeof wc};
    wc.lpfnWndProc = &SearchEngine::workerProc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = kWorkerClass;
    RegisterClassExW(&wc);
    window_ = CreateWindowExW(0, kWorkerClass, L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, wc.hInstance, this);
    if (!window_) log::lastError("search: worker window");
    SetEvent(ready);
    if (!window_) return;

    places_.home = withSlash(fold(knownFolder(FOLDERID_Profile)));
    const std::wstring windows = knownFolder(FOLDERID_Windows);
    places_.windows = withSlash(fold(windows));
    for (const auto& id : {FOLDERID_Desktop, FOLDERID_Documents, FOLDERID_Downloads, FOLDERID_Pictures, FOLDERID_Videos, FOLDERID_Music})
        places_.own.push_back(withSlash(fold(knownFolder(id))));
    quiet_ = quietTerms(windows);
    loadHistory();

    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) DispatchMessageW(&msg);
}

LRESULT CALLBACK SearchEngine::workerProc(HWND w, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_NCCREATE) SetWindowLongPtrW(w, GWLP_USERDATA, LONG_PTR(reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams));
    auto* self = reinterpret_cast<SearchEngine*>(GetWindowLongPtrW(w, GWLP_USERDATA));
    if (!self) return DefWindowProcW(w, msg, wp, lp);
    switch (msg) {
    case kQuery: self->begin(); return 0;
    case kNext:
        if (DWORD(wp) == self->ticket_) self->advance();  // else a newer query began since
        return 0;
    case kRest:
        KillTimer(w, kRetry);
        ++self->ticket_;
        self->steps_.clear();
        self->q_ = {};
        std::vector<Found>().swap(self->found_);
        return 0;
    case kOpened: {
        std::vector<Item> items;
        { std::lock_guard l(self->mutex_); items.swap(self->openedItems_); }
        for (const auto& i : items) self->history_.add(historyId(i), today());
        self->saveHistory();
        return 0;
    }
    case kClear:
        self->history_.clear();
        self->saveHistory();
        return 0;
    case kApps:
        if (!self->q_.tokens.empty()) self->answer(self->step_ >= self->steps_.size());
        return 0;
    case WM_TIMER:
        KillTimer(w, kRetry);
        self->ask();
        return 0;
    case WM_COPYDATA: {
        const auto& c = *reinterpret_cast<const COPYDATASTRUCT*>(lp);
        if (reinterpret_cast<HWND>(wp) != self->everything_ || DWORD(c.dwData) != self->ticket_) return FALSE;
        self->receive(c);  // Everything waits meanwhile: only take the names, rank afterwards
        PostMessageW(w, kNext, self->ticket_, 0);
        return TRUE;
    }
    case WM_DESTROY:
        self->window_ = nullptr;
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(w, msg, wp, lp);
}

void SearchEngine::begin() {
    KillTimer(window_, kRetry);
    ++ticket_;
    Query next;
    {
        std::lock_guard l(mutex_);
        if (id_ == pendingId_) return;  // several key presses, one of the messages did it already
        next = pending_;
        id_ = pendingId_;
    }
    // What was found for "rep" already shows the right rows for "repo": the new answer refines them.
    if (next.raw || q_.raw) found_.clear();
    q_ = std::move(next);
    if (!q_.raw) std::erase_if(found_, [&](const Found& f) { return matchScore(q_, f.foldedName) == 0; });
    for (auto& f : found_) f.checked = false;  // it may have been changed or deleted since
    total_ = DWORD(found_.size());
    steps_.clear();
    step_ = 0;
    command_.reset();
    if (session::isOpenPrevious(q_.folded)) {
        const auto s = session::summary();
        command_ = Item{Item::Kind::App, session::Restorer::running() ? L"Stop opening the previous session" : s.found ? L"Open previous session" : L"No previous session yet",
                        s.apps, kOpenPrevious, s.saved};
    }
    if (!q_.tokens.empty() && !q_.math) {
        if (q_.raw) steps_ = {q_.text};
        else {
            steps_ = {prefixSearch(q_) + quiet_, q_.text + quiet_, q_.text};
            for (const auto& [id, use] : history_.uses()) {  // opened before: always among the candidates
                const auto slash = id.rfind(L'\\');
                if (slash == std::wstring::npos || id.starts_with(L"app:")) continue;
                if (matchScore(q_, fold(std::wstring_view(id).substr(slash + 1))) == 0) continue;
                const DWORD a = GetFileAttributesW(id.c_str());
                if (a != INVALID_FILE_ATTRIBUTES) addFound(id.substr(slash + 1), id.substr(0, slash), (a & FILE_ATTRIBUTE_DIRECTORY) != 0);
            }
        }
    }
    answer(steps_.empty());
    ask();
}

void SearchEngine::advance() {
    ++step_;
    // The last question looks into the system folders as well; only when the others found next to nothing.
    if (!q_.raw && step_ + 1 == steps_.size() && found_.size() >= kMaxFiles) ++step_;
    answer(step_ >= steps_.size());
    ask();
}

void SearchEngine::ask() {
    if (step_ >= steps_.size()) return;
    everything_ = FindWindowW(kEverythingClass, nullptr);
    DWORD_PTR loaded = 0;
    if (!everything_ || !SendMessageTimeoutW(everything_, kEverythingIpc, kIsDbLoaded, 0, SMTO_ABORTIFHUNG, 1000, &loaded) || !loaded) {
        later();
        return;
    }
    engine_ = EngineState::Ready;
    const std::wstring& text = steps_[step_];
    std::vector<BYTE> data(sizeof(IpcQuery) + (text.size() + 1) * sizeof(wchar_t));
    const IpcQuery head{DWORD(reinterpret_cast<UINT_PTR>(window_)), ++ticket_, 0, 0, kMaxResults};
    std::memcpy(data.data(), &head, sizeof head);
    std::memcpy(data.data() + sizeof head, text.c_str(), (text.size() + 1) * sizeof(wchar_t));
    COPYDATASTRUCT c{kCopyDataQueryW, DWORD(data.size()), data.data()};
    DWORD_PTR taken = 0;
    if (!SendMessageTimeoutW(everything_, WM_COPYDATA, WPARAM(window_), LPARAM(&c), SMTO_ABORTIFHUNG, 3000, &taken) || !taken) later();
}

void SearchEngine::later() {
    if (!everything_ && !startedAt_) {
        const std::wstring exe = everythingExe();
        startedAt_ = GetTickCount64();
        STARTUPINFOW si{sizeof si};
        PROCESS_INFORMATION pi{};
        std::wstring line = L"\"" + exe + L"\" -startup";
        if (exe.empty()) {
            engine_ = EngineState::Missing;
        } else if (CreateProcessW(exe.c_str(), line.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi)) {
            log::write("search: Everything started");
            CloseHandle(pi.hThread);
            CloseHandle(pi.hProcess);
            engine_ = EngineState::Loading;
        } else {
            log::lastError("search: start Everything");
            engine_ = EngineState::Missing;
        }
    } else if (!everything_ && GetTickCount64() - startedAt_ > kStartMs) {
        engine_ = EngineState::Missing;
    } else if (everything_) {
        engine_ = EngineState::Loading;
        startedAt_ = 0;  // it runs; if it ends later, it is started again
    }
    if (engine_ == EngineState::Missing) {
        startedAt_ = 0;  // the next search looks again
        step_ = steps_.size();
        answer(true);
        return;
    }
    answer(false);
    SetTimer(window_, kRetry, kRetryMs, nullptr);
}

void SearchEngine::receive(const COPYDATASTRUCT& c) {
    if (c.cbData < sizeof(IpcList)) return;
    IpcList list;
    std::memcpy(&list, c.lpData, sizeof list);
    const std::size_t count = std::min<std::size_t>(list.count, (c.cbData - sizeof list) / sizeof(IpcItem));
    const auto* items = reinterpret_cast<const IpcItem*>(static_cast<const BYTE*>(c.lpData) + sizeof list);
    std::unordered_set<std::wstring> known;
    for (const auto& f : found_) known.insert(joined(f.dir, f.name));
    for (std::size_t i = 0; i < count; ++i) {
        const wchar_t *name = textAt(c, items[i].nameOffset), *dir = textAt(c, items[i].pathOffset);
        if (!name || !dir || !*name) continue;
        if (known.insert(joined(dir, name)).second) addFound(name, dir, (items[i].flags & (kItemFolder | kItemDrive)) != 0);
    }
    total_ = std::max(total_, list.total);
}

void SearchEngine::addFound(std::wstring name, std::wstring dir, bool folder) {
    Found f;
    f.foldedName = fold(name);
    f.foldedDir = withSlash(fold(dir));
    f.name = std::move(name);
    f.dir = std::move(dir);
    f.folder = folder;
    found_.push_back(std::move(f));
}

void SearchEngine::answer(bool done) {
    Answer a;
    a.id = id_;
    a.done = done;
    a.engine = q_.math || q_.tokens.empty() ? EngineState::Ready : engine_;
    a.total = total_;
    const std::int64_t day = today();

    std::shared_ptr<const std::vector<App>> apps;
    { std::lock_guard l(mutex_); apps = apps_; }
    if (apps && !q_.tokens.empty()) {
        std::vector<std::pair<int, const App*>> best;
        for (const auto& app : *apps) {
            // Next to arithmetic, as in the design: the calculator itself.
            int s = q_.math ? (app.id.starts_with(L"Microsoft.WindowsCalculator_") ? 1 : 0) : q_.raw ? 0 : matchScore(q_, app.folded, true);
            if (!q_.math && s < 48 && q_.folded.size() < 3) s = 0;  // "s" inside of some word says nothing
            if (s == 0) continue;
            s += history_.bonus(L"app:" + app.id, day);
            if (app.folded.starts_with(L"uninstall") || app.folded.starts_with(L"go cai dat")) s -= 40;
            best.emplace_back(s, &app);
        }
        std::stable_sort(best.begin(), best.end(), [](const auto& x, const auto& y) { return x.first > y.first; });
        for (std::size_t i = 0; i < best.size() && i < 6; ++i) a.apps.push_back({Item::Kind::App, best[i].second->name, {}, best[i].second->id});
    }

    if (command_) a.apps.insert(a.apps.begin(), *command_);

    // Names, folders and history first; the dates of the best are read from the disk, so only of a few.
    constexpr std::size_t kDated = 48;
    std::vector<Found*> best;
    for (auto& f : found_) {
        if (f.gone) continue;
        const int match = q_.raw ? 50 : matchScore(q_, f.foldedName);
        if (match == 0) continue;
        f.score = match + placeScore(places_, f.foldedDir, f.foldedName, f.folder) + (history_.empty() ? 0 : history_.bonus(joined(f.dir, f.name), day));
        best.push_back(&f);
    }
    const auto better = [](const Found* x, const Found* y) { return x->score != y->score ? x->score > y->score : x->foldedName.size() < y->foldedName.size(); };
    const std::size_t dated = std::min(kDated, best.size());
    std::partial_sort(best.begin(), best.begin() + std::ptrdiff_t(dated), best.end(), better);
    best.resize(dated);
    for (Found* f : best) {
        if (!f->checked) {
            WIN32_FILE_ATTRIBUTE_DATA d{};
            f->checked = true;
            if (GetFileAttributesExW(joined(f->dir, f->name).c_str(), GetFileExInfoStandard, &d)) {
                f->modified = d.ftLastWriteTime;
                f->size = ULONGLONG(d.nFileSizeHigh) << 32 | d.nFileSizeLow;
            } else {
                const DWORD e = GetLastError();
                f->gone = e == ERROR_FILE_NOT_FOUND || e == ERROR_PATH_NOT_FOUND;
            }
        }
        if (f->modified.dwHighDateTime) f->score += recencyScore(ageDays(f->modified));
    }
    std::erase_if(best, [](const Found* f) { return f->gone; });
    std::stable_sort(best.begin(), best.end(), better);
    for (std::size_t i = 0; i < best.size() && i < kMaxFiles; ++i) {
        const Found& f = *best[i];
        a.files.push_back({f.folder ? Item::Kind::Folder : Item::Kind::File, f.name, f.dir, joined(f.dir, f.name), f.modified, f.size});
    }
    {
        std::lock_guard l(mutex_);
        answer_ = std::move(a);
    }
    PostMessageW(notify_, kMsgAnswer, 0, 0);
}

void SearchEngine::loadHistory() {
    FILE* f = nullptr;
    if (_wfopen_s(&f, historyFile().c_str(), L"rb") || !f) return;
    std::string text;
    char buf[4096];
    for (std::size_t n; (n = fread(buf, 1, sizeof buf, f)) > 0 && text.size() < 1024 * 1024;) text.append(buf, n);
    fclose(f);
    history_.load(widen(text));
}

void SearchEngine::saveHistory() {
    const std::string text = narrow(history_.save());
    std::filesystem::path part = historyFile();
    part += L".part";
    FILE* f = nullptr;
    if (_wfopen_s(&f, part.c_str(), L"wb") || !f) { log::write("search: cannot write the history"); return; }
    const bool ok = fwrite(text.data(), 1, text.size(), f) == text.size();
    if (fclose(f) != 0 || !ok || !MoveFileExW(part.c_str(), historyFile().c_str(), MOVEFILE_REPLACE_EXISTING)) log::lastError("search: write the history");
}

// ---------- pictures ----------

void SearchEngine::runPictures() {
    const HRESULT com = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
    for (;;) {
        Job job;
        bool apps = false, work = false;
        {
            std::lock_guard l(mutex_);
            if (quit_) break;
            if (!jobs_.empty()) { job = std::move(jobs_.front()); jobs_.pop_front(); work = true; }
            else if (appsDue_) { apps = work = true; appsDue_ = false; }
        }
        if (apps) loadApps();
        else if (work) {
            Picture p = makePicture(job);
            { std::lock_guard l(mutex_); done_.push_back(std::move(p)); }
            PostMessageW(notify_, kMsgPicture, 0, 0);
        } else {
            MsgWaitForMultipleObjects(1, &picturesWake_, FALSE, INFINITE, QS_ALLINPUT);  // shell extensions may need messages
        }
        MSG msg;
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) DispatchMessageW(&msg);
    }
    if (SUCCEEDED(com)) CoUninitialize();
}

void SearchEngine::loadApps() {
    auto list = std::make_shared<std::vector<App>>();
    ComPtr<IShellItem> folder;
    ComPtr<IEnumShellItems> items;
    if (FAILED(SHGetKnownFolderItem(FOLDERID_AppsFolder, KF_FLAG_DEFAULT, nullptr, IID_PPV_ARGS(&folder))) ||
        FAILED(folder->BindToHandler(nullptr, BHID_EnumItems, IID_PPV_ARGS(&items)))) {
        log::write("search: no list of apps");
        return;
    }
    ComPtr<IShellItem> item;
    while (items->Next(1, item.ReleaseAndGetAddressOf(), nullptr) == S_OK) {
        PWSTR name = nullptr, id = nullptr;
        if (SUCCEEDED(item->GetDisplayName(SIGDN_NORMALDISPLAY, &name)) && SUCCEEDED(item->GetDisplayName(SIGDN_PARENTRELATIVEPARSING, &id)))
            list->push_back({name, fold(name), id});
        CoTaskMemFree(name);
        CoTaskMemFree(id);
    }
    { std::lock_guard l(mutex_); apps_ = std::move(list); }
    PostMessageW(window_, kApps, 0, 0);
}

// The shell's own icon handler for web links (ieframe.dll) creates the Favorites folder again each time, in our process, and
// Controlled Folder Access then reports us. So: the icon the file names, or the one of the browser.
static HBITMAP webLinkIcon(const Item& item, int size) {
    wchar_t file[MAX_PATH] = L"";
    int index = 0;
    HICON icon = nullptr;
    if (!item.app()) {
        wchar_t raw[MAX_PATH];
        GetPrivateProfileStringW(L"InternetShortcut", L"IconFile", L"", raw, MAX_PATH, item.path.c_str());
        index = int(GetPrivateProfileIntW(L"InternetShortcut", L"IconIndex", 0, item.path.c_str()));
        if (!ExpandEnvironmentStringsW(raw, file, MAX_PATH)) file[0] = 0;
    }
    // Only a path on a drive: an icon on a server would make us connect to it.
    if (!file[0] || file[1] != L':' || SHDefExtractIconW(file, index, 0, &icon, nullptr, UINT(size)) != S_OK) {
        DWORD n = MAX_PATH;
        if (FAILED(AssocQueryStringW(ASSOCF_IS_PROTOCOL, ASSOCSTR_DEFAULTICON, L"https", nullptr, file, &n))) return nullptr;
        index = PathParseIconLocationW(file);
        if (SHDefExtractIconW(file, index, 0, &icon, nullptr, UINT(size)) != S_OK) return nullptr;
    }
    ICONINFO info{};
    if (GetIconInfo(icon, &info)) DeleteObject(info.hbmMask);
    DestroyIcon(icon);
    return info.hbmColor;
}

Picture SearchEngine::makePicture(const Job& job) {
    Picture p;
    p.key = job.thumbnail ? historyId(job.item) : iconKey(job.item);
    p.thumbnail = job.thumbnail;
    HBITMAP bmp = nullptr;
    if (webLink(job.item)) {
        p.icon = true;
        bmp = webLinkIcon(job.item, job.size);
        if (!bmp) return p;
    } else {
        ComPtr<IShellItemImageFactory> image;
        wchar_t self[MAX_PATH] = L"";
        if (command(job.item)) GetModuleFileNameW(nullptr, self, MAX_PATH);
        const std::wstring path = self[0] ? self : (job.item.app() ? L"shell:AppsFolder\\" : L"") + job.item.path;
        if (FAILED(SHCreateItemFromParsingName(path.c_str(), nullptr, IID_PPV_ARGS(&image)))) return p;
        SIIGBF flags = job.thumbnail && job.item.kind == Item::Kind::File ? SIIGBF_THUMBNAILONLY : SIIGBF_ICONONLY;
        p.icon = flags == SIIGBF_ICONONLY;
        if (job.thumbnail && !job.item.app()) {
            // A picture of a file that is only in the cloud would download it.
            const DWORD a = GetFileAttributesW(job.item.path.c_str());
            if (a != INVALID_FILE_ATTRIBUTES && a & (FILE_ATTRIBUTE_OFFLINE | FILE_ATTRIBUTE_RECALL_ON_DATA_ACCESS | FILE_ATTRIBUTE_RECALL_ON_OPEN))
                flags |= SIIGBF_INCACHEONLY;
        }
        const auto get = [&](SIIGBF how, int size) { return SUCCEEDED(image->GetImage({size, size}, how, &bmp)) && bmp; };
        if (!get(flags, job.size)) {
            if (!job.thumbnail || p.icon) return p;
            p.icon = true;
            if (!get(SIIGBF_ICONONLY, job.size)) return p;
        }
    }
    BITMAP b{};
    GetObjectW(bmp, sizeof b, &b);
    BITMAPINFO bi{};
    bi.bmiHeader = {sizeof(BITMAPINFOHEADER), b.bmWidth, -b.bmHeight, 1, 32, BI_RGB};
    p.bgra.resize(std::size_t(b.bmWidth) * std::size_t(b.bmHeight) * 4);
    const HDC dc = GetDC(nullptr);
    const bool ok = GetDIBits(dc, bmp, 0, UINT(b.bmHeight), p.bgra.data(), &bi, DIB_RGB_COLORS) == b.bmHeight;
    ReleaseDC(nullptr, dc);
    DeleteObject(bmp);
    if (!ok) { p.bgra.clear(); return p; }
    p.w = b.bmWidth;
    p.h = b.bmHeight;
    // The shell hands out premultiplied, straight and alpha-less bitmaps, and does not say which.
    bool alpha = false, straight = false;
    for (std::size_t i = 0; i < p.bgra.size(); i += 4) {
        const BYTE* c = &p.bgra[i];
        alpha = alpha || c[3];
        straight = straight || std::max({c[0], c[1], c[2]}) > c[3];
    }
    for (std::size_t i = 0; i < p.bgra.size(); i += 4) {
        BYTE* c = &p.bgra[i];
        if (!alpha) c[3] = 255;
        else if (straight) for (int k = 0; k < 3; ++k) c[k] = BYTE(c[k] * c[3] / 255);
    }
    return p;
}

// ---------- weather ----------

void SearchEngine::runWeather() {
    unsigned served = 0;
    for (;;) {
        std::wstring place;
        unsigned id = 0;
        {
            std::lock_guard l(mutex_);
            if (quit_) return;
            place = weatherPlace_;
            id = weatherId_;
        }
        if (id == served) { WaitForSingleObject(weatherWake_, INFINITE); continue; }
        served = id;
        WeatherAnswer a;
        a.id = id;
        std::wstring path = L"/v1/search?count=1&format=json&language=en&name=";
        for (const char ch : narrow(place)) {
            const auto c = static_cast<unsigned char>(ch);
            if ((c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z')) path += wchar_t(c);
            else { wchar_t hex[4]; swprintf_s(hex, L"%%%02X", c); path += hex; }
        }
        const auto number = [](const json::Value* v) { return v && v->type == json::Value::Type::Number ? std::optional(v->number) : std::nullopt; };
        std::string body;
        if (effects::httpsGet(L"geocoding-api.open-meteo.com", path.c_str(), body)) {
            a.state = WeatherAnswer::State::NotFound;
            const auto places = json::parse(body, 16, 65536);
            const auto* results = places.value ? places.value->find("results") : nullptr;
            if (results && results->type == json::Value::Type::Array && !results->array.empty()) {
                const auto& first = results->array.front();
                const auto lat = number(first.find("latitude")), lon = number(first.find("longitude"));
                if (const auto* n = first.find("name"); n && n->type == json::Value::Type::String) a.place = widen(n->string);
                wchar_t forecast[160];
                swprintf_s(forecast, L"/v1/forecast?latitude=%.3f&longitude=%.3f&current=temperature_2m,weather_code", lat.value_or(0), lon.value_or(0));
                a.state = WeatherAnswer::State::Offline;
                if (lat && lon && effects::httpsGet(L"api.open-meteo.com", forecast, body)) {
                    const auto now = json::parse(body, 16, 65536);
                    const auto* cur = now.value ? now.value->find("current") : nullptr;
                    const auto t = number(cur ? cur->find("temperature_2m") : nullptr), code = number(cur ? cur->find("weather_code") : nullptr);
                    if (t && code) { a.celsius = *t; a.code = int(*code); a.state = WeatherAnswer::State::Ok; }
                }
            }
        }
        { std::lock_guard l(mutex_); weatherAnswer_ = std::move(a); }
        PostMessageW(notify_, kMsgWeather, 0, 0);
    }
}

}  // namespace mc::search
