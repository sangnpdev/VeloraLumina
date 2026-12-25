#pragma once
// The search behind the panel (ADR-021). Everything (voidtools) finds the files over its documented window messages; we rank.
// Threads, each blocked while there is nothing to do: queries (Everything, ranking), pictures (shell: apps, icons,
// thumbnails; a slow file type never holds up a search) and, once somebody asks for it, weather. The UI thread only asks and
// takes: a kMsg* message says that something is ready. The latest query wins.
#include <windows.h>

#include <deque>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

#include "search/search_core.h"

namespace mc::search {

struct Item {
    enum class Kind { App, File, Folder } kind = Kind::File;
    std::wstring name;
    std::wstring dir;   // files: the folder they are in
    std::wstring path;  // files: the whole path; apps: the id below shell:AppsFolder
    FILETIME modified{};
    ULONGLONG size = 0;
    bool app() const { return kind == Kind::App; }
    bool operator==(const Item& o) const { return kind == o.kind && path == o.path; }
};

enum class EngineState { Ready, Loading, Missing };  // Missing: Everything is not installed or does not start

struct Answer {
    unsigned id = 0;
    bool done = false;          // false: better results may follow
    std::vector<Item> apps, files;
    DWORD total = 0;            // files found, before ours are picked
    EngineState engine = EngineState::Ready;
};

struct Picture {
    std::wstring key;
    bool thumbnail = false;
    bool icon = false;          // asked for a thumbnail, there is only an icon
    int w = 0, h = 0;
    std::vector<BYTE> bgra;     // premultiplied, top down; empty = there is none
};

struct WeatherAnswer {
    unsigned id = 0;
    enum class State { Ok, NotFound, Offline } state = State::Offline;
    std::wstring place;
    double celsius = 0;
    int code = 0;               // WMO weather code
};

class SearchEngine {
public:
    static constexpr UINT kMsgAnswer = WM_APP + 60, kMsgPicture = WM_APP + 61, kMsgWeather = WM_APP + 62;
    static constexpr std::size_t kMaxFiles = 12;

    ~SearchEngine() { stop(); }
    bool start(HWND notify);
    void stop();
    bool running() const { return worker_.joinable(); }

    void query(Query q, unsigned id);
    void rest();  // the panel closed: forgets the results
    static bool webLink(const Item& item);  // a .url or .website file, or an app that only opens a web page
    static bool command(const Item& item);  // something Velora does itself: "open prev"
    static bool canElevate(const Item& item);  // a program: "Run as administrator" makes sense
    void picture(const Item& item, int size, bool thumbnail);  // thumbnail: only the last one asked for matters
    void weather(std::wstring place, unsigned id);
    void opened(const Item& item);
    void clearHistory();

    Answer takeAnswer();
    std::vector<Picture> takePictures();
    WeatherAnswer takeWeather();

    // Files of one type share an icon; programs, shortcuts, folders and apps have their own.
    static std::wstring iconKey(const Item& item);
    static std::wstring everythingExe();  // empty: not installed

private:
    struct Found {  // a file Everything named, or one opened before
        std::wstring name, dir, foldedName, foldedDir;
        bool folder = false, checked = false, gone = false;
        FILETIME modified{};
        ULONGLONG size = 0;
        int score = 0;
    };
    struct App { std::wstring name, folded, id; };
    struct Job { Item item; int size = 0; bool thumbnail = false; };

    static LRESULT CALLBACK workerProc(HWND, UINT, WPARAM, LPARAM);
    void runWorker(HANDLE ready);
    void runPictures();
    void runWeather();
    void begin();                 // worker: the pending query
    void ask();                   // worker: the next step of it
    void later();                 // worker: Everything is not ready, look again soon
    void receive(const COPYDATASTRUCT& c);
    void addFound(std::wstring name, std::wstring dir, bool folder);
    void advance();               // worker: the reply to a step is in
    void answer(bool done);
    void loadHistory();
    void saveHistory();
    void loadApps();              // pictures thread
    Picture makePicture(const Job& job);

    HWND notify_ = nullptr;
    HWND window_ = nullptr;       // of the worker thread
    std::thread worker_, pictures_, weather_;
    HANDLE picturesWake_ = nullptr, weatherWake_ = nullptr;

    std::mutex mutex_;            // everything down to the blank line
    bool quit_ = false;
    Query pending_;
    unsigned pendingId_ = 0;
    std::vector<Item> openedItems_;
    Answer answer_;
    std::shared_ptr<const std::vector<App>> apps_;
    bool appsDue_ = false;
    std::deque<Job> jobs_;
    std::vector<Picture> done_;
    std::wstring weatherPlace_;
    unsigned weatherId_ = 0;
    WeatherAnswer weatherAnswer_;

    // Worker thread only.
    Query q_;
    unsigned id_ = 0;
    std::vector<std::wstring> steps_;
    std::optional<Item> command_;  // what the text asks Velora itself for
    std::size_t step_ = 0;
    DWORD ticket_ = 100;          // marks our question; a late reply to an older one is ignored
    HWND everything_ = nullptr;
    EngineState engine_ = EngineState::Ready;
    ULONGLONG startedAt_ = 0;     // when we started Everything
    std::vector<Found> found_;
    DWORD total_ = 0;
    History history_;
    Places places_;
    std::wstring quiet_;
};

}  // namespace mc::search
