#pragma once
// Which app a window belongs to, what the app is called and what it looks like.
#include <windows.h>

#include <string>
#include <vector>

namespace mc {

struct AppIdentity {
    std::wstring exe;       // of the window's process; empty: it cannot be asked
    std::wstring id;        // app user model id of the window or, for a packaged app, of the process; often empty
    std::wstring relaunch;  // what the window told the taskbar to start it with; often empty
};
AppIdentity identifyWindow(HWND h);  // needs COM

std::wstring processPath(DWORD pid);

struct Pixels {
    int w = 0, h = 0;
    std::vector<BYTE> bgra;  // premultiplied, top down; empty = there is none
};
Pixels pixelsOf(HBITMAP bmp);  // and deletes it

// These read files and ask the shell: not on the UI thread. An installed app (also a web page installed as one) goes before its exe.
std::wstring appName(const std::wstring& id, const std::wstring& exe);
Pixels appIcon(const std::wstring& id, const std::wstring& exe, int size);

}  // namespace mc
