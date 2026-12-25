#include "input/touchpad.h"

#include <hidsdi.h>

#include <algorithm>
#include <chrono>
#include <cmath>

#include "diagnostics/log.h"

namespace mc {

namespace {

constexpr USAGE kDigitizer = 0x0D, kTouchpad = 0x05, kDesktop = 0x01, kX = 0x30, kY = 0x31;
constexpr USAGE kTip = 0x42, kConfidence = 0x47, kContactId = 0x51, kContactCount = 0x54;

// Millimetres per logical unit. HID units: 0x11 = cm, 0x13 = inch, with a signed 4-bit power of ten.
double mmPerUnit(const HIDP_VALUE_CAPS& v, double fallbackMm) {
    const double logical = double(v.LogicalMax) - double(v.LogicalMin), physical = double(v.PhysicalMax) - double(v.PhysicalMin);
    if (logical <= 0) return 0;
    const double mm = v.Units == 0x11 ? 10.0 : v.Units == 0x13 ? 25.4 : 0.0;
    if (mm == 0 || physical <= 0) return fallbackMm / logical;
    const int power = int(v.UnitsExp & 0xF) - (v.UnitsExp & 8 ? 16 : 0);
    return physical * std::pow(10.0, power) * mm / logical;
}

}  // namespace

bool Touchpad::start(HWND target) {
    const RAWINPUTDEVICE d{kDigitizer, kTouchpad, RIDEV_INPUTSINK, target};
    active_ = RegisterRawInputDevices(&d, 1, sizeof d) != FALSE;
    if (!active_) log::lastError("RegisterRawInputDevices(touchpad)");
    return active_;
}

void Touchpad::stop() {
    if (!active_) return;
    const RAWINPUTDEVICE d{kDigitizer, kTouchpad, RIDEV_REMOVE, nullptr};
    RegisterRawInputDevices(&d, 1, sizeof d);
    active_ = false;
    devices_.clear();
    gesture_.reset();
}

Touchpad::Device& Touchpad::device(HANDLE h) {
    const auto [it, isNew] = devices_.try_emplace(h);
    Device& d = it->second;
    if (!isNew) return d;
    UINT size = 0;
    GetRawInputDeviceInfoW(h, RIDI_PREPARSEDDATA, nullptr, &size);
    d.data.resize(size);
    if (!size || GetRawInputDeviceInfoW(h, RIDI_PREPARSEDDATA, d.data.data(), &size) == UINT(-1)) return d;
    const auto data = reinterpret_cast<PHIDP_PREPARSED_DATA>(d.data.data());
    HIDP_CAPS caps{};
    if (HidP_GetCaps(data, &caps) != HIDP_STATUS_SUCCESS || !caps.NumberInputValueCaps) return d;
    USHORT n = caps.NumberInputValueCaps;
    std::vector<HIDP_VALUE_CAPS> values(n);
    if (HidP_GetValueCaps(HidP_Input, values.data(), &n, data) != HIDP_STATUS_SUCCESS) return d;
    values.resize(n);
    const auto find = [&](USHORT link, USAGE usage) {
        return std::find_if(values.begin(), values.end(), [&](const HIDP_VALUE_CAPS& v) {
            return !v.IsRange && v.LinkCollection == link && v.UsagePage == kDesktop && v.NotRange.Usage == usage;
        });
    };
    for (const auto& v : values) {
        if (v.IsRange || v.UsagePage != kDigitizer || v.NotRange.Usage != kContactId) continue;
        const auto x = find(v.LinkCollection, kX), y = find(v.LinkCollection, kY);
        if (x == values.end() || y == values.end()) continue;
        d.fingers.push_back({v.LinkCollection, double(x->LogicalMin), double(y->LogicalMin), mmPerUnit(*x, 100.0), mmPerUnit(*y, 60.0)});
    }
    std::sort(d.fingers.begin(), d.fingers.end(), [](const Finger& a, const Finger& b) { return a.link < b.link; });
    log::write("touchpad: %zu fingers per report", d.fingers.size());
    return d;
}

TouchEvent Touchpad::onInput(HRAWINPUT input) {
    UINT size = 0;
    if (GetRawInputData(input, RID_INPUT, nullptr, &size, sizeof(RAWINPUTHEADER)) != 0 || !size) return {};
    if (buffer_.size() < size) buffer_.resize(size);
    if (GetRawInputData(input, RID_INPUT, buffer_.data(), &size, sizeof(RAWINPUTHEADER)) == UINT(-1)) return {};
    auto* raw = reinterpret_cast<RAWINPUT*>(buffer_.data());
    if (raw->header.dwType != RIM_TYPEHID || !raw->header.hDevice) return {};
    Device& d = device(raw->header.hDevice);
    if (d.fingers.empty()) return {};
    const auto data = reinterpret_cast<PHIDP_PREPARSED_DATA>(d.data.data());
    const double now = std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();

    TouchEvent last;
    for (DWORD i = 0; i < raw->data.hid.dwCount; ++i) {
        const auto report = reinterpret_cast<PCHAR>(raw->data.hid.bRawData + std::size_t(i) * raw->data.hid.dwSizeHid);
        const ULONG bytes = raw->data.hid.dwSizeHid;
        ULONG count = 0;
        if (HidP_GetUsageValue(HidP_Input, kDigitizer, 0, kContactCount, &count, data, report, bytes) != HIDP_STATUS_SUCCESS) continue;
        // More fingers than fit into one report: the first one says how many there are, the next ones say 0.
        if (count > 0) {
            d.down.clear();
            d.missing = count;
        }
        for (const Finger& f : d.fingers) {
            if (d.missing == 0) break;
            --d.missing;
            USAGE on[16];
            ULONG buttons = ULONG(std::size(on)), id = 0, x = 0, y = 0;
            if (HidP_GetUsages(HidP_Input, kDigitizer, f.link, on, &buttons, data, report, bytes) != HIDP_STATUS_SUCCESS) continue;
            const auto pressed = [&](USAGE u) { return std::find(on, on + buttons, u) != on + buttons; };
            if (!pressed(kTip) || !pressed(kConfidence)) continue;  // lifted, or a palm
            if (HidP_GetUsageValue(HidP_Input, kDigitizer, f.link, kContactId, &id, data, report, bytes) != HIDP_STATUS_SUCCESS ||
                HidP_GetUsageValue(HidP_Input, kDesktop, f.link, kX, &x, data, report, bytes) != HIDP_STATUS_SUCCESS ||
                HidP_GetUsageValue(HidP_Input, kDesktop, f.link, kY, &y, data, report, bytes) != HIDP_STATUS_SUCCESS) continue;
            d.down.push_back({id, (double(x) - f.x0) * f.mmX, (double(y) - f.y0) * f.mmY});
        }
        if (d.missing > 0) continue;
        const TouchEvent e = gesture_.feed(now, d.down);
        // Several reports in one message: a begin or an end must not get lost behind a move.
        if (e.kind != TouchEvent::Kind::None && (last.kind == TouchEvent::Kind::None || last.kind == TouchEvent::Kind::SwipeMove || e.kind != TouchEvent::Kind::SwipeMove)) last = e;
    }
    return last;
}

bool Touchpad::windowsUsesGestures() {
    const auto on = [](const wchar_t* name) {
        DWORD v = 1, size = sizeof v;  // missing: the default of Windows, on
        RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\PrecisionTouchPad", name, RRF_RT_REG_DWORD, nullptr, &v, &size);
        return v != 0;
    };
    return on(L"ThreeFingerSlideEnabled") || on(L"ThreeFingerTapEnabled") || on(L"FourFingerSlideEnabled");
}

}  // namespace mc
