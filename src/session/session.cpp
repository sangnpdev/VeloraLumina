#include "session/session.h"

#include <appmodel.h>
#include <psapi.h>
#include <shellapi.h>
#include <shlobj.h>
#include <exdisp.h>
#include <shlwapi.h>
#include <tlhelp32.h>
#include <wrl/client.h>

#include <propvarutil.h>
#include <initguid.h> // the keys below are defined in this file
#include <propkey.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <map>
#include <vector>

#include "desktop/window_mover.h"
#include "diagnostics/log.h"
#include "window/window_manager.h"

namespace mc::session {

using Microsoft::WRL::ComPtr;

std::atomic<bool> Restorer::running_{false};

namespace {

constexpr wchar_t kAppsFolder[] = L"shell:AppsFolder\\";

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
std::wstring lower(std::wstring s) {
    if (!s.empty()) CharLowerBuffW(s.data(), DWORD(s.size()));
    return s;
}
bool exists(const std::wstring& path) { return GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES; }

std::string hex(const DesktopId& id) {
    std::string s;
    for (const auto b : id.bytes) {
        s += "0123456789abcdef"[b >> 4];
        s += "0123456789abcdef"[b & 15];
    }
    return s;
}

std::wstring processPath(DWORD pid) {
    const HANDLE p = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!p) return {};
    wchar_t path[1024];
    DWORD n = DWORD(std::size(path));
    const bool ok = QueryFullProcessImageNameW(p, 0, path, &n) != FALSE;
    CloseHandle(p);
    return ok ? std::wstring(path, n) : std::wstring();
}

std::wstring packagedId(DWORD pid) {
    const HANDLE p = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!p) return {};
    wchar_t id[APPLICATION_USER_MODEL_ID_MAX_LENGTH];
    UINT32 n = UINT32(std::size(id));
    const bool ok = GetApplicationUserModelId(p, &n, id) == ERROR_SUCCESS;
    CloseHandle(p);
    return ok ? id : L"";
}

std::wstring text(IPropertyStore* store, REFPROPERTYKEY key) {
    PROPVARIANT v;
    PropVariantInit(&v);
    std::wstring s;
    if (SUCCEEDED(store->GetValue(key, &v)) && v.vt == VT_LPWSTR && v.pwszVal) s = v.pwszVal;
    PropVariantClear(&v);
    return s;
}

// Some apps have their window in "app\frontend\X.exe" or "app\version-1.2\X.exe", and the program to start one folder up.
std::wstring starterOf(const std::wstring& exe) {
    const auto name = exe.rfind(L'\\');
    if (name == std::wstring::npos || name == 0) return exe;
    const auto folder = exe.rfind(L'\\', name - 1);
    if (folder == std::wstring::npos) return exe;
    const std::wstring up = exe.substr(0, folder) + exe.substr(name);
    return exists(up) ? up : exe;
}

// Folders open in File Explorer: window -> folder.
std::map<HWND, std::wstring> explorerFolders() {
    std::map<HWND, std::wstring> out;
    ComPtr<IShellWindows> windows;
    long n = 0;
    if (FAILED(CoCreateInstance(CLSID_ShellWindows, nullptr, CLSCTX_ALL, IID_PPV_ARGS(&windows))) || FAILED(windows->get_Count(&n))) return out;
    for (long i = 0; i < n; ++i) {
        VARIANT at;
        VariantInit(&at);
        at.vt = VT_I4;
        at.lVal = i;
        ComPtr<IDispatch> item;
        ComPtr<IWebBrowserApp> browser;
        SHANDLE_PTR h = 0;
        if (windows->Item(at, &item) != S_OK || FAILED(item.As(&browser)) || FAILED(browser->get_HWND(&h))) continue;
        BSTR url = nullptr;
        wchar_t path[2048] = L"";
        DWORD size = DWORD(std::size(path));
        if (SUCCEEDED(browser->get_LocationURL(&url)) && url && *url && FAILED(PathCreateFromUrlW(url, path, &size, 0))) path[0] = 0;
        SysFreeString(url);
        out[reinterpret_cast<HWND>(h)] = path;  // empty: This PC and other places without a path
    }
    return out;
}

// What the window belongs to and what starts it. Empty file: it cannot be started again.
App identify(HWND h, const std::map<HWND, std::wstring>& folders) {
    App a;
    DWORD pid = 0;
    GetWindowThreadProcessId(h, &pid);
    const std::wstring exe = processPath(pid);
    if (exe.empty()) return a;
    a.exe = narrow(exe);
    if (const auto f = folders.find(h); f != folders.end()) {
        a.key = "folder:" + narrow(lower(f->second));
        a.file = a.exe;
        if (!f->second.empty()) a.args = "\"" + narrow(f->second) + "\"";
        return a;
    }
    std::wstring id, relaunch;
    ComPtr<IPropertyStore> store;
    if (SUCCEEDED(SHGetPropertyStoreForWindow(h, IID_PPV_ARGS(&store)))) {
        id = text(store.Get(), PKEY_AppUserModel_ID);
        relaunch = text(store.Get(), PKEY_AppUserModel_RelaunchCommand);
    }
    if (id.find(L'!') == std::wstring::npos)
        if (const std::wstring packaged = packagedId(pid); !packaged.empty()) id = packaged;
    a.key = narrow(id.empty() ? lower(starterOf(exe)) : id);  // the same after an update into another folder
    if (id.find(L'!') != std::wstring::npos) {
        a.file = narrow(kAppsFolder + id);
        return a;
    }
    wchar_t name[64] = L"";
    GetClassNameW(h, name, int(std::size(name)));
    // Frames of Store apps without an id, and programs that are nothing without what they were told to run.
    const std::wstring program = lower(PathFindFileNameW(exe.c_str()));
    if (wcscmp(name, L"ApplicationFrameWindow") == 0) return a;
    for (const wchar_t* host : {L"java.exe", L"javaw.exe", L"python.exe", L"pythonw.exe", L"node.exe", L"rundll32.exe", L"mshta.exe", L"wscript.exe"})
        if (program == host && relaunch.empty()) return a;
    std::wstring file = starterOf(exe), args;
    if (!relaunch.empty()) {
        args = PathGetArgsW(relaunch.c_str());
        file = relaunch;
        file.push_back(0);
        PathRemoveArgsW(file.data());
        PathUnquoteSpacesW(file.data());
        file.resize(wcslen(file.c_str()));
    }
    a.file = narrow(file);
    a.args = narrow(args);
    if (isBrowser(a) && program != L"firefox.exe" && program != L"zen.exe" && program != L"librewolf.exe")
        a.args += (a.args.empty() ? "" : " ") + std::string("--restore-last-session");  // Chromium: its windows and tabs, whatever its own setting
    return a;
}

std::map<std::wstring, int> memoryByProgram() {  // private MB, by file name
    std::map<std::wstring, int> out;
    std::map<std::wstring, std::uint64_t> bytes;
    const HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return out;
    PROCESSENTRY32W e{sizeof e};
    for (BOOL ok = Process32FirstW(snap, &e); ok; ok = Process32NextW(snap, &e)) {
        const HANDLE p = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, e.th32ProcessID);
        if (!p) continue;
        PROCESS_MEMORY_COUNTERS_EX m{sizeof m};
        if (GetProcessMemoryInfo(p, reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&m), sizeof m)) bytes[lower(e.szExeFile)] += m.PrivateUsage;
        CloseHandle(p);
    }
    CloseHandle(snap);
    for (const auto& [name, n] : bytes) out[name] = int(n / (1024 * 1024));
    return out;
}

bool isProcessRunning(const std::string& exe) {
    const std::wstring path = lower(widen(exe)), name = PathFindFileNameW(path.c_str());
    const HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return false;
    PROCESSENTRY32W e{sizeof e};
    bool found = false;
    for (BOOL ok = Process32FirstW(snap, &e); ok && !found; ok = Process32NextW(snap, &e)) found = lower(e.szExeFile) == name;
    CloseHandle(snap);
    return found;
}

// Apps in the notification area keep their main window hidden. Only the toolkits such apps are made with: other hidden windows
// belong to services and helpers.
bool isTrayWindow(HWND h) {
    if (IsWindowVisible(h) || GetWindow(h, GW_OWNER) || !GetWindowTextLengthW(h)) return false;
    const LONG_PTR style = GetWindowLongPtrW(h, GWL_STYLE);
    if ((style & WS_CAPTION) != WS_CAPTION || !(style & WS_THICKFRAME) || (GetWindowLongPtrW(h, GWL_EXSTYLE) & WS_EX_TOOLWINDOW)) return false;
    wchar_t name[64] = L"";
    GetClassNameW(h, name, int(std::size(name)));
    return wcscmp(name, L"Chrome_WidgetWin_1") == 0 || (wcsncmp(name, L"Qt", 2) == 0 && wcsstr(name, L"QWindowIcon"));
}

Box box(const RECT& r) { return {r.left, r.top, r.right - r.left, r.bottom - r.top}; }
RECT rect(const Box& b) { return {b.x, b.y, b.x + b.w, b.y + b.h}; }

struct Live { HWND hwnd; std::uint64_t title; std::string desktop; };

// Every window an overview would show, on every desktop: top to bottom.
std::vector<Live> liveWindows(const WindowManager& wm, const std::optional<DesktopState>& desktops) {
    std::vector<Live> out;
    const auto add = [&](const GUID* desktop, const std::string& name) {
        for (const auto& w : wm.enumerate({}, desktop))
            if (std::none_of(out.begin(), out.end(), [&](const Live& l) { return l.hwnd == w.hwnd; })) out.push_back({w.hwnd, titleHash(w.title), name});
    };
    const int current = desktops ? desktops->current : -1;
    add(nullptr, current >= 0 ? hex(desktops->desktops[std::size_t(current)].id) : "");
    for (int i = 0; desktops && i < int(desktops->desktops.size()); ++i) {
        if (i == current) continue;
        GUID g;
        std::copy(desktops->desktops[std::size_t(i)].id.bytes.begin(), desktops->desktops[std::size_t(i)].id.bytes.end(), reinterpret_cast<BYTE*>(&g));
        add(&g, hex(desktops->desktops[std::size_t(i)].id));
    }
    return out;
}

bool isInPlace(HWND h, const Window& w) {
    if (w.minimized) return IsIconic(h) != FALSE;
    RECT r{};
    if (IsIconic(h) || (IsZoomed(h) != FALSE) != w.maximized || !GetWindowRect(h, &r)) return false;
    const Box b = box(r);
    return std::abs(b.x - w.rect.x) <= 2 && std::abs(b.y - w.rect.y) <= 2 && std::abs(b.w - w.rect.w) <= 2 && std::abs(b.h - w.rect.h) <= 2;
}

// Asynchronous calls only: an app that is still starting must not hold us up.
void place(HWND h, Window w) {
    if (isInPlace(h, w)) return;
    const RECT wanted = rect(w.rect);
    if (!w.minimized && !MonitorFromRect(&wanted, MONITOR_DEFAULTTONULL)) {  // its monitor is gone: into the primary one
        MONITORINFO mi{sizeof mi};
        GetMonitorInfoW(MonitorFromPoint({0, 0}, MONITOR_DEFAULTTOPRIMARY), &mi);
        const Box area = box(mi.rcWork);
        w.rect.w = std::min(w.rect.w, area.w);
        w.rect.h = std::min(w.rect.h, area.h);
        w.rect.x = area.x + (area.w - w.rect.w) / 2;
        w.rect.y = area.y + (area.h - w.rect.h) / 2;
        w.restored = w.rect;
    }
    WINDOWPLACEMENT p{sizeof p};
    p.flags = WPF_ASYNCWINDOWPLACEMENT;
    p.rcNormalPosition = rect(w.restored);
    p.ptMinPosition = p.ptMaxPosition = {-1, -1};
    p.showCmd = SW_SHOWNOACTIVATE;  // first: a maximized window stays on its monitor otherwise
    if (!w.minimized) SetWindowPlacement(h, &p);
    if (w.minimized) {
        if (w.maximized) p.flags |= WPF_RESTORETOMAXIMIZED;
        p.showCmd = SW_SHOWMINNOACTIVE;
        SetWindowPlacement(h, &p);
    } else if (w.maximized) {
        p.showCmd = SW_SHOWMAXIMIZED;
        SetWindowPlacement(h, &p);
    } else {
        SetWindowPos(h, nullptr, w.rect.x, w.rect.y, w.rect.w, w.rect.h, SWP_NOZORDER | SWP_NOACTIVATE | SWP_ASYNCWINDOWPOS);
    }
}

void startApp(const App& a) {
    const std::wstring file = widen(a.file), args = widen(a.args);
    const auto cut = file.starts_with(kAppsFolder) ? std::wstring::npos : file.rfind(L'\\');
    const std::wstring dir = cut == std::wstring::npos ? L"" : file.substr(0, cut);
    SHELLEXECUTEINFOW e{sizeof e};
    e.fMask = SEE_MASK_NOASYNC | SEE_MASK_FLAG_NO_UI;
    e.lpFile = file.c_str();
    e.lpParameters = args.empty() ? nullptr : args.c_str();
    e.lpDirectory = dir.empty() ? nullptr : dir.c_str();
    e.nShow = SW_SHOWNORMAL;
    if (!ShellExecuteExW(&e)) log::lastError("session: start an app");
}

std::wstring nameOf(const App& a) {
    const std::wstring file = widen(a.file);
    if (a.key.starts_with("folder:")) return L"File Explorer";
    if (file.starts_with(kAppsFolder)) {
        ComPtr<IShellItem> item;
        PWSTR name = nullptr;
        std::wstring s;
        if (SUCCEEDED(SHCreateItemFromParsingName(file.c_str(), nullptr, IID_PPV_ARGS(&item))) && SUCCEEDED(item->GetDisplayName(SIGDN_NORMALDISPLAY, &name))) s = name;
        CoTaskMemFree(name);
        if (!s.empty()) return s;
    }
    wchar_t name[128];
    DWORD n = DWORD(std::size(name));
    if (SUCCEEDED(AssocQueryStringW(ASSOCF_INIT_BYEXENAME, ASSOCSTR_FRIENDLYAPPNAME, widen(a.exe).c_str(), nullptr, name, &n)) && name[0]) return name;
    std::wstring stem = PathFindFileNameW(widen(a.exe).c_str());
    return stem.substr(0, stem.rfind(L'.'));
}

}  // namespace

std::wstring file() { return log::directory() + L"\\session.json"; }

Snapshot capture(const std::optional<DesktopState>& desktops) {
    const auto t0 = std::chrono::steady_clock::now();
    Snapshot s;
    s.savedAt = std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count();
    WindowManager wm;
    wm.init();
    const auto folders = explorerFolders();
    const auto memory = memoryByProgram();
    const auto appOf = [&](HWND h) -> App* {
        App a = identify(h, folders);
        if (a.file.empty()) return nullptr;
        const auto known = std::find_if(s.apps.begin(), s.apps.end(), [&](const App& o) { return o.key == a.key; });
        if (known != s.apps.end()) return &*known;
        const auto m = memory.find(lower(PathFindFileNameW(widen(a.exe).c_str())));
        a.memoryMb = m == memory.end() ? 0 : m->second;
        s.apps.push_back(std::move(a));
        return &s.apps.back();
    };
    for (const Live& l : liveWindows(wm, desktops)) {
        WINDOWPLACEMENT p{sizeof p};
        RECT r{};
        if (!GetWindowPlacement(l.hwnd, &p) || !GetWindowRect(l.hwnd, &r)) continue;
        App* a = appOf(l.hwnd);
        if (!a) continue;
        Window w;
        w.title = l.title;
        w.restored = box(p.rcNormalPosition);
        w.minimized = IsIconic(l.hwnd) != FALSE;
        w.maximized = w.minimized ? (p.flags & WPF_RESTORETOMAXIMIZED) != 0 : IsZoomed(l.hwnd) != FALSE;
        w.rect = w.minimized ? w.restored : box(r);
        w.desktop = l.desktop;
        a->windows.push_back(std::move(w));
    }
    std::vector<HWND> tray;
    EnumWindows([](HWND h, LPARAM lp) -> BOOL {
        if (isTrayWindow(h)) reinterpret_cast<std::vector<HWND>*>(lp)->push_back(h);
        return TRUE;
    }, reinterpret_cast<LPARAM>(&tray));
    for (const HWND h : tray) {
        App a = identify(h, folders);
        // A browser keeps hidden windows of its own; an app with another window is there already.
        if (a.file.empty() || isBrowser(a) || std::any_of(s.apps.begin(), s.apps.end(), [&](const App& o) { return o.exe == a.exe; })) continue;
        appOf(h);
    }
    log::write("session: %zu apps, %.0f ms", s.apps.size(), std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count());
    return s;
}

bool save(const Snapshot& s, const std::wstring& path) {
    if (s.apps.empty()) return false;
    const std::wstring tmp = path + L".tmp";
    const std::string json = toJson(s);
    FILE* f = nullptr;
    if (_wfopen_s(&f, tmp.c_str(), L"wb") || !f) { log::write("session: cannot write the file"); return false; }
    const bool wrote = fwrite(json.data(), 1, json.size(), f) == json.size();
    fclose(f);
    if (wrote && MoveFileExW(tmp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) return true;
    DeleteFileW(tmp.c_str());
    log::write("session: the file could not be saved");
    return false;
}

std::optional<Snapshot> load(const std::wstring& path) {
    FILE* f = nullptr;
    if (_wfopen_s(&f, path.c_str(), L"rb") || !f) return {};
    std::string json;
    char part[8192];
    for (std::size_t n; (n = fread(part, 1, sizeof part, f)) > 0 && json.size() < 4u << 20;) json.append(part, n);
    fclose(f);
    auto s = fromJson(json);
    if (!s) log::write("session: the file is damaged");
    return s;
}

Summary summary() {
    Summary out;
    auto s = load();
    if (!s || s->apps.empty()) return out;
    out.found = true;
    const std::uint64_t ticks = std::uint64_t(s->savedAt + 11644473600ll) * 10000000ull;
    out.saved = {DWORD(ticks), DWORD(ticks >> 32)};
    sortForStart(s->apps);
    const HRESULT com = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    for (const App& a : s->apps) {
        out.apps += (out.apps.empty() ? L"" : L", ") + nameOf(a);
        if (a.windows.size() > 1) out.apps += L" (" + std::to_wstring(a.windows.size()) + L")";
    }
    if (SUCCEEDED(com)) CoUninitialize();
    return out;
}

void Restorer::start(Snapshot s, std::optional<DesktopState> desktops) {
    stop();
    stop_ = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (!stop_) return;
    running_ = true;
    thread_ = std::thread([this, s = std::move(s), desktops = std::move(desktops)]() mutable {
        const HRESULT com = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
        run(std::move(s), std::move(desktops));
        if (SUCCEEDED(com)) CoUninitialize();
        running_ = false;
    });
}

void Restorer::stop() {
    if (stop_) SetEvent(stop_);
    if (thread_.joinable()) thread_.join();
    if (stop_) CloseHandle(stop_);
    stop_ = nullptr;
}

void Restorer::run(Snapshot s, std::optional<DesktopState> desktops) {
    WindowManager wm;
    wm.init();
    sortForStart(s.apps);
    bool canMove = desktops && windowMoveSupported();
    const auto windowsOf = [&](const App& a) {
        const auto folders = a.key.starts_with("folder:") ? explorerFolders() : std::map<HWND, std::wstring>{};
        const std::wstring program = lower(PathFindFileNameW(widen(a.exe).c_str()));
        std::vector<Live> out;
        for (const Live& l : liveWindows(wm, desktops)) {
            DWORD pid = 0;
            GetWindowThreadProcessId(l.hwnd, &pid);
            if (lower(PathFindFileNameW(processPath(pid).c_str())) == program && identify(l.hwnd, folders).key == a.key) out.push_back(l);
        }
        return out;
    };
    // Gives every window that is there its place. True: none is missing.
    const auto arrange = [&](const App& a) {
        const auto live = windowsOf(a);
        std::vector<std::uint64_t> wanted, titles;
        for (const auto& w : a.windows) wanted.push_back(w.title);
        for (const auto& l : live) titles.push_back(l.title);
        const auto match = matchWindows(wanted, titles);
        for (std::size_t i = a.windows.size(); i-- > 0;) {  // the top one last
            if (match[i] < 0) continue;
            const Live& l = live[std::size_t(match[i])];
            const Window& w = a.windows[i];
            if (canMove && !w.desktop.empty() && !l.desktop.empty() && w.desktop != l.desktop) {
                const auto at = [&](const std::string& id) {
                    return std::find_if(desktops->desktops.begin(), desktops->desktops.end(), [&](const DesktopInfo& d) { return hex(d.id) == id; });
                };
                const auto from = at(l.desktop), to = at(w.desktop);
                if (from != desktops->desktops.end() && to != desktops->desktops.end() &&
                    moveWindowToDesktop(l.hwnd, from->id, to->id, *desktops) == MoveResult::Broken) canMove = false;
            }
            place(l.hwnd, w);
        }
        return std::find(match.begin(), match.end(), -1) == match.end();
    };

    std::vector<const App*> late;
    for (std::size_t i = 0; i < s.apps.size(); ++i) {
        const App& a = s.apps[i];
        const Weight weight = weightOf(a);
        const bool tray = a.windows.empty();
        // Opened by Windows or by the user. A running browser does not bring back more windows, it would only add an empty one.
        const std::size_t open = tray ? 0 : windowsOf(a).size();
        const bool there = tray ? isProcessRunning(a.exe) : open >= a.windows.size() || (open > 0 && weight == Weight::Browser);
        log::write("session: %zu of %zu, %s%s", i + 1, s.apps.size(), a.key.starts_with("folder:") ? "a folder" : a.exe.c_str(), there ? " (already open)" : "");
        if (!there) startApp(a);
        if (!tray) {
            const ULONGLONG limit = GetTickCount64() + (there ? 0 : weight == Weight::Heavy ? 60000 : 25000);
            while (windowsOf(a).size() < a.windows.size() && GetTickCount64() < limit)
                if (!wait(300)) return;
            if (!there && !wait(weight == Weight::Heavy ? 1500 : 800)) return;  // their titles, and their own idea of a place
            if (!arrange(a)) late.push_back(&a);
        }
        if (there) continue;
        // The app goes on loading after its window is there: the next one waits.
        if (!wait(weight == Weight::Heavy ? 5000 : 2000)) return;
        if (!tray) arrange(a);  // some put themselves back once they are ready
    }
    if (!late.empty() && wait(10000))
        for (const App* a : late) arrange(*a);
    log::write("session: done, %zu apps with fewer windows than before", late.size());
}

}  // namespace mc::session
