#pragma once
// The fingers on precision touchpads, through raw input: it also arrives while another program is in front, and needs no hook.
// It cannot keep the gestures of Windows from acting: those with three and four fingers have to be set to "Nothing" in Settings.
// Nothing arrives while no finger is on the pad. UI thread only.
#include <windows.h>

#include <map>
#include <vector>

#include "input/touchpad_gesture.h"

namespace mc {

class Touchpad {
public:
    ~Touchpad() { stop(); }
    bool start(HWND target);  // WM_INPUT goes to `target`
    void stop();
    bool active() const { return active_; }
    TouchEvent onInput(HRAWINPUT input);  // of WM_INPUT; the last gesture event of the message

    static bool windowsUsesGestures();  // the user's setting in Windows, only read

private:
    struct Finger { USHORT link; double x0, y0, mmX, mmY; };  // where its values are, and their unit
    struct Device {
        std::vector<BYTE> data;       // HIDP_PREPARSED_DATA
        std::vector<Finger> fingers;  // empty: not a touchpad we can read
        std::vector<TouchContact> down;
        ULONG missing = 0;            // contacts of this frame that come with the next reports
    };
    Device& device(HANDLE h);
    std::map<HANDLE, Device> devices_;
    std::vector<BYTE> buffer_;
    TouchpadGesture gesture_;
    bool active_ = false;
};

}  // namespace mc
