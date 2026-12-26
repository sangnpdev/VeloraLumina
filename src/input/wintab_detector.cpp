#include "input/wintab_detector.h"

namespace mc {

namespace {
// Virtual-key codes (from WinUser.h; duplicated so this module stays free of <windows.h>).
constexpr std::uint32_t kTab = 0x09, kLWin = 0x5B, kRWin = 0x5C;
constexpr std::uint32_t kCtrl = 0x11, kLCtrl = 0xA2, kRCtrl = 0xA3;
constexpr std::uint32_t kAlt = 0x12, kLAlt = 0xA4, kRAlt = 0xA5;
constexpr std::uint32_t kShift = 0x10, kLShift = 0xA0, kRShift = 0xA1;
constexpr std::uint32_t kLeft = 0x25, kUp = 0x26, kRight = 0x27, kDown = 0x28, kS = 0x53, kCapsLock = 0x14;
constexpr std::uint32_t kEsc = 0x1B, kQ = 0x51, kW = 0x57;

bool isAlt(std::uint32_t vk) { return vk == kAlt || vk == kLAlt || vk == kRAlt; }
bool isModifier(std::uint32_t vk) {
    return isAlt(vk) || vk == kCtrl || vk == kLCtrl || vk == kRCtrl || vk == kShift || vk == kLShift || vk == kRShift || vk == kLWin || vk == kRWin;
}
}  // namespace

void WinTabDetector::syncModifiers(bool ctrl, bool alt, bool shift, bool win) {
    ctrl_ = ctrl_ && ctrl;
    alt_ = alt_ && alt;
    shift_ = shift_ && shift;
    if (!win) lwin_ = rwin_ = winAlone_ = false;
}

WinTabDetector::Action WinTabDetector::onKey(const KeyEvent& e, bool desktopKeys, bool searchKey, bool searchTap, bool capsLock, bool altTab) {
    if (e.injected && !acceptInjected_) return Action::Pass;

    if (switching_ && !alt_) switching_ = false;  // its key-up went to an elevated window
    const bool repeat = e.down && e.vk == last_;
    if (e.down) last_ = e.vk;
    if (e.vk < eaten_.size() && eaten_[e.vk]) {
        if (!e.down || !repeat) eaten_[e.vk] = false;  // pressed anew: its key-up went to an elevated window
        if (!e.down || (repeat && !switching_)) return Action::Swallow;  // still held: its repeats are not for the next app either
    }
    if (switching_ && isAlt(e.vk) && !e.down) {
        switching_ = alt_ = false;
        return Action::SwitchCommit;
    }
    const bool begins = e.vk == kTab && e.down && altTab && alt_ && !ctrl_ && !lwin_ && !rwin_;
    if (e.down && e.vk < eaten_.size() && (begins || (switching_ && !isModifier(e.vk)))) {
        switching_ = true;
        eaten_[e.vk] = true;
        switch (e.vk) {
        case kTab: return shift_ ? Action::SwitchPrev : Action::SwitchNext;
        case kLeft: return Action::SwitchLeft;
        case kRight: return Action::SwitchRight;
        case kUp: return Action::SwitchUp;
        case kDown: return Action::SwitchDown;
        case kW: return Action::SwitchClose;
        case kQ: return Action::SwitchQuit;
        case kEsc: return Action::SwitchCancel;
        default: return Action::Swallow;  // Alt+letter is not meant for the app below
        }
    }

    if (e.vk == kLWin || e.vk == kRWin) {
        const bool wasHeld = lwin_ || rwin_;
        (e.vk == kLWin ? lwin_ : rwin_) = e.down;
        if (e.down) {
            if (!wasHeld) winAlone_ = true;  // first press; auto-repeat keeps the flag as it is
            return Action::Pass;
        }
        const bool tap = winAlone_ && !lwin_ && !rwin_;
        if (!lwin_ && !rwin_) winAlone_ = false;
        if (!tap) return Action::Pass;
        return searchTap ? Action::SearchWinUp : winKeyAlone_ ? Action::TriggerWinUp : Action::Pass;
    }
    if (e.down) winAlone_ = false;  // any other key makes it a Win chord (Win+E, Win+Tab, ...)

    switch (e.vk) {
    case kCtrl: case kLCtrl: case kRCtrl: ctrl_ = e.down; return Action::Pass;
    case kAlt: case kLAlt: case kRAlt: alt_ = e.down; return Action::Pass;
    case kShift: case kLShift: case kRShift: shift_ = e.down; return Action::Pass;
    case kCapsLock:
        if (capsSwallowed_) {  // held, or let go
            capsSwallowed_ = e.down;
            return Action::Swallow;
        }
        if (!e.down || !capsLock || ctrl_ || alt_ || shift_ || lwin_ || rwin_) return Action::Pass;
        capsSwallowed_ = true;
        return Action::Trigger;
    case kS:
        if (searchSwallowed_) {  // held, or let go
            searchSwallowed_ = e.down;
            return Action::Swallow;
        }
        if (!e.down || !searchKey || ctrl_ || alt_ || shift_ || !(lwin_ || rwin_)) return Action::Pass;  // Win+Shift+S stays the screenshot
        searchSwallowed_ = true;
        return Action::Search;
    case kLeft: case kRight:
        if (arrowSwallowed_ == e.vk) {  // held, or let go
            if (!e.down) arrowSwallowed_ = 0;
            return Action::Swallow;
        }
        if (!e.down || !desktopKeys || !ctrl_ || alt_ || !(lwin_ || rwin_)) return Action::Pass;
        arrowSwallowed_ = e.vk;
        return e.vk == kLeft ? Action::DesktopPrev : Action::DesktopNext;
    case kTab: break;
    default: return Action::Pass;
    }

    if (!e.down) {
        // Key-up of a Tab we swallowed: swallow it too, so no app sees a lone Tab-up.
        const bool swallowed = tabSwallowed_;
        tabSwallowed_ = false;
        return swallowed ? Action::Swallow : Action::Pass;
    }
    if (tabSwallowed_) return Action::Swallow;  // auto-repeat while held: one trigger per press
    // Win+Tab and Win+Shift+Tab. Combinations with Ctrl or Alt keep their Windows meaning.
    if ((lwin_ || rwin_) && !ctrl_ && !alt_) {
        tabSwallowed_ = true;
        return Action::Trigger;
    }
    return Action::Pass;
}

}  // namespace mc
