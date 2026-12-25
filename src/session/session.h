#pragma once
// "open prev" (ADR-022): the open apps and the places of their windows are written to one file when the Windows session ends, and
// can be started again one after the other. Win32 side of session_core.
#include <windows.h>

#include <atomic>
#include <optional>
#include <string>
#include <thread>

#include "desktop/desktop_state.h"
#include "session/session_core.h"

namespace mc::session {

std::wstring file();  // %LOCALAPPDATA%\MissionControl\session.json

// Needs COM. Quick (it runs while Windows waits to shut down). `desktops`: null = only the current one.
Snapshot capture(const std::optional<DesktopState>& desktops);
bool save(const Snapshot& s, const std::wstring& path = file());  // replaces the file; an empty snapshot leaves it alone
std::optional<Snapshot> load(const std::wstring& path = file());

struct Summary { bool found = false; FILETIME saved{}; std::wstring apps; };
Summary summary();  // for the search panel; reads the file

// Starts what is not open yet, light apps first, each after the windows of the one before are in place. One thread, only while
// it has something to do.
class Restorer {
public:
    ~Restorer() { stop(); }
    void start(Snapshot s, std::optional<DesktopState> desktops);
    void cancel() { if (stop_) SetEvent(stop_); }  // what is already started stays
    void stop();    // and waits for the thread
    static bool running() { return running_; }

private:
    void run(Snapshot s, std::optional<DesktopState> desktops);
    bool wait(DWORD ms) const { return WaitForSingleObject(stop_, ms) == WAIT_TIMEOUT; }  // false: stop
    static std::atomic<bool> running_;
    std::thread thread_;
    HANDLE stop_ = nullptr;
};

}  // namespace mc::session
