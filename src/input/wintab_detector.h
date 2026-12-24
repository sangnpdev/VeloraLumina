#pragma once
// Pure state machine behind the Win+Tab takeover (Phase 5). Fed with every low-level keyboard event;
// tells the hook whether to pass the event on, swallow it, or swallow it and open the overview.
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
    // DesktopPrev / DesktopNext = swallow and let the overview switch desktops itself (Ctrl+Win+Left/Right).
    enum class Action { Pass, Swallow, Trigger, TriggerWinUp, DesktopPrev, DesktopNext };

    // acceptInjected: also react to synthetic Win+Tab (tests only; in normal use synthetic input is
    // passed through, so our own injected keys can never loop back into the detector).
    // winKeyAlone: a Win tap with no other key in between also opens the overview (instead of Start).
    explicit WinTabDetector(bool acceptInjected = false, bool winKeyAlone = false)
        : acceptInjected_(acceptInjected), winKeyAlone_(winKeyAlone) {}

    // desktopKeys: the overview is open and takes Ctrl+Win+Left/Right.
    Action onKey(const KeyEvent& e, bool desktopKeys = false);

private:
    bool acceptInjected_, winKeyAlone_;
    bool lwin_ = false, rwin_ = false, ctrl_ = false, alt_ = false;
    bool winAlone_ = false;  // Win is down and no other key was pressed since
    std::uint32_t arrowSwallowed_ = 0;  // same for Left / Right
    bool tabSwallowed_ = false;  // the Tab key-down was swallowed: swallow its repeats and key-up too
};

}  // namespace mc
