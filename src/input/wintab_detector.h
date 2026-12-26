#pragma once
// Pure state machine behind the Win+Tab takeover (Phase 5). Fed with every low-level keyboard event;
// tells the hook whether to pass the event on, swallow it, or swallow it and open the overview.
#include <array>
#include <cstdint>

namespace mc {

struct KeyEvent {
    std::uint32_t vk = 0;
    bool down = false;
    bool injected = false;  // LLKHF_INJECTED: synthetic input (ours or other tools')
};

class WinTabDetector {
public:
    // Trigger = swallow and open/close the overview. TriggerWinUp = the Win key-up of a lone Win tap: swallow
    // it, send the bridge chord, then re-inject the key-up, so the shell sees a Win chord and keeps Start closed.
    // DesktopPrev / DesktopNext = swallow and let the app switch desktops itself (Ctrl+Win+Left/Right).
    // Search = swallow and open the search panel (Win+S). SearchWinUp = the same for a lone Win tap, like TriggerWinUp.
    // Switch...: Alt+Tab, and every key while Alt stays down after it (ADR-024). SwitchCommit = the Alt key-up: swallow it, send our
    // chord, then re-inject it, so that the app in front does not take it for a tap of Alt and open its menu.
    enum class Action {
        Pass, Swallow, Trigger, TriggerWinUp, DesktopPrev, DesktopNext, Search, SearchWinUp,
        SwitchNext, SwitchPrev, SwitchLeft, SwitchRight, SwitchUp, SwitchDown, SwitchClose, SwitchQuit, SwitchCancel, SwitchCommit
    };

    // acceptInjected: also react to synthetic Win+Tab (tests only; in normal use synthetic input is
    // passed through, so our own injected keys can never loop back into the detector).
    // winKeyAlone: a Win tap with no other key in between also opens the overview (instead of Start).
    explicit WinTabDetector(bool acceptInjected = false, bool winKeyAlone = false)
        : acceptInjected_(acceptInjected), winKeyAlone_(winKeyAlone) {}

    // desktopKeys: the app takes Ctrl+Win+Left/Right now. searchKey: the app takes Win+S.
    // searchTap: a lone Win tap opens the search panel; it goes before winKeyAlone.
    // capsLock: CapsLock opens the overview. With Shift, Ctrl, Alt or Win it stays what it is.
    // altTab: the app takes Alt+Tab. Ctrl+Alt+Tab and Win+Alt+Tab stay with Windows.
    Action onKey(const KeyEvent& e, bool desktopKeys = false, bool searchKey = false, bool searchTap = false, bool capsLock = false, bool altTab = false);
    // What Windows says about the modifiers before a key-down. One that is up there is up here too: its key-up does not reach the
    // hook when an elevated window is in front, and it would count as held until it is pressed again.
    void syncModifiers(bool ctrl, bool alt, bool shift, bool win);
    // Windows' own switcher came up, since an elevated window hid Alt and Tab from us, and ours takes over: Alt is down.
    void joinSwitch() { alt_ = switching_ = true; }
    // The input desktop changed (lock screen, UAC, Ctrl+Alt+Del): key-ups over there never reach us, so nothing counts as held.
    void forgetKeys() { *this = WinTabDetector(acceptInjected_, winKeyAlone_); }

private:
    bool acceptInjected_, winKeyAlone_;
    bool lwin_ = false, rwin_ = false, ctrl_ = false, alt_ = false, shift_ = false;
    bool winAlone_ = false;  // Win is down and no other key was pressed since
    std::uint32_t arrowSwallowed_ = 0;  // same for Left / Right
    bool searchSwallowed_ = false;      // same for S
    bool capsSwallowed_ = false;        // same for CapsLock
    bool switching_ = false;            // Alt is down and Tab came with it
    std::uint32_t last_ = 0;            // the last key that went down: only that one repeats
    std::array<bool, 256> eaten_{};     // keys that went down while switching: their key-up is swallowed too
    bool tabSwallowed_ = false;  // the Tab key-down was swallowed: swallow its repeats and key-up too
};

}  // namespace mc
