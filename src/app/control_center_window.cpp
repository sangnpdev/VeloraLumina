#include "app/control_center_window.h"

#include <commdlg.h>
#include <dwmapi.h>
#include <shellapi.h>
#include <windowsx.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <map>

#include "core/windows_build.h"
#include "diagnostics/log.h"
#include "input/touchpad.h"
#include "effects/effects_renderer.h"
#include "effects/effects_themes.h"
#include "rendering/effect_preview_draw.h"
#include "rendering/frame_pacer.h"

namespace mc {

namespace {

constexpr wchar_t kClass[] = L"VeloraLuminaControlCenter";

#ifndef DWMWA_USE_IMMERSIVE_DARK_MODE
constexpr DWORD DWMWA_USE_IMMERSIVE_DARK_MODE = 20;
#endif
#ifndef DWMWA_WINDOW_CORNER_PREFERENCE
constexpr DWORD DWMWA_WINDOW_CORNER_PREFERENCE = 33;
#endif
#ifndef DWMWA_SYSTEMBACKDROP_TYPE
constexpr DWORD DWMWA_SYSTEMBACKDROP_TYPE = 38;
#endif
constexpr DWORD kDwmBackdropMainWindow = 2;  // DWMSBT_MAINWINDOW (Mica)
constexpr DWORD kDwmCornerRound = 2;         // DWMWCP_ROUND

enum CtrlId {
    ID_HOME_OPEN_OVERVIEW = 100,
    ID_HOME_TOGGLE_TRAFFIC,
    ID_HOME_TOGGLE_EFFECTS,
    ID_HOME_TOGGLE_DIMMER,
    ID_HOME_GOTO_MC,
    ID_HOME_GOTO_TRAFFIC,
    ID_HOME_GOTO_EFFECTS,

    ID_MC_TAKEOVER_WINTAB = 200,
    ID_MC_WINKEY_ALONE,
    ID_MC_CAPSLOCK,
    ID_MC_TOUCHPAD,
    ID_MC_SWITCHER,
    ID_MC_SLIDE_KEYS,
    ID_MC_SEARCH,
    ID_MC_SEARCH_WINKEY,
    ID_MC_CARD_TRAFFIC,
    ID_MC_MOVE_DESKTOPS,
    ID_MC_SAME_APP_CYCLE,
    ID_MC_BLUR_ENABLED,
    ID_MC_FEEL_SNAPPY,
    ID_MC_FEEL_BALANCED,
    ID_MC_FEEL_MAC,
    ID_MC_SLD_DIM,
    ID_MC_SLD_BLUR,
    ID_MC_SLD_HOVER,
    ID_MC_REC_HOTKEY,
    ID_MC_REC_APPEXPOSE,
    ID_MC_HC_TL,
    ID_MC_HC_TR,
    ID_MC_HC_BL,
    ID_MC_HC_BR,
    ID_MC_DIMMER_ENABLE,
    ID_MC_SLD_DIMMER,

    ID_TL_ENABLE = 300,
    ID_TL_TILING_HOTKEYS,
    ID_TL_MODE_ALL,
    ID_TL_MODE_VERIFIED,
    ID_TL_MODE_LISTED,
    ID_TL_ADD_APP,
    ID_TL_REFRESH,
    ID_TL_RESET_RULES,
    ID_TL_SUBTAB_DETECTED,
    ID_TL_SUBTAB_CUSTOM,
    ID_TL_SUBTAB_EXCLUDED,
    ID_TL_APP_TOGGLE,

    ID_FX_MASTER = 400,
    ID_FX_CLEAR_DEP,
    ID_FX_CELEBRATE,
    ID_FX_RETRY_GPU,
    ID_FX_RESET,
    ID_FX_SUBTAB_CATALOG,
    ID_FX_SUBTAB_PARAMS,
    ID_FX_SUBTAB_AUTO,
    ID_FX_SUBTAB_PERF,
    ID_FX_SUBTAB_THEMES,
    ID_FX_CAT_BASE = 420,  // 420..427 (All + 7 categories)
    ID_FX_CARD = 440,
    ID_FX_PARAM_ENABLE = 450,
    ID_FX_SLD_DENSITY,
    ID_FX_SLD_SIZE,
    ID_FX_SLD_SPEED,
    ID_FX_SLD_OPACITY,
    ID_FX_SLD_GLOW,
    ID_FX_SLD_WIND,
    ID_FX_SLD_WINDDIR,
    ID_FX_SLD_GRAVITY,
    ID_FX_SLD_DEPTH,
    ID_FX_SLD_MELT,
    ID_FX_SLD_RATIO,
    ID_FX_SLD_CURSTR,
    ID_FX_CHK_COLLISION,
    ID_FX_CHK_ACCUM,
    ID_FX_CHK_TASKBAR,
    ID_FX_CHK_CURSOR,
    ID_FX_CHK_FLASH,
    ID_FX_AUTO_ENABLE,
    ID_FX_AUTO_OVERRIDE,
    ID_FX_WEATHER_ENABLE,
    ID_FX_RULE_TOGGLE,
    ID_FX_QUAL_AUTO,
    ID_FX_QUAL_LOW,
    ID_FX_QUAL_BALANCED,
    ID_FX_QUAL_HIGH,
    ID_FX_FPS_30,
    ID_FX_FPS_60,
    ID_FX_FPS_120,
    ID_FX_FPS_144,
    ID_FX_FPS_180,
    ID_FX_FPS_240,
    ID_FX_SCOPE_ALL,
    ID_FX_SCOPE_PRIMARY,
    ID_FX_LAYER_OVER,
    ID_FX_LAYER_BEHIND,
    ID_FX_LAYER_BEHIND_FOCUSED,
    ID_FX_PAUSE_FS,
    ID_FX_PAUSE_BATT,
    ID_FX_REDUCE_MOTION,
    ID_FX_QUIET_MODE,
    ID_FX_ALLOW_POC,

    ID_FX_THEME_GRP_BASE = 600,  // 600..606 (All + 6 groups)
    ID_FX_THEME_CARD = 620,
    ID_FX_THEME_CLEAR,
    ID_FX_THEME_DECORATE,
    ID_FX_MORNING,
    ID_FX_BEDTIME_BASE = 630,  // 630..633
    ID_FX_PE_ADD = 640,
    ID_FX_PE_KIND,
    ID_FX_PE_DAY_DEC,
    ID_FX_PE_DAY_INC,
    ID_FX_PE_MON_DEC,
    ID_FX_PE_MON_INC,
    ID_FX_PE_YEAR_DEC,
    ID_FX_PE_YEAR_INC,
    ID_FX_PE_HOUR_DEC,
    ID_FX_PE_HOUR_INC,
    ID_FX_PE_RENAME,
    ID_FX_PE_DELETE,

    ID_SYS_AUTOSTART = 500,
    ID_SYS_LANG_EN,
    ID_SYS_LANG_VI,
    ID_SYS_OPEN_FOLDER,
    ID_SYS_EXPORT_CFG,
    ID_SYS_IMPORT_CFG,
    ID_SYS_RESET_MC,
    ID_SYS_CHECK_UPDATE,
    ID_SYS_OPEN_GITHUB,
};

D2D1_COLOR_F toColor(const ui::ColorRGBA& c) { return D2D1::ColorF(c.r, c.g, c.b, c.a); }
D2D1_RECT_F toRect(const Rect& r) { return D2D1::RectF(float(r.x), float(r.y), float(r.right()), float(r.bottom())); }
D2D1_ROUNDED_RECT rounded(const Rect& r, double rad) { return D2D1::RoundedRect(toRect(r), float(rad), float(rad)); }

std::wstring toWide(std::string_view s) {
    if (s.empty()) return {};
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), int(s.size()), nullptr, 0);
    std::wstring w(std::size_t(std::max(0, n)), L'\0');
    if (n > 0) MultiByteToWideChar(CP_UTF8, 0, s.data(), int(s.size()), w.data(), n);
    return w;
}

std::string toUtf8(std::wstring_view w) {
    if (w.empty()) return {};
    const int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), int(w.size()), nullptr, 0, nullptr, nullptr);
    std::string s(std::size_t(std::max(0, n)), '\0');
    if (n > 0) WideCharToMultiByte(CP_UTF8, 0, w.data(), int(w.size()), s.data(), n, nullptr, nullptr);
    return s;
}

// A one-line text prompt (a small native window with an edit box): Enter keeps the text, Esc or closing cancels.
// Modal to `owner`, which is disabled meanwhile. Used for a personal event's label.
bool promptText(HWND owner, const std::wstring& title, std::wstring& text) {
    static const wchar_t kPromptClass[] = L"VeloraTextPrompt";
    const HINSTANCE inst = GetModuleHandleW(nullptr);
    WNDCLASSEXW wc{sizeof wc};
    if (!GetClassInfoExW(inst, kPromptClass, &wc)) {
        wc = {sizeof wc};
        wc.lpfnWndProc = [](HWND h, UINT m, WPARAM w, LPARAM l) -> LRESULT {
            if (m == WM_CLOSE) { SetWindowLongPtrW(h, GWLP_USERDATA, 2); return 0; }
            return DefWindowProcW(h, m, w, l);
        };
        wc.hInstance = inst;
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.hbrBackground = HBRUSH(COLOR_WINDOW + 1);
        wc.lpszClassName = kPromptClass;
        RegisterClassExW(&wc);
    }
    const UINT dpi = GetDpiForWindow(owner);
    auto px = [&](int v) { return MulDiv(v, int(dpi), 96); };
    RECT orc{};
    GetWindowRect(owner, &orc);
    const int w = px(420), h = px(118);
    HWND dlg = CreateWindowExW(WS_EX_DLGMODALFRAME, kPromptClass, title.c_str(), WS_POPUP | WS_CAPTION | WS_SYSMENU,
                               (orc.left + orc.right - w) / 2, (orc.top + orc.bottom - h) / 2, w, h, owner, nullptr, inst, nullptr);
    if (!dlg) return false;
    HWND edit = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", text.c_str(), WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL | WS_TABSTOP,
                                px(14), px(16), w - px(44), px(28), dlg, nullptr, inst, nullptr);
    NONCLIENTMETRICSW ncm{sizeof ncm};
    SystemParametersInfoForDpi(SPI_GETNONCLIENTMETRICS, sizeof ncm, &ncm, 0, dpi);
    HFONT font = CreateFontIndirectW(&ncm.lfMessageFont);
    SendMessageW(edit, WM_SETFONT, WPARAM(font), TRUE);
    SendMessageW(edit, EM_SETLIMITTEXT, 48, 0);
    SendMessageW(edit, EM_SETSEL, 0, -1);
    EnableWindow(owner, FALSE);
    ShowWindow(dlg, SW_SHOW);
    SetFocus(edit);
    int result = 0;  // 1 ok, 2 cancel
    MSG msg;
    while (result == 0 && GetMessageW(&msg, nullptr, 0, 0) > 0) {
        if (msg.message == WM_KEYDOWN && (msg.wParam == VK_RETURN || msg.wParam == VK_ESCAPE) &&
            (msg.hwnd == edit || msg.hwnd == dlg)) {
            result = msg.wParam == VK_RETURN ? 1 : 2;
            break;
        }
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
        if (GetWindowLongPtrW(dlg, GWLP_USERDATA) == 2) result = 2;
    }
    if (result == 1) {
        wchar_t buf[64]{};
        GetWindowTextW(edit, buf, 64);
        text = buf;
    }
    EnableWindow(owner, TRUE);
    DestroyWindow(dlg);
    DeleteObject(font);
    SetForegroundWindow(owner);
    return result == 1;
}

effects::SolarDate todayLocal() {
    SYSTEMTIME st{};
    GetLocalTime(&st);
    return {int(st.wYear), int(st.wMonth), int(st.wDay)};
}

const wchar_t* personalKindName(effects::PersonalEventKind k, bool vi) {
    using K = effects::PersonalEventKind;
    switch (k) {
    case K::Birthday: return vi ? L"Sinh nhật" : L"Birthday";
    case K::Anniversary: return vi ? L"Kỷ niệm" : L"Anniversary";
    case K::Graduation: return vi ? L"Tốt nghiệp" : L"Graduation";
    case K::Countdown: return vi ? L"Đếm ngược" : L"Countdown";
    case K::Surprise: return vi ? L"Bất ngờ" : L"Surprise";
    }
    return L"";
}

bool readWindowsDarkTheme() {
    DWORD val = 0;
    DWORD sz = sizeof val;
    if (RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
                     L"AppsUseLightTheme", RRF_RT_REG_DWORD, nullptr, &val, &sz) == ERROR_SUCCESS) {
        return val == 0;
    }
    return true;
}

const wchar_t* pageLabel(ui::ControlCenterPage p, bool vi) {
    switch (p) {
    case ui::ControlCenterPage::Home: return vi ? L"Trang chủ" : L"Home";
    case ui::ControlCenterPage::MissionControl: return L"Mission Control";
    case ui::ControlCenterPage::TrafficLights: return vi ? L"Nút cửa sổ & Chia khung" : L"Traffic Lights";
    case ui::ControlCenterPage::Effects: return L"Velora Effects";
    case ui::ControlCenterPage::System: return vi ? L"Hệ thống & Giới thiệu" : L"System & About";
    default: return L"";
    }
}

const wchar_t* pageSubtitle(ui::ControlCenterPage p, bool vi) {
    switch (p) {
    case ui::ControlCenterPage::Home:
        return vi ? L"Điều khiển nhanh và bảng phím tắt cho màn hình của bạn."
                  : L"Quick controls and shortcuts for your desktop.";
    case ui::ControlCenterPage::MissionControl:
        return vi ? L"Phím tắt, góc màn hình nóng, cảm giác chuyển động và hình nền."
                  : L"Hotkeys, hot corners, animation feel, and backdrop.";
    case ui::ControlCenterPage::TrafficLights:
        return vi ? L"Nút đóng/thu nhỏ/chia khung kiểu macOS và phím tắt chia cửa sổ."
                  : L"macOS-style window buttons, hover tiling, and tiling hotkeys.";
    case ui::ControlCenterPage::Effects:
        return vi ? L"Thư viện 45 hiệu ứng trực quan, tùy chỉnh live, tự động hóa và hiệu năng."
                  : L"Visual gallery, live tuning, dynamic rules, and GPU performance.";
    case ui::ControlCenterPage::System:
        return vi ? L"Khởi động cùng Windows, ngôn ngữ, tệp cấu hình và mã nguồn mở."
                  : L"Startup, language, configuration files, and open-source info.";
    default: return L"";
    }
}

std::string nextHotCornerAction(const std::string& cur) {
    if (cur == "off") return "overview";
    if (cur == "overview") return "appExpose";
    if (cur == "appExpose") return "showDesktop";
    return "off";
}

std::wstring hotCornerLabel(const std::string& action, bool vi) {
    if (action == "overview") return L"Mission Control";
    if (action == "appExpose") return L"App Expose";
    if (action == "showDesktop") return vi ? L"Hiện màn hình chính" : L"Show Desktop";
    return vi ? L"Tắt" : L"Off";
}

std::wstring fmtPct(double v01) {
    wchar_t buf[32];
    swprintf_s(buf, L"%d%%", int(std::lround(std::clamp(v01, 0.0, 1.0) * 100.0)));
    return buf;
}

std::wstring fmtSignedPct(double v) {
    wchar_t buf[32];
    swprintf_s(buf, L"%+d%%", int(std::lround(std::clamp(v, -1.0, 1.0) * 100.0)));
    return buf;
}

std::wstring fmtScale(double s) {
    wchar_t buf[32];
    swprintf_s(buf, L"%.2fx", s);
    return buf;
}

std::wstring fmtDip(double d) {
    wchar_t buf[32];
    swprintf_s(buf, L"%d px", int(std::lround(d)));
    return buf;
}

std::wstring appVersionW() {
    const std::string_view v = MC_VERSION;
    return std::wstring(v.begin(), v.end());
}

std::vector<effects::EffectLayerConfig>& layerVecFor(effects::EffectsConfig& cfg, effects::EffectId id) {
    const auto cat = effects::descriptorOf(id).category;
    if (cat == effects::EffectCategory::WindowMotion) return cfg.motionLayers;
    if (cat == effects::EffectCategory::Cursor) return cfg.cursorLayers;
    return cfg.layers;
}

const std::vector<effects::EffectLayerConfig>& layerVecFor(const effects::EffectsConfig& cfg, effects::EffectId id) {
    const auto cat = effects::descriptorOf(id).category;
    if (cat == effects::EffectCategory::WindowMotion) return cfg.motionLayers;
    if (cat == effects::EffectCategory::Cursor) return cfg.cursorLayers;
    return cfg.layers;
}

const effects::EffectLayerConfig* findEffectLayer(const effects::EffectsConfig& cfg, effects::EffectId id) {
    for (const auto& l : layerVecFor(cfg, id))
        if (l.effectId == id) return &l;
    return nullptr;
}

effects::EffectLayerConfig& ensureEffectLayer(effects::EffectsConfig& cfg, effects::EffectId id) {
    auto& vec = layerVecFor(cfg, id);
    for (auto& l : vec)
        if (l.effectId == id) return l;
    if (vec.size() >= effects::kMaxPresetLayers) vec.erase(vec.begin());
    vec.push_back({id, true, effects::descriptorOf(id).defaults});
    return vec.back();
}

bool isEffectActive(const effects::EffectsConfig& cfg, effects::EffectId id) {
    const auto* l = findEffectLayer(cfg, id);
    return l && l->enabled;
}

// Vietnamese name and description for each catalog effect, in E01..E45 order.
const std::pair<const wchar_t*, const wchar_t*> kEffectTextVi[] = {
    {L"Tuyết mùa đông", L"Bông tuyết rơi tự nhiên, đọng thành lớp tuyết trên mép cửa sổ và thanh tác vụ, rơi khi kéo nhanh và tan dần."},
    {L"Hoa mai vàng", L"Hoa mai vàng năm cánh ngày Tết với nhụy vàng cam, cánh rơi lả tả và đọng trên các mép."},
    {L"Hoa đào", L"Hoa đào hồng ngày Tết với cánh nhọn, bay nhẹ và đọng thưa trên mép cửa sổ."},
    {L"Hoa anh đào", L"Cánh anh đào hồng phấn có khía, đung đưa ngang rõ rệt và trôi nhẹ."},
    {L"Gió hè", L"Nắng ấm nơi góc màn hình cùng bụi vàng lơ lửng và làn gió nhẹ."},
    {L"Lá thu", L"Lá phong, sồi, bạch quả và bạch dương sắc vàng, hổ phách, đỏ thẫm xoay rơi, chồng và trượt trên mép."},
    {L"Mưa", L"Vệt mưa xiên, bắn tung trên mép, mặt nước gợn sóng ở đáy màn hình và giọt nước trượt dọc viền cửa sổ."},
    {L"Sương giá", L"Tinh thể băng phân nhánh mọc dần từ góc và viền cửa sổ mà không che nội dung."},
    {L"Sương mù", L"Màn sương mỏng trôi nhẹ dọc mép dưới màn hình và thanh tác vụ."},
    {L"Giông bão", L"Mưa giật kèm ánh chớp dịu tùy chọn (mặc định tắt, bị chặn khi bật Giảm chuyển động)."},
    {L"Mưa đá", L"Hạt băng nặng nảy và giảm dần trên mép cửa sổ và thanh tác vụ."},
    {L"Cầu vồng", L"Vòng cung quang phổ trong mờ mờ dần nơi góc trên, không chụp màn hình."},
    {L"Đom đóm", L"Đốm sáng vàng xanh ấm trôi lững lờ, nhấp nháy lệch nhịp và né con trỏ nhẹ nhàng."},
    {L"Bụi sao", L"Điểm sao lấp lánh li ti và thỉnh thoảng có sao băng vụt qua."},
    {L"Cực quang", L"Dải sáng xanh ngọc và tím trong mờ uốn lượn dọc mép trên màn hình."},
    {L"Than hồng", L"Tia lửa hổ phách ấm bốc lên với xoáy nhẹ và tắt dần tự nhiên."},
    {L"Bong bóng", L"Bong bóng xà phòng óng ánh bay lên lắc lư, nảy khỏi mép và vỡ gần con trỏ."},
    {L"Dưới đáy biển", L"Không gian xanh đại dương, bong bóng nổi lên và bóng sinh vật biển phát sáng trôi."},
    {L"Bụi phép thuật", L"Hạt sáng huyền ảo xoay quanh con trỏ, không ghi lại thao tác."},
    {L"Mưa ký tự", L"Cột ký tự tổng hợp rơi với vệt sáng mờ (không dùng dữ liệu người dùng)."},
    {L"Thú cưng", L"Mèo và chó nhỏ đi dạo, ngủ trưa và nhảy trên mép cửa sổ và thanh tác vụ."},
    {L"Thiên nhiên sống", L"Dây leo, lá và nụ nhỏ mọc có giới hạn dọc viền cửa sổ."},
    {L"Cành mai nở", L"Cành mai bám vào góc cửa sổ, nụ dần nở thành hoa vàng năm cánh."},
    {L"Bươm bướm", L"Bươm bướm bay khắp màn hình, đậu trên mép cửa sổ và bay đi khi con trỏ đến gần."},
    {L"Thế giới tí hon", L"Chim cánh cụt và người tuyết tí hon sống trên mép cửa sổ và thanh tác vụ."},
    {L"Tết Nguyên Đán", L"Không khí Tết với mai vàng, hoa đào, đèn lồng đỏ đung đưa và ánh vàng ấm."},
    {L"Trung thu", L"Đèn ông sao, ánh trăng rằm dịu và đốm sáng ấm trôi nhẹ."},
    {L"Giáng sinh", L"Tuyết đọng, sương giá nơi góc và đèn lễ hội ấm dọc mép (không nhấp nháy)."},
    {L"Năm mới", L"Mưa giấy hoa và lấp lánh vàng ăn mừng, có giới hạn số lần."},
    {L"Halloween", L"Lá thu trôi, sương ma mị thấp và bí ngô tí hon nằm trên mép cửa sổ."},
    {L"Lễ tình nhân", L"Cánh hồng mềm, trái tim nhỏ bay lơ lửng và ánh hồng ấm dịu."},
    {L"Sinh nhật", L"Bóng bay và một đợt giấy hoa khi bật thủ công hoặc đúng ngày sinh nhật đã đặt."},
    {L"Vệt cửa sổ", L"Viền mờ dần phía sau cửa sổ di chuyển nhanh, chỉ dùng hình học (không chụp màn hình)."},
    {L"Viền sáng cửa sổ", L"Viền sáng bo tròn trong mờ quanh cửa sổ đang dùng."},
    {L"Gợn sóng cửa sổ", L"Vòng sóng mềm lan ra khi chọn hoặc snap cửa sổ."},
    {L"Tan thành hạt", L"Chùm hạt trong khung cửa sổ khi đóng/thu nhỏ (không chụp màn hình)."},
    {L"Snap nam châm", L"Đường sáng ngắn khi cửa sổ snap vào mép hoặc góc màn hình."},
    {L"Cửa sổ đàn hồi (POC)", L"Khung trong mờ đàn hồi theo gia tốc kéo, chỉ hình học (không làm méo cửa sổ khác)."},
    {L"Hoạt ảnh lò xo (POC)", L"Viền sáng chuyển động kiểu lò xo theo vị trí di chuyển/snap của cửa sổ."},
    {L"Đổi kích thước mượt (POC)", L"Đường dẫn ở góc/mép khi đổi kích thước cửa sổ, không làm chậm thao tác gốc."},
    {L"Chuyển màn hình ảo (POC)", L"Lớp phủ trong mờ có hướng khi chuyển Virtual Desktop, cô lập chặt từng desktop."},
    {L"Vệt con trỏ", L"Dải sáng và lấp lánh mờ dần theo con trỏ, chỉ giữ tạm trong bộ nhớ (không lưu)."},
    {L"Gợn sóng khi bấm", L"Vòng sóng trong mờ lan ra tại vị trí bấm chuột (không lưu lịch sử, không chặn chuột)."},
    {L"Hút/đẩy hạt", L"Trường hút hoặc đẩy quanh con trỏ tác động lên các hạt đang rơi."},
    {L"Đèn chiếu con trỏ", L"Vùng sáng dịu quanh con trỏ và làm tối nhẹ phần còn lại, dùng khi trình chiếu."},
    {L"Pháo hoa", L"Pháo bay lên rồi nở thành chùm sáng mềm, tắt dần chậm; tối đa 3 lần nổ mỗi giây, không bao giờ chớp cả màn hình."},
    {L"Đèn trời", L"Đèn lồng giấy hoặc đèn ông sao bay lên chậm, đung đưa nhẹ, tỏa ánh ấm rồi mờ dần trên cao."},
    {L"Hoa đăng", L"Đèn hoa sen và đèn nến trôi trên dải nước êm dọc đáy màn hình."},
    {L"Vật rơi theo chủ đề", L"Lì xì, cánh sen, lá tre, cỏ bốn lá, đồng xu, lông vũ… mỗi loại một độ nặng và cách bay riêng, đọng trên mép cửa sổ."},
    {L"Vật bay ngang", L"Bồ câu, máy bay giấy, dơi, ma nhỏ, chim Lạc, xe tuần lộc, cá chép vàng, sứa hay cá voi bay ngang màn hình."},
    {L"Trang trí mép cửa sổ", L"Cờ, dải điều ước, đèn dầu, nến, vòng hoa, trứng màu, mầm cây và pha lê đứng trên mép trên của cửa sổ."},
    {L"Sinh vật đi dạo", L"Thỏ, sinh vật pixel hay thuyền rồng di chuyển dọc mép cửa sổ và mặt nước."},
    {L"Thiên thể", L"Trăng tròn, trăng máu, nhật thực, dải ngân hà, hành tinh quay, hố đen, hoa văn trống đồng, mây cổ, hoàng hôn hay hào quang."},
    {L"Lớp không khí", L"Sương màu mờ, vệt quét VHS, viền neon, dải cầu vồng, sóng dữ liệu hay ánh nước; không bao giờ sáng quá 15 %."},
    {L"Lời chúc", L"Đếm ngược hoặc lời chúc dịu ở mép trên màn hình, vẽ từ chữ đã dựng sẵn."},
    {L"Liên kết lượng tử", L"Hạt năng lượng trôi, nối với nhau bằng sợi sáng mờ khi lại gần."},
    {L"Theo nhạc", L"Hạt sáng phồng lên theo độ lớn của âm thanh đang phát, đọc từ đồng hồ mức âm của hệ thống (không ghi âm)."}
};

std::wstring effectName(const effects::EffectDescriptor& d, bool vi) {
    const int i = int(d.id) - 1;
    return vi && i >= 0 && i < int(std::size(kEffectTextVi)) ? kEffectTextVi[i].first : toWide(d.displayName);
}

std::wstring effectDescription(const effects::EffectDescriptor& d, bool vi) {
    const int i = int(d.id) - 1;
    return vi && i >= 0 && i < int(std::size(kEffectTextVi)) ? kEffectTextVi[i].second : toWide(d.description);
}

// The weather client reports in English; the few fixed summaries it can give are translated here.
std::wstring weatherSummary(const std::string& s, bool vi) {
    if (!vi) return toWide(s);
    if (s == "Weather unavailable (using offline fallback)") return L"Không có dữ liệu thời tiết (dùng quy tắc ngoại tuyến)";
    if (s == "Weather disabled (offline)") return L"Đã tắt thời tiết (ngoại tuyến)";
    static const std::pair<const char*, const wchar_t*> cond[] = {
        {"Clear", L"Trời quang"}, {"Cloudy", L"Nhiều mây"}, {"Rain", L"Mưa"},
        {"Snow", L"Tuyết"}, {"Storm", L"Giông bão"}, {"Unknown", L"Không rõ"}};
    const std::string pre = "Open-Meteo: ";
    if (s.rfind(pre, 0) == 0)
        for (const auto& [en, vn] : cond)
            if (s.substr(pre.size()) == en) return L"Open-Meteo: " + std::wstring(vn);
    return toWide(s);
}

std::wstring effectsStatusBadge(const effects::EffectsConfig& ec, const effects::RuntimeMetrics& m, bool& okOut, bool vi) {
    okOut = false;
    if (!ec.masterEnabled) return vi ? L"Tắt" : L"Off";
    if (m.state == effects::LifecycleState::Faulted) return vi ? L"Lỗi" : L"Faulted";
    if (m.suppressionMask != effects::SuppressNone) return vi ? L"Tạm dừng" : L"Paused";
    okOut = true;
    return vi ? L"Đang chạy" : L"Active";
}

std::wstring friendlyExeName(const std::wstring& exe) {
    std::wstring n = exe;
    if (n.size() > 4 && _wcsicmp(n.c_str() + n.size() - 4, L".exe") == 0) n.resize(n.size() - 4);
    if (!n.empty() && n[0] >= L'a' && n[0] <= L'z') n[0] = wchar_t(n[0] - L'a' + L'A');
    return n;
}

bool trafficCoversByDefault(CoverMode mode, const std::wstring&, const AppInfo* info) {
    if (mode == CoverMode::ListedApps) return false;
    if (!info || !info->known) return mode == CoverMode::AllCompatible;
    if (info->verdict == Verdict::Supported)
        return mode == CoverMode::AllCompatible || info->source == StripSource::Verified;
    if (mode == CoverMode::AllCompatible && info->verdict == Verdict::Partial) return true;
    return false;
}

bool trafficEffectiveOn(const RegistryData& user, const std::wstring& exe, const AppInfo* info) {
    if (auto it = user.apps.find(exe); it != user.apps.end() && it->second.enabled) return *it->second.enabled;
    return trafficCoversByDefault(user.mode, exe, info);
}

std::wstring trafficRowSubtitle(const RegistryData& user, const std::wstring& exe, const AppInfo* info, bool vi) {
    std::wstring out = exe;
    auto it = user.apps.find(exe);
    const bool hasOverride = (it != user.apps.end() && it->second.enabled);
    if (info && info->windows > 0) {
        wchar_t buf[48];
        swprintf_s(buf, vi ? L"  •  Đang mở (%d %s)" : L"  •  Active (%d %s)", info->windows, vi ? L"cửa sổ" : info->windows == 1 ? L"window" : L"windows");
        out += buf;
    } else if (hasOverride && !*it->second.enabled) {
        out += (vi ? L"  •  Bạn đã loại trừ" : L"  •  Excluded by you");
    } else if (hasOverride && *it->second.enabled) {
        out += (vi ? L"  •  Bạn đã bật" : L"  •  Enabled by you");
    } else if (info && info->known) {
        if (info->verdict == Verdict::Supported && info->source == StripSource::Verified) out += (vi ? L"  •  Hồ sơ đã kiểm chứng" : L"  •  Verified profile");
        else if (info->verdict == Verdict::Supported) out += (vi ? L"  •  Hỗ trợ" : L"  •  Supported");
        else if (info->verdict == Verdict::Partial) out += (vi ? L"  •  Tương thích (một phần)" : L"  •  Compatible (partial)");
        else if (info->verdict == Verdict::Excluded) out += (vi ? L"  •  Bị loại trừ" : L"  •  Excluded");
        else out += (vi ? L"  •  Không hỗ trợ" : L"  •  Unsupported");
    } else {
        out += (vi ? L"  •  Chưa thấy" : L"  •  Not seen yet");
    }
    return out;
}

}  // namespace

double ControlCenterWindow::nowSec() const {
    LARGE_INTEGER c{};
    QueryPerformanceCounter(&c);
    return freq_.QuadPart > 0 ? double(c.QuadPart) / double(freq_.QuadPart) : 0.0;
}

bool ControlCenterWindow::reducedMotion() const {
    BOOL anim = TRUE;
    SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &anim, 0);
    return anim == FALSE;
}

void ControlCenterWindow::show(HINSTANCE inst, ControlCenterHost host, ui::ControlCenterPage initialPage) {
    inst_ = inst;
    host_ = std::move(host);
    QueryPerformanceFrequency(&freq_);

    if (hwnd_) {
        if (IsIconic(hwnd_)) ShowWindow(hwnd_, SW_RESTORE);
        SetForegroundWindow(hwnd_);
        selectPage(initialPage);
        return;
    }

    page_ = initialPage;
    scrollY_ = 0.0;
    hoverNav_ = -1;
    hoverCtrl_ = -1;
    hoverAux_ = false;
    dragSliderId_ = 0;

    WNDCLASSEXW wc{sizeof wc};
    wc.lpfnWndProc = &ControlCenterWindow::wndProc;
    wc.hInstance = inst;
    wc.lpszClassName = kClass;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hIcon = LoadIconW(inst, MAKEINTRESOURCEW(1));
    RegisterClassExW(&wc);

    const UINT sysDpi = GetDpiForSystem();
    const int initW = MulDiv(1040, int(sysDpi), 96);
    const int initH = MulDiv(700, int(sysDpi), 96);
    hwnd_ = CreateWindowExW(0, kClass, L"VeloraLumina Control Center", WS_OVERLAPPEDWINDOW,
                            CW_USEDEFAULT, CW_USEDEFAULT, initW, initH, nullptr, nullptr, inst, this);
    if (!hwnd_) {
        log::lastError("CreateWindow(ControlCenter)");
        return;
    }
    ShowWindow(hwnd_, SW_SHOWNORMAL);
    SetForegroundWindow(hwnd_);
}

void ControlCenterWindow::close() {
    if (hwnd_) DestroyWindow(hwnd_);
}

void ControlCenterWindow::refresh() {
    if (!hwnd_) return;
    rebuildScene();
    InvalidateRect(hwnd_, nullptr, FALSE);
}

LRESULT CALLBACK ControlCenterWindow::wndProc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    ControlCenterWindow* self = nullptr;
    if (msg == WM_NCCREATE) {
        self = static_cast<ControlCenterWindow*>(reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams);
        SetWindowLongPtrW(h, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        self->hwnd_ = h;
    } else {
        self = reinterpret_cast<ControlCenterWindow*>(GetWindowLongPtrW(h, GWLP_USERDATA));
    }
    return self ? self->onMessage(msg, wp, lp) : DefWindowProcW(h, msg, wp, lp);
}

void ControlCenterWindow::refreshThemeAndBackdrop() {
    if (!hwnd_) return;
    dark_ = readWindowsDarkTheme();
    const BOOL darkFlag = dark_ ? TRUE : FALSE;
    DwmSetWindowAttribute(hwnd_, DWMWA_USE_IMMERSIVE_DARK_MODE, &darkFlag, sizeof darkFlag);

    const DWORD corner = kDwmCornerRound;
    DwmSetWindowAttribute(hwnd_, DWMWA_WINDOW_CORNER_PREFERENCE, &corner, sizeof corner);

    mica_ = false;
    if (windowsBuild() >= 22621) {
        const DWORD backdrop = kDwmBackdropMainWindow;
        if (SUCCEEDED(DwmSetWindowAttribute(hwnd_, DWMWA_SYSTEMBACKDROP_TYPE, &backdrop, sizeof backdrop))) {
            const MARGINS m{-1, -1, -1, -1};
            if (SUCCEEDED(DwmExtendFrameIntoClientArea(hwnd_, &m))) mica_ = true;
        }
    }
    theme_ = ui::makeThemePalette(dark_, mica_);
}

bool ControlCenterWindow::ensureD2D() {
    if (!hwnd_ || width_ <= 0 || height_ <= 0) return false;
    if (!d2dFactory_) {
        if (FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, __uuidof(ID2D1Factory1), nullptr,
                                     reinterpret_cast<void**>(d2dFactory_.GetAddressOf()))))
            return false;
    }
    if (!dwrite_) {
        if (FAILED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                                       reinterpret_cast<IUnknown**>(dwrite_.GetAddressOf()))))
            return false;
    }
    if (!rt_) {
        const D2D1_RENDER_TARGET_PROPERTIES props = D2D1::RenderTargetProperties(
            D2D1_RENDER_TARGET_TYPE_DEFAULT,
            D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED),
            96.f, 96.f);
        const D2D1_HWND_RENDER_TARGET_PROPERTIES hwndProps = D2D1::HwndRenderTargetProperties(
            hwnd_, D2D1::SizeU(UINT32(width_), UINT32(height_)), D2D1_PRESENT_OPTIONS_IMMEDIATELY);
        if (FAILED(d2dFactory_->CreateHwndRenderTarget(props, hwndProps, &rt_))) return false;
        rt_->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
        rt_->CreateSolidColorBrush(D2D1::ColorF(1.f, 1.f, 1.f, 1.f), &brush_);
    }
    if (!fmtBrand_) {
        const float s = float(dpiScale());
        auto mkFmt = [&](float dipSize, DWRITE_FONT_WEIGHT weight, DWRITE_TEXT_ALIGNMENT align = DWRITE_TEXT_ALIGNMENT_LEADING,
                         bool wrap = false, DWRITE_PARAGRAPH_ALIGNMENT valign = DWRITE_PARAGRAPH_ALIGNMENT_CENTER) {
            Microsoft::WRL::ComPtr<IDWriteTextFormat> f;
            dwrite_->CreateTextFormat(L"Segoe UI Variable Text", nullptr, weight, DWRITE_FONT_STYLE_NORMAL,
                                      DWRITE_FONT_STRETCH_NORMAL, dipSize * s, L"en-us", &f);
            if (!f) {
                dwrite_->CreateTextFormat(L"Segoe UI", nullptr, weight, DWRITE_FONT_STYLE_NORMAL,
                                          DWRITE_FONT_STRETCH_NORMAL, dipSize * s, L"en-us", &f);
            }
            if (f) {
                f->SetTextAlignment(align);
                f->SetParagraphAlignment(valign);
                f->SetWordWrapping(wrap ? DWRITE_WORD_WRAPPING_WRAP : DWRITE_WORD_WRAPPING_NO_WRAP);
                if (!wrap) {
                    DWRITE_TRIMMING trim{DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0};
                    Microsoft::WRL::ComPtr<IDWriteInlineObject> ellip;
                    if (SUCCEEDED(dwrite_->CreateEllipsisTrimmingSign(f.Get(), &ellip)))
                        f->SetTrimming(&trim, ellip.Get());
                }
            }
            return f;
        };
        fmtBrand_ = mkFmt(17.f, DWRITE_FONT_WEIGHT_SEMI_BOLD);
        fmtTitle_ = mkFmt(22.f, DWRITE_FONT_WEIGHT_SEMI_BOLD);
        fmtHeading_ = mkFmt(14.f, DWRITE_FONT_WEIGHT_SEMI_BOLD);
        fmtBody_ = mkFmt(13.5f, DWRITE_FONT_WEIGHT_REGULAR);
        fmtSub_ = mkFmt(12.f, DWRITE_FONT_WEIGHT_REGULAR);
        fmtSubWrap_ = mkFmt(11.5f, DWRITE_FONT_WEIGHT_REGULAR, DWRITE_TEXT_ALIGNMENT_LEADING, true, DWRITE_PARAGRAPH_ALIGNMENT_NEAR);
        fmtBadge_ = mkFmt(11.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_CENTER);
    }
    return rt_ && brush_ && fmtBody_;
}

void ControlCenterWindow::discardD2D() {
    preview_.reset();
    brush_.Reset();
    fmtBrand_.Reset();
    fmtTitle_.Reset();
    fmtHeading_.Reset();
    fmtBody_.Reset();
    fmtSub_.Reset();
    fmtSubWrap_.Reset();
    fmtBadge_.Reset();
    rt_.Reset();
    dwrite_.Reset();
    d2dFactory_.Reset();
}

void ControlCenterWindow::scheduleAnim() {
    if (!hwnd_ || animating_) return;
    animating_ = true;
    frame_pacer::request(hwnd_);
}

void ControlCenterWindow::selectPage(ui::ControlCenterPage p) {
    page_ = p;
    scrollY_ = 0.0;
    hoverCtrl_ = -1;
    hoverAux_ = false;
    dragSliderId_ = 0;
    rebuildScene();
    const double targetY = shell_.navItems[std::size_t(page_)].y;
    if (reducedMotion()) navIndicatorY_.jump(targetY);
    else {
        navIndicatorY_.springTo(targetY, nowSec(), {520.0, 0.92, 1.0, 0.0}, 0.5);
        scheduleAnim();
    }
    InvalidateRect(hwnd_, nullptr, FALSE);
}

void ControlCenterWindow::rebuildScene() {
    shell_ = ui::layoutControlCenterShell(width_, height_, dpiScale());
    cards_.clear();
    controls_.clear();
    keycaps_.clear();
    banners_.clear();

    const double s = dpiScale();
    auto px = [&](double dip) { return std::round(dip * s); };
    const double colX = shell_.contentColumn.x;
    const double colW = shell_.contentColumn.w;
    const double pad = px(16.0);
    const double gap = px(12.0);
    double y = shell_.viewport.y + px(8.0) - scrollY_;

    const AnimationConfig cfg = host_.config ? host_.config() : AnimationConfig{};
    const bool vi = (cfg.language == "vi");
    auto T = [&](const wchar_t* en, const wchar_t* vn) -> std::wstring { return vi ? vn : en; };
    const bool trafficOn = host_.trafficRunning ? host_.trafficRunning() : false;
    const effects::EffectsConfig ec = host_.effectsConfig ? host_.effectsConfig() : effects::defaultEffectsConfig();
    const effects::RuntimeMetrics fxMetrics = host_.effectsMetrics ? host_.effectsMetrics() : effects::RuntimeMetrics{};

    auto addToggleRow = [&](int id, double rx, double rw, double& ry, const std::wstring& title,
                            const std::wstring& sub, bool checked, int extraIdx = -1, std::wstring extraKey = {}) {
        const double rowH = sub.empty() ? px(40.0) : px(50.0);
        const double swW = px(40.0), swH = px(22.0);
        Control c;
        c.id = id;
        c.kind = ControlKind::Toggle;
        c.rect = {rx, ry, rw, rowH};
        c.hitRect = {rx + rw - swW, ry + std::round((rowH - swH) * 0.5), swW, swH};
        c.title = title;
        c.subtitle = sub;
        c.checked = checked;
        c.extraIndex = extraIdx;
        c.extraKey = std::move(extraKey);
        controls_.push_back(std::move(c));
        ry += rowH + px(4.0);
    };

    auto addSliderRow = [&](int id, double rx, double rw, double& ry, const std::wstring& title,
                            const std::wstring& valText, double normVal) {
        const double rowH = px(44.0);
        const double trkW = std::min(px(220.0), std::max(px(110.0), rw * 0.42));
        const double trkH = px(24.0);
        const double valW = px(54.0);
        Control c;
        c.id = id;
        c.kind = ControlKind::Slider;
        c.rect = {rx, ry, rw, rowH};
        c.hitRect = {rx + rw - valW - trkW - px(8.0), ry + std::round((rowH - trkH) * 0.5), trkW, trkH};
        c.title = title;
        c.valueText = valText;
        c.value = std::clamp(normVal, 0.0, 1.0);
        controls_.push_back(std::move(c));
        ry += rowH + px(4.0);
    };

    auto addButton = [&](int id, const Rect& r, const std::wstring& label, bool primary) {
        Control c;
        c.id = id;
        c.kind = ControlKind::Button;
        c.rect = r;
        c.hitRect = r;
        c.title = label;
        c.primary = primary;
        controls_.push_back(std::move(c));
    };

    auto addSegments = [&](double rx, double rw, double& ry, const std::vector<std::tuple<int, std::wstring, bool>>& items,
                           double hDip = 32.0) {
        const double h = px(hDip);
        const double segGap = px(6.0);
        const int n = int(items.size());
        const double segW = n > 0 ? std::floor((rw - segGap * (n - 1)) / n) : rw;
        for (int i = 0; i < n; ++i) {
            const auto& [id, lbl, sel] = items[std::size_t(i)];
            Control c;
            c.id = id;
            c.kind = ControlKind::Segment;
            c.rect = {rx + i * (segW + segGap), ry, segW, h};
            c.hitRect = c.rect;
            c.title = lbl;
            c.selected = sel;
            controls_.push_back(std::move(c));
        }
        ry += h + px(8.0);
    };

    if (page_ == ui::ControlCenterPage::Home) {
        {
            const double cardTop = y;
            double cy = y + px(44.0);
            const double btnW = px(172.0), btnH = px(34.0);
            addButton(ID_HOME_OPEN_OVERVIEW, {colX + pad, cy, btnW, btnH}, T(L"Open Mission Control", L"Mở Mission Control"), true);
            addButton(ID_HOME_GOTO_MC, {colX + pad + btnW + px(10.0), cy, px(136.0), btnH}, T(L"Configure...", L"Tùy chỉnh..."), false);
            cy += btnH + pad;
            cards_.push_back({{colX, cardTop, colW, cy - cardTop}, T(L"Mission Control Overview", L"Tổng quan cửa sổ (Mission Control)"), T(L"Active", L"Đang bật"), true});
            y = cy + gap;
        }
        {
            const double cardTop = y;
            double cy = y + px(42.0);
            addToggleRow(ID_HOME_TOGGLE_TRAFFIC, colX + pad, colW - pad * 2, cy,
                         T(L"Window Traffic Lights & Tiling", L"Nút đèn giao thông & Chia cửa sổ"),
                         T(L"macOS-style close/minimize/tile buttons on app windows (opt-in)", L"Nút đóng/thu nhỏ/chia khung kiểu macOS trên thanh tiêu đề (tùy chọn)"), trafficOn);
            addToggleRow(ID_HOME_TOGGLE_EFFECTS, colX + pad, colW - pad * 2, cy,
                         L"Velora Effects",
                         T(L"Click-through GPU desktop atmosphere (0% idle cost when off)", L"Hiệu ứng không khí desktop bằng GPU (0% CPU/RAM khi tắt)"), ec.masterEnabled);
            addToggleRow(ID_HOME_TOGGLE_DIMMER, colX + pad, colW - pad * 2, cy,
                         T(L"Focus Dimmer (HazeOver-style)", L"Làm dịu cửa sổ nền (Focus Dimmer)"),
                         T(L"Subtly dims background windows behind your active app (0% idle CPU)", L"Phủ lớp tối dịu phía sau cửa sổ đang làm việc để tập trung tuyệt đối"), cfg.focusDimmerEnabled);
            cy += px(4.0);
            addButton(ID_HOME_GOTO_EFFECTS, {colX + pad, cy, px(208.0), px(32.0)}, T(L"Browse 45 Visual Effects...", L"Khám phá 45 hiệu ứng..."), false);
            cy += px(32.0) + pad;
            cards_.push_back({{colX, cardTop, colW, cy - cardTop}, T(L"Optional Modules", L"Mô-đun mở rộng"), L"", false});
            y = cy + gap;
        }
        {
            const double cardTop = y;
            double cy = y + px(42.0);
            const std::pair<std::wstring, std::wstring> shortcuts[] = {
                {cfg.hotkey.empty() ? std::wstring(L"Win + Tab") : L"Win + Tab  /  " + toWide(cfg.hotkey), T(L"Open or close Mission Control", L"Mở hoặc đóng Mission Control")},
                {T(L"Type any letters", L"Gõ tên cửa sổ"), T(L"Filter open windows with live search pill", L"Lọc nhanh cửa sổ kèm thanh tìm kiếm trực quan")},
                {L"Space", T(L"Quick Look enlarged preview of hovered window", L"Phóng to xem nhanh cửa sổ đang trỏ chuột")},
                {T(L"Drag card -> Top strip", L"Kéo thẻ -> Dải Desktop"), T(L"Move window to another virtual desktop", L"Chuyển cửa sổ sang màn hình ảo khác")},
                {toWide(cfg.appExposeHotkey), T(L"App Expose (windows of current app only)", L"App Expose (chỉ hiện cửa sổ của ứng dụng hiện tại)")},
                {L"Alt + `  /  Alt + Shift + `", T(L"Cycle windows of the same app (macOS Cmd+`)", L"Lật nhanh các cửa sổ cùng một ứng dụng (kiểu macOS Cmd+`)")},
                {T(L"Middle-click card", L"Nhấn chuột giữa vào thẻ"), T(L"Close window directly from Mission Control", L"Đóng nhanh cửa sổ ngay trong Mission Control")},
                {L"Ctrl + Alt + Win + Arrows/C/T/M", T(L"Tile / Center / Pin Always-on-Top / Next Monitor", L"Chia khung / Căn giữa / Ghim nổi trên cùng / Chuyển màn hình")}
            };
            for (const auto& [k, lbl] : shortcuts) {
                const double rh = px(30.0);
                keycaps_.push_back({{colX + pad, cy, colW - pad * 2, rh}, k, lbl});
                cy += rh + px(4.0);
            }
            cy += px(8.0);
            cards_.push_back({{colX, cardTop, colW, cy - cardTop}, T(L"Essential Shortcuts", L"Phím tắt cốt lõi"), L"", false});
            y = cy + gap;
        }
    } else if (page_ == ui::ControlCenterPage::MissionControl) {
        {
            const double cardTop = y;
            double cy = y + px(42.0);
            addToggleRow(ID_MC_TAKEOVER_WINTAB, colX + pad, colW - pad * 2, cy,
                         T(L"Take over Win + Tab", L"Thay thế phím Win + Tab"),
                         T(L"Open VeloraLumina instead of Windows Task View (reverts immediately on quit)", L"Mở VeloraLumina thay cho Task View mặc định (trả lại ngay khi thoát)"), cfg.takeoverWinTab);
            addToggleRow(ID_MC_WINKEY_ALONE, colX + pad, colW - pad * 2, cy,
                         T(L"Single Win key opens overview", L"Nhấn phím Win đơn để mở tổng quan"),
                         T(L"Tap Win alone for Mission Control (Start opens via click or Ctrl+Esc)", L"Chạm phím Win để mở Mission Control (mở Start bằng chuột hoặc Ctrl+Esc)"), cfg.winKeyAlone);
            addToggleRow(ID_MC_CAPSLOCK, colX + pad, colW - pad * 2, cy,
                         T(L"CapsLock opens overview", L"Nhấn CapsLock để mở tổng quan"),
                         T(L"Shift + CapsLock still switches capitals (needs Take over Win + Tab)", L"Shift + CapsLock vẫn bật/tắt viết hoa (cần bật Thay thế phím Win + Tab)"), cfg.capsLockOverview);
            addToggleRow(ID_MC_SWITCHER, colX + pad, colW - pad * 2, cy,
                         T(L"App switcher on Alt + Tab", L"Alt + Tab gom theo ứng dụng"),
                         T(L"One icon per app, \x2193 for its windows (needs Take over Win + Tab)", L"Mỗi ứng dụng một icon, \x2193 để chọn cửa sổ (cần bật Thay thế phím Win + Tab)"), cfg.appSwitcher);
            addToggleRow(ID_MC_TOUCHPAD, colX + pad, colW - pad * 2, cy,
                         T(L"Touchpad gestures (3 and 4 fingers)", L"Cử chỉ touchpad (3 và 4 ngón)"),
                         T(L"3 up / down: overview, 3 tap: search, 4 left / right: desktops. Set those of Windows to Nothing", L"3 ngón lên / xuống: tổng quan, chạm: tìm kiếm. 4 ngón trái / phải: desktop. Tắt cử chỉ này của Windows"), cfg.touchpadGestures);
            addToggleRow(ID_MC_SLIDE_KEYS, colX + pad, colW - pad * 2, cy,
                         T(L"Smooth desktop switch (Ctrl + Win + \x2190 / \x2192)", L"Chuyển desktop mượt (Ctrl + Win + \x2190 / \x2192)"),
                         T(L"Windows slide at once, without the Windows animation (needs Take over Win + Tab)", L"Cửa sổ trượt ngay, không dùng animation của Windows (cần bật Thay thế phím Win + Tab)"), cfg.slideDesktopKeys);
            addToggleRow(ID_MC_SEARCH, colX + pad, colW - pad * 2, cy,
                         T(L"Search with Win + S", L"Tìm kiếm bằng Win + S"),
                         T(L"Apps, files (through Everything), sums, weather; needs Take over Win + Tab", L"Ứng dụng, tệp (qua Everything), phép tính, thời tiết; cần bật Thay thế phím Win + Tab"), cfg.search);
            addToggleRow(ID_MC_SEARCH_WINKEY, colX + pad, colW - pad * 2, cy,
                         T(L"Single Win key opens search", L"Nhấn phím Win đơn để mở tìm kiếm"),
                         T(L"Tap Win alone for search (Start opens via click or Ctrl+Esc)", L"Chạm phím Win để tìm kiếm (mở Start bằng chuột hoặc Ctrl+Esc)"), cfg.searchWithWinKey);
            addToggleRow(ID_MC_CARD_TRAFFIC, colX + pad, colW - pad * 2, cy,
                         T(L"Show traffic lights on overview cards", L"Hiện nút đóng/thu nhỏ trên thẻ cửa sổ"),
                         T(L"Close, minimize, and zoom controls on hovered window cards", L"Nút điều khiển nhanh khi di chuột vào thẻ trong Mission Control"), cfg.trafficLights);
            addToggleRow(ID_MC_MOVE_DESKTOPS, colX + pad, colW - pad * 2, cy,
                         T(L"Drag windows between virtual desktops", L"Kéo thả cửa sổ giữa các Virtual Desktop"),
                         T(L"Allow dropping cards onto desktop tiles in the top strip", L"Cho phép thả thẻ cửa sổ lên dải màn hình ảo phía trên"), cfg.moveBetweenDesktops);
            addToggleRow(ID_MC_SAME_APP_CYCLE, colX + pad, colW - pad * 2, cy,
                         T(L"Same-App Window Cycling (Alt + `)", L"Lật cửa sổ cùng ứng dụng (Alt + `)"),
                         T(L"macOS Cmd+` style: cycle only windows of the active app in stable order", L"Giống Cmd+` trên macOS: chỉ lật qua lại các cửa sổ của ứng dụng hiện tại"), cfg.sameAppCycleHotkey);
            cy += px(6.0);
            const double bw = std::floor((colW - pad * 2 - px(10.0)) * 0.5);
            const double bh = px(34.0);
            const std::wstring hkLbl = recordingHotkey_ == 1
                ? T(L"Press shortcut... (Esc cancel, Backspace off)", L"Bấm tổ hợp phím... (Esc hủy, Backspace tắt)")
                : T(L"Overview Hotkey: ", L"Phím tắt tổng quan: ") + (cfg.hotkey.empty() ? T(L"Off", L"Tắt") : toWide(cfg.hotkey));
            const std::wstring axLbl = recordingHotkey_ == 2
                ? T(L"Press shortcut... (Esc to cancel)", L"Bấm tổ hợp phím... (Esc hủy)")
                : L"App Expose: " + toWide(cfg.appExposeHotkey);
            addButton(ID_MC_REC_HOTKEY, {colX + pad, cy, bw, bh}, hkLbl, recordingHotkey_ == 1);
            addButton(ID_MC_REC_APPEXPOSE, {colX + pad + bw + px(10.0), cy, bw, bh}, axLbl, recordingHotkey_ == 2);
            cy += bh + pad;
            cards_.push_back({{colX, cardTop, colW, cy - cardTop}, T(L"Behavior & Hotkeys", L"Hành vi & Phím tắt"), T(L"Auto-saved", L"Tự động lưu"), true});
            y = cy + gap;
        }
        {
            const double cardTop = y;
            double cy = y + px(44.0);
            const double bw = std::floor((colW - pad * 2 - px(10.0)) * 0.5);
            const double bh = px(34.0);
            addButton(ID_MC_HC_TL, {colX + pad, cy, bw, bh}, T(L"Top-Left: ", L"Góc trên-trái: ") + hotCornerLabel(cfg.hotCornerTopLeft, vi), cfg.hotCornerTopLeft != "off");
            addButton(ID_MC_HC_TR, {colX + pad + bw + px(10.0), cy, bw, bh}, T(L"Top-Right: ", L"Góc trên-phải: ") + hotCornerLabel(cfg.hotCornerTopRight, vi), cfg.hotCornerTopRight != "off");
            cy += bh + px(8.0);
            addButton(ID_MC_HC_BL, {colX + pad, cy, bw, bh}, T(L"Bottom-Left: ", L"Góc dưới-trái: ") + hotCornerLabel(cfg.hotCornerBottomLeft, vi), cfg.hotCornerBottomLeft != "off");
            addButton(ID_MC_HC_BR, {colX + pad + bw + px(10.0), cy, bw, bh}, T(L"Bottom-Right: ", L"Góc dưới-phải: ") + hotCornerLabel(cfg.hotCornerBottomRight, vi), cfg.hotCornerBottomRight != "off");
            cy += bh + pad;
            cards_.push_back({{colX, cardTop, colW, cy - cardTop}, T(L"Hot Corners (Click to cycle)", L"Góc màn hình nóng (Bấm để đổi)"), L"0% idle CPU", false});
            y = cy + gap;
        }
        {
            const double cardTop = y;
            double cy = y + px(44.0);
            const ui::FeelPreset feel = ui::detectFeelPreset(cfg.entranceSpring, cfg.exitSpring);
            addSegments(colX + pad, colW - pad * 2, cy, {
                {ID_MC_FEEL_SNAPPY, T(L"Snappy", L"Nhanh gọn"), feel == ui::FeelPreset::Snappy},
                {ID_MC_FEEL_BALANCED, T(L"Balanced", L"Cân bằng"), feel == ui::FeelPreset::Balanced},
                {ID_MC_FEEL_MAC, T(L"macOS Smooth", L"Mượt kiểu macOS"), feel == ui::FeelPreset::MacSmooth},
            });
            addToggleRow(ID_MC_BLUR_ENABLED, colX + pad, colW - pad * 2, cy,
                         T(L"Wallpaper backdrop blur", L"Làm mờ hình nền phía sau"),
                         T(L"Softly blur the desktop wallpaper behind overview cards", L"Làm mờ nhẹ hình nền desktop khi mở Mission Control"), cfg.blurEnabled);
            addSliderRow(ID_MC_SLD_DIM, colX + pad, colW - pad * 2, cy,
                         T(L"Backdrop dim opacity", L"Độ tối lớp phủ nền"), fmtPct(cfg.dimOpacity), cfg.dimOpacity);
            addSliderRow(ID_MC_SLD_BLUR, colX + pad, colW - pad * 2, cy,
                         T(L"Blur intensity", L"Cường độ làm mờ"), fmtPct(cfg.blurIntensity), cfg.blurIntensity);
            addSliderRow(ID_MC_SLD_HOVER, colX + pad, colW - pad * 2, cy,
                         T(L"Card hover zoom", L"Độ phóng khi trỏ thẻ"), fmtScale(cfg.hoverScale), (cfg.hoverScale - 1.0) / 0.12);
            cy += px(6.0);
            cards_.push_back({{colX, cardTop, colW, cy - cardTop}, T(L"Motion & Backdrop", L"Chuyển động & Hình nền"), L"", false});
            y = cy + gap;
        }
        {
            const double cardTop = y;
            double cy = y + px(42.0);
            addToggleRow(ID_MC_DIMMER_ENABLE, colX + pad, colW - pad * 2, cy,
                         T(L"Enable Focus Dimmer (HazeOver-style)", L"Bật Focus Dimmer (làm dịu cửa sổ nền)"),
                         T(L"Dims everything behind the active window; auto-hides in fullscreen & overview", L"Phủ lớp tối nhẹ sau cửa sổ đang làm việc; tự ẩn khi mở game hay Mission Control"), cfg.focusDimmerEnabled);
            addSliderRow(ID_MC_SLD_DIMMER, colX + pad, colW - pad * 2, cy,
                         T(L"Focus dim strength", L"Độ tối cửa sổ nền"), fmtPct(cfg.focusDimmerOpacity), (cfg.focusDimmerOpacity - 0.05) / 0.70);
            cy += px(6.0);
            cards_.push_back({{colX, cardTop, colW, cy - cardTop}, T(L"Focus Mode", L"Chế độ tập trung"), cfg.focusDimmerEnabled ? T(L"On", L"Đang bật") : T(L"Off", L"Tắt"), cfg.focusDimmerEnabled});
            y = cy + gap;
        }
    } else if (page_ == ui::ControlCenterPage::TrafficLights) {
        const RegistryData emptyReg{};
        const RegistryData& user = host_.trafficUser ? host_.trafficUser() : emptyReg;
        const std::vector<AppInfo> detected = host_.trafficDetected ? host_.trafficDetected() : std::vector<AppInfo>{};

        // Top master + mode + actions card
        {
            const double cardTop = y;
            double cy = y + px(42.0);
            addToggleRow(ID_TL_ENABLE, colX + pad, colW - pad * 2, cy,
                         T(L"Enable Traffic Lights on application windows", L"Bật nút đèn giao thông trên cửa sổ ứng dụng"),
                         T(L"macOS close/minimize/zoom buttons with 9-layout hover tiling menu", L"Bộ 3 nút macOS kèm menu chia 9 bố cục khi di chuột vào nút xanh"), trafficOn);
            addToggleRow(ID_TL_TILING_HOTKEYS, colX + pad, colW - pad * 2, cy,
                         T(L"Window Shortcuts (Ctrl + Alt + Win + Arrows / C / T / M)", L"Phím tắt cửa sổ (Ctrl + Alt + Win + Mũi tên / C / T / M)"),
                         T(L"Arrows = Tile, C = Center, T = Pin Always-on-Top, M = Move to Next Monitor", L"Mũi tên = Chia khung, C = Căn giữa, T = Ghim nổi, M = Đẩy sang màn hình kế"), cfg.tilingHotkeys);
            addSegments(colX + pad, colW - pad * 2, cy, {
                {ID_TL_MODE_ALL, T(L"All Compatible", L"Tất cả tương thích"), user.mode == CoverMode::AllCompatible},
                {ID_TL_MODE_VERIFIED, T(L"Verified Only", L"Chỉ đã xác minh"), user.mode == CoverMode::VerifiedOnly},
                {ID_TL_MODE_LISTED, T(L"Listed Apps", L"Theo danh sách"), user.mode == CoverMode::ListedApps},
            });

            double bx = colX + pad;
            const double bh = px(30.0);
            addButton(ID_TL_ADD_APP, {bx, cy, px(136.0), bh},
                      tlSubTab_ == 2 ? T(L"Exclude App (.exe)...", L"Loại trừ ứng dụng (.exe)...") : T(L"Add App (.exe)...", L"Thêm ứng dụng (.exe)..."), false);
            bx += px(144.0);
            addButton(ID_TL_REFRESH, {bx, cy, px(90.0), bh}, T(L"Refresh", L"Làm mới"), false);
            bx += px(98.0);
            addButton(ID_TL_RESET_RULES, {bx, cy, px(124.0), bh}, T(L"Reset All Rules", L"Đặt lại mọi quy tắc"), false);
            cy += bh + px(12.0);

            int customCount = 0, exclCount = 0;
            for (const auto& [exe, st] : user.apps) {
                if (st.enabled && *st.enabled) ++customCount;
                else if (st.enabled && !*st.enabled) ++exclCount;
            }
            wchar_t lblDet[48], lblCus[48], lblExc[48];
            swprintf_s(lblDet, T(L"Detected (%zu)", L"Đã phát hiện (%zu)").c_str(), detected.size());
            swprintf_s(lblCus, T(L"Custom (%d)", L"Tùy chỉnh (%d)").c_str(), customCount);
            swprintf_s(lblExc, T(L"Excluded (%d)", L"Loại trừ (%d)").c_str(), exclCount);
            addSegments(colX + pad, colW - pad * 2, cy, {
                {ID_TL_SUBTAB_DETECTED, lblDet, tlSubTab_ == 0},
                {ID_TL_SUBTAB_CUSTOM, lblCus, tlSubTab_ == 1},
                {ID_TL_SUBTAB_EXCLUDED, lblExc, tlSubTab_ == 2},
            }, 30.0);
            cy += px(4.0);
            cards_.push_back({{colX, cardTop, colW, cy - cardTop}, T(L"Traffic Lights & Window Tiling", L"Nút cửa sổ & Chia khung"),
                              trafficOn ? T(L"Running", L"Đang chạy") : T(L"Off", L"Tắt"), trafficOn});
            y = cy + gap;
        }

        // Application list card
        {
            std::map<std::wstring, const AppInfo*> byExe;
            for (const auto& a : detected) byExe[a.exe] = &a;

            std::vector<std::pair<std::wstring, const AppInfo*>> rows;
            if (tlSubTab_ == 0) {
                for (const auto& a : detected) rows.emplace_back(a.exe, &a);
                for (const auto& [exe, st] : user.apps)
                    if (!byExe.count(exe)) rows.emplace_back(exe, nullptr);
            } else if (tlSubTab_ == 1) {
                for (const auto& [exe, st] : user.apps)
                    if (st.enabled && *st.enabled) rows.emplace_back(exe, byExe.count(exe) ? byExe[exe] : nullptr);
            } else {
                for (const auto& [exe, st] : user.apps)
                    if (st.enabled && !*st.enabled) rows.emplace_back(exe, byExe.count(exe) ? byExe[exe] : nullptr);
            }
            std::sort(rows.begin(), rows.end(), [](const auto& a, const auto& b) { return a.first < b.first; });

            const double cardTop = y;
            double cy = y + px(42.0);
            if (rows.empty()) {
                const std::wstring msg = tlSubTab_ == 0
                    ? (trafficOn ? T(L"Open or focus any app window to detect it automatically.", L"Mở hoặc chọn một cửa sổ ứng dụng để tự động phát hiện.")
                                 : T(L"Enable Traffic Lights above to start detecting compatible windows.", L"Bật Nút cửa sổ ở trên để bắt đầu phát hiện các cửa sổ tương thích."))
                    : (tlSubTab_ == 1 ? T(L"No custom-enabled apps yet. Use Add App (.exe)... or toggle any detected app.", L"Chưa có ứng dụng nào được bật thủ công. Dùng Thêm ứng dụng (.exe)... hoặc bật một ứng dụng đã phát hiện.")
                                      : T(L"No excluded apps. Toggle off any detected app or use Exclude App (.exe)...", L"Chưa loại trừ ứng dụng nào. Tắt một ứng dụng đã phát hiện hoặc dùng Loại trừ ứng dụng (.exe)..."));
                keycaps_.push_back({{colX + pad, cy, colW - pad * 2, px(30.0)}, T(L"Empty", L"Trống"), msg});
                cy += px(38.0);
            } else {
                for (const auto& [exe, info] : rows) {
                    const bool on = trafficEffectiveOn(user, exe, info);
                    addToggleRow(ID_TL_APP_TOGGLE, colX + pad, colW - pad * 2, cy,
                                 friendlyExeName(exe), trafficRowSubtitle(user, exe, info, vi), on, -1, exe);
                }
                cy += px(6.0);
            }
            const std::wstring heading = tlSubTab_ == 0 ? T(L"Applications", L"Ứng dụng") : (tlSubTab_ == 1 ? T(L"Custom Enabled Applications", L"Ứng dụng bật thủ công") : T(L"Excluded Applications", L"Ứng dụng bị loại trừ"));
            cards_.push_back({{colX, cardTop, colW, cy - cardTop}, heading, T(L"Live", L"Trực tiếp"), true});
            y = cy + gap;
        }
    } else if (page_ == ui::ControlCenterPage::Effects) {
        // Top master control + sub-tabs card
        {
            bool badgeOk = false;
            const std::wstring badge = effectsStatusBadge(ec, fxMetrics, badgeOk, vi);
            const double cardTop = y;
            double cy = y + px(40.0);
            addToggleRow(ID_FX_MASTER, colX + pad, colW - pad * 2, cy,
                         T(L"Enable Velora Effects (Master Switch)", L"Bật Velora Effects (công tắc chính)"),
                         T(L"Click-through D3D11/D2D overlays; automatically pauses during Mission Control", L"Lớp phủ D3D11/D2D không chặn chuột; tự tạm dừng khi mở Mission Control"), ec.masterEnabled);

            // Quick utility action row
            double bx = colX + pad;
            const double bh = px(30.0);
            addButton(ID_FX_CLEAR_DEP, {bx, cy, px(120.0), bh}, T(L"Clear Deposits", L"Xóa lớp đọng"), false);
            bx += px(128.0);
            addButton(ID_FX_CELEBRATE, {bx, cy, px(142.0), bh}, T(L"Trigger Celebration", L"Kích hoạt ăn mừng"), false);
            bx += px(150.0);
            addButton(ID_FX_RESET, {bx, cy, px(116.0), bh}, T(L"Reset Defaults", L"Khôi phục mặc định"), false);
            if (fxMetrics.state == effects::LifecycleState::Faulted) {
                bx += px(124.0);
                addButton(ID_FX_RETRY_GPU, {bx, cy, px(96.0), bh}, T(L"Retry GPU", L"Thử lại GPU"), true);
            }
            cy += bh + px(12.0);

            addSegments(colX + pad, colW - pad * 2, cy, {
                {ID_FX_SUBTAB_CATALOG, T(L"Catalog (57)", L"Thư viện (57)"), fxSubTab_ == 0},
                {ID_FX_SUBTAB_THEMES, T(L"Themes", L"Chủ đề"), fxSubTab_ == 4},
                {ID_FX_SUBTAB_PARAMS, T(L"Parameters", L"Thông số"), fxSubTab_ == 1},
                {ID_FX_SUBTAB_AUTO, T(L"Automation", L"Tự động hóa"), fxSubTab_ == 2},
                {ID_FX_SUBTAB_PERF, T(L"Performance", L"Hiệu năng"), fxSubTab_ == 3},
            }, 32.0);
            cy += px(4.0);
            cards_.push_back({{colX, cardTop, colW, cy - cardTop}, T(L"Velora Effects Engine", L"Bộ máy Velora Effects"), badge, badgeOk});
            y = cy + gap;
        }

        if (fxSubTab_ == 0) {
            // Category filter chips
            double cy = y;
            addSegments(colX, colW, cy, {
                {ID_FX_CAT_BASE + 0, T(L"All", L"Tất cả"), fxCatFilter_ == 0},
                {ID_FX_CAT_BASE + 1, T(L"Seasonal", L"Theo mùa"), fxCatFilter_ == 1},
                {ID_FX_CAT_BASE + 2, T(L"Weather", L"Thời tiết"), fxCatFilter_ == 2},
                {ID_FX_CAT_BASE + 3, T(L"Ambient", L"Không gian"), fxCatFilter_ == 3},
            }, 28.0);
            addSegments(colX, colW, cy, {
                {ID_FX_CAT_BASE + 4, T(L"Living", L"Sống động"), fxCatFilter_ == 4},
                {ID_FX_CAT_BASE + 5, T(L"Festive", L"Lễ hội"), fxCatFilter_ == 5},
                {ID_FX_CAT_BASE + 6, T(L"Motion", L"Cửa sổ"), fxCatFilter_ == 6},
                {ID_FX_CAT_BASE + 7, T(L"Cursor", L"Con trỏ"), fxCatFilter_ == 7},
            }, 28.0);
            y = cy + px(4.0);

            // Visual Effect Card Grid (2 or 3 columns depending on column width)
            const int cols = colW >= px(640.0) ? 3 : 2;
            const double cardGap = px(12.0);
            const double cardW = std::floor((colW - cardGap * (cols - 1)) / cols);
            const double cardH = px(188.0);
            const double tuneW = px(56.0), tuneH = px(24.0);

            int idx = 0;
            for (const auto& desc : effects::effectCatalog()) {
                if (fxCatFilter_ > 0 && int(desc.category) + 1 != fxCatFilter_) continue;
                const int col = idx % cols;
                const int row = idx / cols;
                const double cx = colX + col * (cardW + cardGap);
                const double rtop = y + row * (cardH + cardGap);

                Control c;
                c.id = ID_FX_CARD;
                c.kind = ControlKind::EffectCard;
                c.rect = {cx, rtop, cardW, cardH};
                c.hitRect = c.rect;
                c.auxHitRect = {cx + cardW - px(10.0) - tuneW, rtop + cardH - px(10.0) - tuneH, tuneW, tuneH};
                c.effectId = desc.id;
                c.title = effectName(desc, vi);
                c.subtitle = effectDescription(desc, vi);
                c.badgeText = toWide(desc.code);
                c.checked = isEffectActive(ec, desc.id);
                c.selected = (desc.id == fxSelected_);
                controls_.push_back(std::move(c));
                ++idx;
            }
            const int rows = (idx + cols - 1) / cols;
            y += rows * (cardH + cardGap);
        } else if (fxSubTab_ == 1) {
            // Parameters for selected effect
            const auto& desc = effects::descriptorOf(fxSelected_);
            const auto* existing = findEffectLayer(ec, fxSelected_);
            const effects::EffectParams p = existing ? existing->params : desc.defaults;
            const bool on = existing && existing->enabled;

            // Preview banner card
            {
                const double cardTop = y;
                // A live demo across the card (the real simulation on a mock desktop), the name and text below it.
                const double artW = colW - pad * 2;
                const double artH = std::clamp(std::round(artW * 0.42), px(190.0), px(300.0));
                const double bx = colX + pad, by = y + px(14.0);
                const double btnW = px(150.0);
                const double textY = by + artH + px(12.0);
                PreviewBanner b;
                b.artRect = {bx, by, artW, artH};
                b.titleRect = {bx, textY, std::max(0.0, artW - btnW - px(12.0)), px(24.0)};
                b.descRect = {bx, textY + px(28.0), artW, px(40.0)};
                b.effectId = fxSelected_;
                b.params = p;
                b.active = on;
                b.title = toWide(desc.code) + L" — " + effectName(desc, vi);
                b.desc = effectDescription(desc, vi);
                banners_.push_back(std::move(b));

                addButton(ID_FX_PARAM_ENABLE, {bx + artW - btnW, textY - px(2.0), btnW, px(28.0)},
                          on ? T(L"Active (Click to Off)", L"Đang bật (bấm để tắt)") : T(L"Enable Effect", L"Bật hiệu ứng"), on);
                const double cardBottom = textY + px(28.0) + px(40.0) + px(10.0);
                cards_.push_back({{colX, cardTop, colW, cardBottom - cardTop}, L"", L"", false});
                y = cardBottom + gap;
            }

            // Sliders card
            {
                const double cardTop = y;
                double cy = y + px(42.0);
                addSliderRow(ID_FX_SLD_DENSITY, colX + pad, colW - pad * 2, cy, T(L"Density", L"Mật độ"), fmtPct(p.density), p.density);
                addSliderRow(ID_FX_SLD_SIZE, colX + pad, colW - pad * 2, cy, T(L"Particle Size", L"Kích thước hạt"), fmtScale(p.size), (p.size - 0.1) / 1.9);
                addSliderRow(ID_FX_SLD_SPEED, colX + pad, colW - pad * 2, cy, T(L"Movement Speed", L"Tốc độ chuyển động"), fmtScale(p.speed), (p.speed - 0.1) / 1.9);
                addSliderRow(ID_FX_SLD_OPACITY, colX + pad, colW - pad * 2, cy, T(L"Opacity", L"Độ đậm"), fmtPct(p.opacity), (p.opacity - 0.05) / 0.95);
                addSliderRow(ID_FX_SLD_GLOW, colX + pad, colW - pad * 2, cy, T(L"Brightness / Glow", L"Độ sáng / Phát sáng"), fmtPct(p.glow), p.glow);
                addSliderRow(ID_FX_SLD_WIND, colX + pad, colW - pad * 2, cy, T(L"Wind Strength", L"Sức gió"), fmtPct(p.windStrength), p.windStrength);
                addSliderRow(ID_FX_SLD_WINDDIR, colX + pad, colW - pad * 2, cy, T(L"Wind Direction", L"Hướng gió"), fmtSignedPct(p.windDirection), (p.windDirection + 1.0) * 0.5);
                addSliderRow(ID_FX_SLD_GRAVITY, colX + pad, colW - pad * 2, cy, T(L"Gravity", L"Trọng lực"), fmtScale(p.gravity), p.gravity / 2.0);
                addSliderRow(ID_FX_SLD_DEPTH, colX + pad, colW - pad * 2, cy, T(L"Accumulation Depth", L"Độ dày lớp đọng"), fmtDip(p.maxDepthDip), (p.maxDepthDip - 2.0) / 30.0);
                addSliderRow(ID_FX_SLD_MELT, colX + pad, colW - pad * 2, cy, T(L"Melt / Fade Rate", L"Tốc độ tan / mờ dần"), fmtPct(p.meltRate), p.meltRate);
                addSliderRow(ID_FX_SLD_RATIO, colX + pad, colW - pad * 2, cy, T(L"Blossom / Petal Mix", L"Tỉ lệ hoa / cánh"), fmtPct(p.petalRatio), p.petalRatio);
                addSliderRow(ID_FX_SLD_CURSTR, colX + pad, colW - pad * 2, cy, T(L"Cursor Field Strength", L"Lực hút/đẩy của con trỏ"), fmtSignedPct(p.cursorStrength), (p.cursorStrength + 1.0) * 0.5);
                cy += px(6.0);
                cards_.push_back({{colX, cardTop, colW, cy - cardTop}, T(L"Visual & Physics Parameters", L"Thông số hình ảnh & vật lý"), T(L"Live", L"Trực tiếp"), true});
                y = cy + gap;
            }

            // Interaction toggles card
            {
                const double cardTop = y;
                double cy = y + px(42.0);
                addToggleRow(ID_FX_CHK_COLLISION, colX + pad, colW - pad * 2, cy, T(L"Window Edge Collision", L"Va chạm mép cửa sổ"),
                             T(L"Particles land and slide along visible window tops", L"Hạt rơi đáp và trượt trên mép trên của cửa sổ đang hiện"), p.collision);
                addToggleRow(ID_FX_CHK_ACCUM, colX + pad, colW - pad * 2, cy, T(L"Surface Accumulation", L"Đọng trên bề mặt"),
                             T(L"Snowbanks and petals build up naturally on ledges", L"Tuyết và cánh hoa đọng lại tự nhiên trên các mép"), p.accumulation);
                addToggleRow(ID_FX_CHK_TASKBAR, colX + pad, colW - pad * 2, cy, T(L"Taskbar Accumulation", L"Đọng trên thanh tác vụ"),
                             T(L"Allow deposits along the top edge of the Windows taskbar", L"Cho phép đọng dọc mép trên thanh tác vụ Windows"), p.taskbarAccumulation);
                addToggleRow(ID_FX_CHK_CURSOR, colX + pad, colW - pad * 2, cy, T(L"Cursor Interaction", L"Tương tác con trỏ"),
                             T(L"Cursor movement gently pushes or attracts nearby particles", L"Di chuột sẽ cuốn theo, đẩy hoặc đỡ các hạt ở gần"), p.cursorInteraction);
                if (desc.caps & effects::CapFlashesOptIn) {
                    addToggleRow(ID_FX_CHK_FLASH, colX + pad, colW - pad * 2, cy, T(L"Thunderstorm Muted Glow (Opt-in)", L"Ánh chớp dịu khi giông (tùy chọn)"),
                                 T(L"Off by default; automatically disabled under Reduce Motion", L"Mặc định tắt; tự tắt khi bật Giảm chuyển động"), p.flashOptIn);
                }
                cy += px(6.0);
                cards_.push_back({{colX, cardTop, colW, cy - cardTop}, T(L"Interaction & Surfaces", L"Tương tác & Bề mặt"), L"", false});
                y = cy + gap;
            }
        } else if (fxSubTab_ == 2) {
            // Automation (Dynamic Effects)
            const std::wstring wSum = host_.effectsWeatherSummary ? weatherSummary(host_.effectsWeatherSummary(), vi) : T(L"Offline", L"Ngoại tuyến");
            {
                const double cardTop = y;
                double cy = y + px(42.0);
                addToggleRow(ID_FX_AUTO_ENABLE, colX + pad, colW - pad * 2, cy,
                             T(L"Enable Dynamic Effects Automation", L"Bật tự động đổi hiệu ứng"),
                             T(L"Automatically switch atmosphere by local calendar, Lunar New Year, time of day, or opt-in weather", L"Tự đổi hiệu ứng theo lịch, Tết âm lịch, giờ trong ngày hoặc thời tiết (nếu bật)"), ec.automationEnabled);
                addToggleRow(ID_FX_AUTO_OVERRIDE, colX + pad, colW - pad * 2, cy,
                             T(L"Manual Override", L"Tạm dừng tự động"),
                             T(L"Pause automatic rule switching while you test manual effects", L"Tạm ngưng đổi theo quy tắc trong lúc bạn thử hiệu ứng thủ công"), ec.manualOverride);
                addToggleRow(ID_FX_WEATHER_ENABLE, colX + pad, colW - pad * 2, cy,
                             T(L"Opt-in Live Weather", L"Thời tiết trực tuyến (tùy chọn)"),
                             wSum, ec.weather.enabled);
                cy += px(6.0);
                cards_.push_back({{colX, cardTop, colW, cy - cardTop}, T(L"Automation Engine", L"Bộ tự động hóa"),
                                  ec.automationEnabled ? T(L"Enabled", L"Đang bật") : T(L"Off", L"Tắt"), ec.automationEnabled});
                y = cy + gap;
            }
            {
                const double cardTop = y;
                double cy = y + px(42.0);
                for (int i = 0; i < int(ec.rules.size()); ++i) {
                    const auto& rule = ec.rules[std::size_t(i)];
                    const auto& eff = effects::descriptorOf(rule.actionEffect);
                    const std::wstring sub = T(L"Triggers ", L"Kích hoạt ") + toWide(eff.code) + L" " + effectName(eff, vi);
                    addToggleRow(ID_FX_RULE_TOGGLE, colX + pad, colW - pad * 2, cy, (vi && rule.name == "Vietnamese Tet (Mai & Dao)" ? std::wstring(L"Tết Việt Nam (Mai & Đào)") : toWide(rule.name)), sub, rule.enabled, i);
                }
                cy += px(6.0);
                cards_.push_back({{colX, cardTop, colW, cy - cardTop}, T(L"Calendar & Time Rules", L"Quy tắc lịch & thời gian"), L"", false});
                y = cy + gap;
            }
        } else if (fxSubTab_ == 4) {
            // Event themes: what turns on by itself, a live demo of one theme, every theme as a card, personal dates.
            const effects::SolarDate today = todayLocal();
            std::vector<const effects::ThemeDescriptor*> manual;  // themes on by hand, oldest first
            for (const auto& id : ec.manualThemeIds)
                if (const auto* t = effects::themeById(id)) manual.push_back(t);
            const auto isManual = [&](const effects::ThemeDescriptor* t) { return std::find(manual.begin(), manual.end(), t) != manual.end(); };
            {
                const double cardTop = y;
                double cy = y + px(42.0);
                addToggleRow(ID_FX_AUTO_ENABLE, colX + pad, colW - pad * 2, cy,
                             T(L"Turn themes on by the calendar", L"Tự bật chủ đề theo lịch"),
                             T(L"Holidays by the lunar and solar calendar, your personal dates, night and season themes",
                               L"Ngày lễ theo âm lịch và dương lịch, ngày riêng của bạn, chủ đề đêm và theo mùa"), ec.automationEnabled);
                addToggleRow(ID_FX_MORNING, colX + pad, colW - pad * 2, cy,
                             T(L"Morning greeting", L"Lời chào buổi sáng"),
                             T(L"A short greeting the first time you sit down each morning (8 s)",
                               L"Một lời chào ngắn lần đầu bạn mở máy mỗi sáng (8 giây)"), ec.morningGreeting);
                keycaps_.push_back({{colX + pad, cy, colW - pad * 2, px(28.0)}, T(L"Bedtime", L"Giờ đi ngủ"),
                                    T(L"Calm night theme from this hour until 5:00", L"Chủ đề đêm dịu nhẹ từ giờ này đến 5:00")});
                cy += px(34.0);
                addSegments(colX + pad, colW - pad * 2, cy, {
                    {ID_FX_BEDTIME_BASE + 0, T(L"Off", L"Tắt"), ec.bedtimeHour < 0},
                    {ID_FX_BEDTIME_BASE + 1, L"22:00", ec.bedtimeHour == 22},
                    {ID_FX_BEDTIME_BASE + 2, L"23:00", ec.bedtimeHour == 23},
                    {ID_FX_BEDTIME_BASE + 3, L"00:00", ec.bedtimeHour == 0},
                }, 28.0);
                if (!manual.empty()) {
                    const std::wstring lbl = manual.size() == 1
                        ? T(L"Stop using ", L"Bỏ chủ đề ") + toWide(vi ? manual[0]->nameVi : manual[0]->nameEn)
                        : (vi ? L"Bỏ cả " + std::to_wstring(manual.size()) + L" chủ đề đang bật"
                              : L"Stop all " + std::to_wstring(manual.size()) + L" themes");
                    addButton(ID_FX_THEME_CLEAR, {colX + pad, cy, std::min(colW - pad * 2, px(320.0)), px(30.0)}, lbl, false);
                    cy += px(38.0);
                }
                cards_.push_back({{colX, cardTop, colW, cy - cardTop}, T(L"Event Themes", L"Chủ đề sự kiện"),
                                  !manual.empty() ? (manual.size() == 1 ? T(L"Chosen by hand", L"Đang chọn tay")
                                                                        : (vi ? std::to_wstring(manual.size()) + L" chủ đề cùng lúc"
                                                                              : std::to_wstring(manual.size()) + L" themes at once"))
                                                  : (ec.automationEnabled ? T(L"Automatic", L"Tự động") : T(L"Off", L"Tắt")),
                                  !manual.empty() || ec.automationEnabled});
                y = cy + gap;
            }
            const effects::ThemeDescriptor* sel = effects::themeById(fxThemeSel_);
            if (!sel) sel = &effects::themeCatalog().front();
            {
                const double cardTop = y;
                const double artW = colW - pad * 2;
                const double artH = std::clamp(std::round(artW * 0.40), px(180.0), px(280.0));
                const double bx = colX + pad, by = y + px(14.0);
                const double textY = by + artH + px(12.0);
                const double btnW = px(150.0);
                PreviewBanner b;
                b.artRect = {bx, by, artW, artH};
                b.titleRect = {bx, textY, std::max(0.0, artW - btnW * 2 - px(20.0)), px(24.0)};
                b.descRect = {bx, textY + px(28.0), artW, px(40.0)};
                b.effectId = sel->layers.empty() ? effects::EffectId::E01_WinterSnow : sel->layers.front().effectId;
                b.layers = sel->layers;
                b.key = sel->id;
                b.bannerText = sel->greetingVi;
                b.active = isManual(sel);
                b.title = toWide(sel->emoji) + L"  " + toWide(vi ? sel->nameVi : sel->nameEn);
                std::wstring d = toWide(vi ? effects::themeGroupNameVi(sel->group) : effects::themeGroupNameEn(sel->group));
                if (const auto next = effects::themeNextDate(*sel, today)) {
                    wchar_t buf[64];
                    swprintf_s(buf, L"  •  %ls %02d/%02d/%04d", vi ? L"Lần tới" : L"Next", next->day, next->month, next->year);
                    d += buf;
                } else {
                    d += vi ? L"  •  Bật bằng tay" : L"  •  On by hand";
                }
                d += vi ? L"  •  Bấm thẻ bên dưới để bật hoặc tắt; bật được tối đa 4 chủ đề cùng lúc"
                        : L"  •  Click cards below to turn themes on or off; up to 4 at once";
                b.desc = d;
                banners_.push_back(std::move(b));
                if (!sel->stickers.empty())
                    addButton(ID_FX_THEME_DECORATE, {bx + artW - btnW, textY - px(2.0), btnW, px(28.0)},
                              T(L"Decorate Screen…", L"Trang trí màn hình…"), true);
                const double cardBottom = textY + px(28.0) + px(40.0) + px(10.0);
                cards_.push_back({{colX, cardTop, colW, cardBottom - cardTop}, L"", L"", false});
                y = cardBottom + gap;
            }
            {
                double cy = y;
                std::vector<std::tuple<int, std::wstring, bool>> row1{{ID_FX_THEME_GRP_BASE, T(L"All", L"Tất cả"), fxThemeGroup_ == 0}};
                std::vector<std::tuple<int, std::wstring, bool>> row2;
                for (int g = 0; g < int(effects::ThemeGroup::Count); ++g) {
                    const auto grp = effects::ThemeGroup(g);
                    auto& row = g < 3 ? row1 : row2;
                    row.emplace_back(ID_FX_THEME_GRP_BASE + 1 + g, toWide(vi ? effects::themeGroupNameVi(grp) : effects::themeGroupNameEn(grp)),
                                     fxThemeGroup_ == g + 1);
                }
                addSegments(colX, colW, cy, row1, 28.0);
                addSegments(colX, colW, cy, row2, 28.0);
                y = cy + px(4.0);
            }
            {
                const int cols = colW >= px(640.0) ? 3 : 2;
                const double cardGap = px(10.0);
                const double cardW = std::floor((colW - cardGap * (cols - 1)) / cols);
                const double cardH = px(104.0);
                int idx = 0;
                for (const auto& t : effects::themeCatalog()) {
                    if (fxThemeGroup_ > 0 && int(t.group) + 1 != fxThemeGroup_) continue;
                    const double cx = colX + (idx % cols) * (cardW + cardGap);
                    const double rtop = y + (idx / cols) * (cardH + cardGap);
                    Control c;
                    c.id = ID_FX_THEME_CARD;
                    c.kind = ControlKind::ThemeCard;
                    c.rect = {cx, rtop, cardW, cardH};
                    c.hitRect = c.rect;
                    c.themeId = t.id;
                    c.title = toWide(vi ? t.nameVi : t.nameEn);
                    c.badgeText = toWide(t.emoji);
                    c.checked = isManual(&t);
                    c.selected = sel == &t;
                    if (!t.when.empty()) {
                        c.auxHitRect = {cx + cardW - px(10.0) - px(92.0), rtop + cardH - px(10.0) - px(22.0), px(92.0), px(22.0)};
                        const bool autoOn = effects::themeAutoEnabled(ec, t);
                        c.valueText = autoOn ? T(L"Auto: On", L"Tự bật: Có") : T(L"Auto: Off", L"Tự bật: Không");
                        c.primary = autoOn;
                        if (const auto next = effects::themeNextDate(t, today)) {
                            wchar_t buf[64];
                            if (*next == today) swprintf_s(buf, L"%ls", vi ? L"Hôm nay" : L"Today");
                            else swprintf_s(buf, L"%ls %02d/%02d/%04d", vi ? L"Lần tới" : L"Next", next->day, next->month, next->year);
                            c.subtitle = buf;
                        }
                    } else {
                        c.subtitle = t.group == effects::ThemeGroup::Personal ? T(L"From your personal dates", L"Theo ngày riêng của bạn")
                                                                              : T(L"On by hand", L"Bật bằng tay");
                    }
                    controls_.push_back(std::move(c));
                    ++idx;
                }
                y += ((idx + cols - 1) / cols) * (cardH + cardGap);
            }
            {
                // Personal dates: each with its kind, date, (countdown) hour and an optional label.
                const double cardTop = y;
                double cy = y + px(42.0);
                const double bh = px(26.0), bw = px(34.0);
                for (int i = 0; i < int(ec.personalEvents.size()); ++i) {
                    const auto& e = ec.personalEvents[std::size_t(i)];
                    double bx = colX + pad;
                    auto btn = [&](int id, double w, const std::wstring& lbl, bool primary = false) {
                        addButton(id, {bx, cy, w, bh}, lbl, primary);
                        controls_.back().extraIndex = i;
                        bx += w + px(6.0);
                    };
                    btn(ID_FX_PE_KIND, px(110.0), personalKindName(e.kind, vi), true);
                    wchar_t when[64];
                    if (e.year > 0) swprintf_s(when, L"%02d/%02d/%04d", e.day, e.month, e.year);
                    else swprintf_s(when, L"%02d/%02d  %ls", e.day, e.month, vi ? L"hằng năm" : L"yearly");
                    std::wstring info = when;
                    if (e.kind == effects::PersonalEventKind::Countdown) {
                        wchar_t hh[16];
                        swprintf_s(hh, L"  %02d:00", e.hour);
                        info += hh;
                    }
                    if (!e.label.empty()) info += L"  •  " + toWide(e.label);
                    keycaps_.push_back({{bx, cy, std::max(px(120.0), colX + colW - pad - bx - px(150.0)), bh}, when, info});
                    addButton(ID_FX_PE_RENAME, {colX + colW - pad - px(146.0), cy, px(80.0), bh}, T(L"Label…", L"Đặt tên…"), false);
                    controls_.back().extraIndex = i;
                    addButton(ID_FX_PE_DELETE, {colX + colW - pad - px(60.0), cy, px(60.0), bh}, T(L"Remove", L"Xóa"), false);
                    controls_.back().extraIndex = i;
                    cy += bh + px(6.0);
                    bx = colX + pad;
                    btn(ID_FX_PE_DAY_DEC, bw, T(L"D−", L"N−"));
                    btn(ID_FX_PE_DAY_INC, bw, T(L"D+", L"N+"));
                    btn(ID_FX_PE_MON_DEC, bw, T(L"M−", L"T−"));
                    btn(ID_FX_PE_MON_INC, bw, T(L"M+", L"T+"));
                    btn(ID_FX_PE_YEAR_DEC, bw, T(L"Y−", L"Năm−"));
                    btn(ID_FX_PE_YEAR_INC, bw, T(L"Y+", L"Năm+"));
                    if (e.kind == effects::PersonalEventKind::Countdown) {
                        btn(ID_FX_PE_HOUR_DEC, bw, T(L"H−", L"Giờ−"));
                        btn(ID_FX_PE_HOUR_INC, bw, T(L"H+", L"Giờ+"));
                    }
                    cy += bh + px(14.0);
                }
                if (ec.personalEvents.size() < effects::kMaxPersonalEvents) {
                    addButton(ID_FX_PE_ADD, {colX + pad, cy, px(180.0), px(30.0)}, T(L"+ Add a date", L"+ Thêm ngày riêng"), false);
                    cy += px(38.0);
                }
                cards_.push_back({{colX, cardTop, colW, cy - cardTop}, T(L"Your Dates", L"Ngày riêng của bạn"),
                                  T(L"Saved on this PC only", L"Chỉ lưu trên máy này"), true});
                y = cy + gap;
            }
        } else {
            // Performance & Scope
            {
                const double cardTop = y;
                double cy = y + px(44.0);
                addSegments(colX + pad, colW - pad * 2, cy, {
                    {ID_FX_QUAL_AUTO, T(L"Quality: Auto", L"Chất lượng: Tự động"), ec.quality == effects::QualityLevel::Auto},
                    {ID_FX_QUAL_LOW, T(L"Low", L"Thấp"), ec.quality == effects::QualityLevel::Low},
                    {ID_FX_QUAL_BALANCED, T(L"Balanced", L"Cân bằng"), ec.quality == effects::QualityLevel::Balanced},
                    {ID_FX_QUAL_HIGH, T(L"High", L"Cao"), ec.quality == effects::QualityLevel::High},
                });
                addSegments(colX + pad, colW - pad * 2, cy, {
                    {ID_FX_FPS_30, T(L"30 FPS Cap", L"Giới hạn 30 FPS"), ec.fpsLimit == 30},
                    {ID_FX_FPS_60, T(L"60 FPS Cap", L"Giới hạn 60 FPS"), ec.fpsLimit == 60},
                    {ID_FX_FPS_120, T(L"120 FPS Cap", L"Giới hạn 120 FPS"), ec.fpsLimit == 120},
                });
                addSegments(colX + pad, colW - pad * 2, cy, {
                    {ID_FX_FPS_144, T(L"144 FPS Cap", L"Giới hạn 144 FPS"), ec.fpsLimit == 144},
                    {ID_FX_FPS_180, T(L"180 FPS Cap", L"Giới hạn 180 FPS"), ec.fpsLimit == 180},
                    {ID_FX_FPS_240, T(L"240 FPS Cap", L"Giới hạn 240 FPS"), ec.fpsLimit == 240},
                });
                addSegments(colX + pad, colW - pad * 2, cy, {
                    {ID_FX_SCOPE_ALL, T(L"All Monitors", L"Mọi màn hình"), ec.monitorScope == effects::MonitorScope::All},
                    {ID_FX_SCOPE_PRIMARY, T(L"Primary Monitor Only", L"Chỉ màn hình chính"), ec.monitorScope == effects::MonitorScope::PrimaryOnly},
                });
                addSegments(colX + pad, colW - pad * 2, cy, {
                    {ID_FX_LAYER_OVER, T(L"Over Windows", L"Đè lên cửa sổ"), ec.windowLayering == effects::WindowLayering::OverWindows},
                    {ID_FX_LAYER_BEHIND, T(L"Behind Windows", L"Nằm sau cửa sổ"), ec.windowLayering == effects::WindowLayering::BehindWindows},
                    {ID_FX_LAYER_BEHIND_FOCUSED, T(L"Behind Focused Window", L"Sau cửa sổ đang dùng"), ec.windowLayering == effects::WindowLayering::BehindFocused},
                });
                addToggleRow(ID_FX_PAUSE_FS, colX + pad, colW - pad * 2, cy,
                             T(L"Pause in Fullscreen Apps & Games", L"Tạm dừng khi ứng dụng/game toàn màn hình"),
                             T(L"Automatically suspends rendering when a fullscreen window is active", L"Tự ngừng vẽ khi có cửa sổ toàn màn hình"), ec.pauseOnFullscreen);
                addToggleRow(ID_FX_PAUSE_BATT, colX + pad, colW - pad * 2, cy,
                             T(L"Pause on Battery Saver", L"Tạm dừng khi Tiết kiệm pin"),
                             T(L"Saves laptop battery whenever Windows Battery Saver is enabled", L"Tiết kiệm pin laptop khi Windows bật Tiết kiệm pin"), ec.pauseOnBatterySaver);
                addToggleRow(ID_FX_REDUCE_MOTION, colX + pad, colW - pad * 2, cy,
                             T(L"Respect Windows Reduce Motion", L"Theo cài đặt Giảm chuyển động của Windows"),
                             T(L"Calms particle motion and disables flashes when OS animations are off", L"Làm dịu chuyển động và tắt ánh chớp khi Windows tắt hiệu ứng động"), ec.respectReduceMotion);
                addToggleRow(ID_FX_QUIET_MODE, colX + pad, colW - pad * 2, cy,
                             T(L"Quiet Mode", L"Chế độ yên lặng"),
                             T(L"Temporarily silences all desktop effects without clearing your selection", L"Tạm ẩn mọi hiệu ứng mà không xóa lựa chọn của bạn"), ec.quietMode);
                addToggleRow(ID_FX_ALLOW_POC, colX + pad, colW - pad * 2, cy,
                             T(L"Enable Geometry-Only POC Effects (E38-E41)", L"Bật hiệu ứng thử nghiệm POC (E38-E41)"),
                             T(L"Opt-in experimental window-motion proxies", L"Hiệu ứng chuyển động cửa sổ thử nghiệm, chỉ vẽ khung hình học"), ec.allowPocEffects);
                cy += px(6.0);
                cards_.push_back({{colX, cardTop, colW, cy - cardTop}, T(L"Performance, Power & Scope", L"Hiệu năng, Nguồn & Phạm vi"), L"", false});
                y = cy + gap;
            }
            {
                const double cardTop = y;
                double cy = y + px(42.0);
                wchar_t buf[128];
                swprintf_s(buf, T(L"%d particles  •  %d deposits  •  %d entities", L"%d hạt  •  %d lớp đọng  •  %d thực thể").c_str(),
                           fxMetrics.activeParticles, fxMetrics.activeDeposits, fxMetrics.activeEntities);
                keycaps_.push_back({{colX + pad, cy, colW - pad * 2, px(28.0)}, T(L"Active Pool", L"Đang hoạt động"), buf});
                cy += px(32.0);
                swprintf_s(buf, T(L"%.1f FPS  •  Sim %.2f ms  •  Render %.2f ms", L"%.1f FPS  •  Mô phỏng %.2f ms  •  Vẽ %.2f ms").c_str(),
                           fxMetrics.measuredFps, fxMetrics.lastSimMs, fxMetrics.lastRenderMs);
                keycaps_.push_back({{colX + pad, cy, colW - pad * 2, px(28.0)}, T(L"Frame Budget", L"Thời gian khung hình"), buf});
                cy += px(36.0);
                cards_.push_back({{colX, cardTop, colW, cy - cardTop}, T(L"Live Telemetry", L"Số liệu trực tiếp"), T(L"Bounded", L"Có giới hạn"), true});
                y = cy + gap;
            }
        }
    } else if (page_ == ui::ControlCenterPage::System) {
        const bool autostart = host_.autostartEnabled ? host_.autostartEnabled() : false;
        const UpdateResult upd = host_.updateStatus ? host_.updateStatus() : UpdateResult{};
        {
            const double cardTop = y;
            double cy = y + px(42.0);
            addToggleRow(ID_SYS_AUTOSTART, colX + pad, colW - pad * 2, cy,
                         T(L"Start VeloraLumina with Windows", L"Khởi động VeloraLumina cùng Windows"),
                         T(L"Adds a per-user Run entry only; never modifies system policies or Explorer", L"Chỉ thêm mục Run cho người dùng hiện tại; không can thiệp hệ thống hay Explorer"), autostart);
            addSegments(colX + pad, colW - pad * 2, cy, {
                {ID_SYS_LANG_EN, L"English", !vi},
                {ID_SYS_LANG_VI, L"Tiếng Việt", vi},
            }, 32.0);
            cy += px(4.0);
            const double bw3 = std::floor((colW - pad * 2 - px(16.0)) / 3.0);
            addButton(ID_SYS_EXPORT_CFG, {colX + pad, cy, bw3, px(34.0)}, T(L"Export Setup...", L"Xuất cấu hình..."), false);
            addButton(ID_SYS_IMPORT_CFG, {colX + pad + bw3 + px(8.0), cy, bw3, px(34.0)}, T(L"Import Setup...", L"Nhập cấu hình..."), false);
            addButton(ID_SYS_OPEN_FOLDER, {colX + pad + (bw3 + px(8.0)) * 2.0, cy, bw3, px(34.0)}, T(L"Config Folder", L"Thư mục cấu hình"), false);
            cy += px(42.0);
            addButton(ID_SYS_RESET_MC, {colX + pad, cy, px(224.0), px(32.0)}, T(L"Reset Mission Control Defaults", L"Khôi phục mặc định Mission Control"), false);
            cy += px(32.0) + pad;
            cards_.push_back({{colX, cardTop, colW, cy - cardTop}, T(L"Startup, Language & Backup", L"Khởi động, Ngôn ngữ & Sao lưu"),
                              configToast_, configToastOk_});
            y = cy + gap;
        }
        {
            const double cardTop = y;
            double cy = y + px(42.0);
            keycaps_.push_back({{colX + pad, cy, colW - pad * 2, px(28.0)}, T(L"Version", L"Phiên bản"), L"VeloraLumina " + appVersionW() + L" (MIT License)"});
            cy += px(32.0);
            keycaps_.push_back({{colX + pad, cy, colW - pad * 2, px(28.0)}, T(L"Stack", L"Công nghệ"), T(L"C++20 / Win32 / Direct2D / DirectComposition (No WebView)", L"C++20 / Win32 / Direct2D / DirectComposition (không WebView)")});
            cy += px(32.0);
            keycaps_.push_back({{colX + pad, cy, colW - pad * 2, px(28.0)}, T(L"Memory", L"Bộ nhớ"), T(L"Control Center releases all GPU & UI resources on close", L"Đóng Control Center là giải phóng sạch toàn bộ GPU & UI RAM")});
            cy += px(38.0);
            std::wstring updBtn = T(L"Check for Updates", L"Kiểm tra cập nhật");
            bool updPrimary = false;
            std::wstring aboutBadge = T(L"Open Source", L"Mã nguồn mở");
            bool aboutBadgeOk = true;
            if (upd.state == UpdateResult::State::Checking) {
                updBtn = T(L"Checking GitHub...", L"Đang kiểm tra...");
            } else if (upd.state == UpdateResult::State::UpToDate) {
                updBtn = T(L"Up to date (" , L"Bản mới nhất (") + toWide(upd.latestTag) + L")";
                aboutBadge = T(L"Up to date", L"Mới nhất");
            } else if (upd.state == UpdateResult::State::UpdateAvailable) {
                updBtn = T(L"Download ", L"Tải bản mới ") + toWide(upd.latestTag);
                updPrimary = true;
                aboutBadge = toWide(upd.latestTag);
            } else if (upd.state == UpdateResult::State::Error) {
                updBtn = T(L"Retry Update Check", L"Thử kiểm tra lại");
                aboutBadge = toWide(upd.error);
                aboutBadgeOk = false;
            }
            const double bw2 = std::floor((colW - pad * 2 - px(10.0)) * 0.5);
            addButton(ID_SYS_CHECK_UPDATE, {colX + pad, cy, bw2, px(34.0)}, updBtn, updPrimary);
            addButton(ID_SYS_OPEN_GITHUB, {colX + pad + bw2 + px(10.0), cy, bw2, px(34.0)}, T(L"Star VeloraLumina on GitHub", L"Tặng sao trên GitHub"), !updPrimary);
            cy += px(34.0) + pad;
            cards_.push_back({{colX, cardTop, colW, cy - cardTop}, T(L"About & Updates (Manual Only)", L"Giới thiệu & Cập nhật (Thủ công)"), aboutBadge, aboutBadgeOk});
            y = cy + gap;
        }
    }

    contentHeight_ = (y + scrollY_) - shell_.viewport.y + px(16.0);
    const double clamped = ui::clampScrollOffset(scrollY_, contentHeight_, shell_.viewport.h);
    if (std::abs(clamped - scrollY_) > 0.5) {
        scrollY_ = clamped;
        rebuildScene();
    }
}

void ControlCenterWindow::render() {
    if (!ensureD2D()) return;

    const double now = nowSec();
    const double navY = navIndicatorY_.value(now);
    const bool hoverAnimActive = (hoverCtrl_ >= 0 && hoverCtrl_ < int(controls_.size()) &&
                                  controls_[std::size_t(hoverCtrl_)].kind == ControlKind::EffectCard && !reducedMotion());
    bool stillAnim = !navIndicatorY_.settled(now) || hoverAnimActive;
    const bool vi = host_.config && host_.config().language == "vi";

    const double s = dpiScale();
    auto px = [&](double dip) { return std::round(dip * s); };

    rt_->BeginDraw();
    rt_->Clear(toColor(theme_.windowBg));

    // Sidebar background + hairline divider
    brush_->SetColor(toColor(theme_.sidebarBg));
    rt_->FillRectangle(toRect(shell_.sidebar), brush_.Get());
    brush_->SetColor(toColor(theme_.divider));
    rt_->DrawLine(D2D1::Point2F(float(shell_.sidebarWidth), 0.f),
                  D2D1::Point2F(float(shell_.sidebarWidth), float(height_)), brush_.Get(), 1.f);

    // Brand & version
    brush_->SetColor(toColor(theme_.textPrimary));
    rt_->DrawTextW(L"VeloraLumina", 12, fmtBrand_.Get(), toRect(shell_.brandRect), brush_.Get());
    brush_->SetColor(toColor(theme_.textMuted));
    const std::wstring ver = L"v" + appVersionW() + L"  •  Native";
    rt_->DrawTextW(ver.c_str(), UINT32(ver.size()), fmtSub_.Get(), toRect(shell_.versionRect), brush_.Get());

    // Sidebar items + animated selection pill & accent bar
    const Rect selBase = shell_.navItems[std::size_t(page_)];
    const Rect selPill{selBase.x, navY, selBase.w, selBase.h};
    brush_->SetColor(toColor(theme_.pillSelected));
    rt_->FillRoundedRectangle(rounded(selPill, shell_.itemRadius), brush_.Get());
    brush_->SetColor(toColor(theme_.accent));
    const Rect accentBar{selPill.x + px(3.0), selPill.y + px(9.0), px(3.0), std::max(px(12.0), selPill.h - px(18.0))};
    rt_->FillRoundedRectangle(rounded(accentBar, px(1.5)), brush_.Get());

    for (int i = 0; i < ui::kControlCenterPageCount; ++i) {
        const Rect& r = shell_.navItems[std::size_t(i)];
        if (i == hoverNav_ && i != int(page_)) {
            brush_->SetColor(toColor(theme_.cardHover));
            rt_->FillRoundedRectangle(rounded(r, shell_.itemRadius), brush_.Get());
        }
        const wchar_t* lbl = pageLabel(ui::ControlCenterPage(i), vi);
        brush_->SetColor(toColor(i == int(page_) ? theme_.textPrimary : theme_.textSecondary));
        Rect tr{r.x + px(14.0), r.y, std::max(0.0, r.w - px(20.0)), r.h};
        rt_->DrawTextW(lbl, UINT32(wcslen(lbl)), fmtBody_.Get(), toRect(tr), brush_.Get());
    }

    // Header
    {
        const double hx = shell_.contentColumn.x;
        const double hw = shell_.contentColumn.w;
        const wchar_t* title = pageLabel(page_, vi);
        const wchar_t* sub = pageSubtitle(page_, vi);
        brush_->SetColor(toColor(theme_.textPrimary));
        rt_->DrawTextW(title, UINT32(wcslen(title)), fmtTitle_.Get(),
                       toRect({hx, px(12.0), hw, px(28.0)}), brush_.Get());
        brush_->SetColor(toColor(theme_.textMuted));
        rt_->DrawTextW(sub, UINT32(wcslen(sub)), fmtSub_.Get(),
                       toRect({hx, px(40.0), hw, px(18.0)}), brush_.Get());
    }

    // Scrollable viewport
    rt_->PushAxisAlignedClip(toRect(shell_.viewport), D2D1_ANTIALIAS_MODE_ALIASED);

    // Cards
    for (const auto& card : cards_) {
        if (card.rect.bottom() < shell_.viewport.y - 20.0 || card.rect.y > shell_.viewport.bottom() + 20.0) continue;
        brush_->SetColor(toColor(theme_.cardBg));
        rt_->FillRoundedRectangle(rounded(card.rect, shell_.cardRadius), brush_.Get());
        brush_->SetColor(toColor(theme_.border));
        rt_->DrawRoundedRectangle(rounded(card.rect, shell_.cardRadius), brush_.Get(), 1.f);

        if (!card.heading.empty()) {
            brush_->SetColor(toColor(theme_.textPrimary));
            Rect hr{card.rect.x + px(16.0), card.rect.y + px(12.0), card.rect.w - px(120.0), px(22.0)};
            rt_->DrawTextW(card.heading.c_str(), UINT32(card.heading.size()), fmtHeading_.Get(), toRect(hr), brush_.Get());
        }

        if (!card.badge.empty()) {
            const double bw = std::max(px(64.0), double(card.badge.size()) * px(7.2) + px(18.0));
            const Rect br{card.rect.right() - px(16.0) - bw, card.rect.y + px(12.0), bw, px(22.0)};
            ui::ColorRGBA bg = card.badgeOk ? theme_.statusOk : theme_.statusOff;
            bg.a = theme_.dark ? 0.18f : 0.14f;
            brush_->SetColor(toColor(bg));
            rt_->FillRoundedRectangle(rounded(br, px(11.0)), brush_.Get());
            brush_->SetColor(toColor(card.badgeOk ? theme_.statusOk : theme_.textSecondary));
            rt_->DrawTextW(card.badge.c_str(), UINT32(card.badge.size()), fmtBadge_.Get(), toRect(br), brush_.Get());
        }
    }

    // Preview banners (Parameters tab)
    for (const auto& b : banners_) {
        if (b.artRect.bottom() < shell_.viewport.y - 20.0 || b.artRect.y > shell_.viewport.bottom() + 20.0) continue;
        if (drawEffectPreview(b, now)) stillAnim = true;  // the live demo keeps frames coming while it shows
        else ui::drawEffectPreviewArtwork(rt_.Get(), brush_.Get(), b.artRect, px(8.0), b.effectId, b.active);
        brush_->SetColor(toColor(theme_.textPrimary));
        rt_->DrawTextW(b.title.c_str(), UINT32(b.title.size()), fmtHeading_.Get(), toRect(b.titleRect), brush_.Get());
        brush_->SetColor(toColor(theme_.textSecondary));
        rt_->DrawTextW(b.desc.c_str(), UINT32(b.desc.size()), fmtSubWrap_.Get(), toRect(b.descRect), brush_.Get());
    }

    // Keycap / info rows
    for (const auto& k : keycaps_) {
        if (k.rect.bottom() < shell_.viewport.y - 20.0 || k.rect.y > shell_.viewport.bottom() + 20.0) continue;
        const double kw = std::min(px(230.0), k.rect.w * 0.44);
        const Rect pill{k.rect.x, k.rect.y + px(2.0), kw, k.rect.h - px(4.0)};
        brush_->SetColor(toColor(theme_.keycapBg));
        rt_->FillRoundedRectangle(rounded(pill, px(6.0)), brush_.Get());
        brush_->SetColor(toColor(theme_.border));
        rt_->DrawRoundedRectangle(rounded(pill, px(6.0)), brush_.Get(), 1.f);
        brush_->SetColor(toColor(theme_.textPrimary));
        rt_->DrawTextW(k.keys.c_str(), UINT32(k.keys.size()), fmtSub_.Get(),
                       toRect({pill.x + px(10.0), pill.y, std::max(0.0, pill.w - px(16.0)), pill.h}), brush_.Get());
        brush_->SetColor(toColor(theme_.textSecondary));
        rt_->DrawTextW(k.label.c_str(), UINT32(k.label.size()), fmtSub_.Get(),
                       toRect({pill.right() + px(12.0), k.rect.y, std::max(0.0, k.rect.right() - pill.right() - px(12.0)), k.rect.h}),
                       brush_.Get());
    }

    // Interactive Controls
    for (int i = 0; i < int(controls_.size()); ++i) {
        const Control& c = controls_[std::size_t(i)];
        if (c.rect.bottom() < shell_.viewport.y - 20.0 || c.rect.y > shell_.viewport.bottom() + 20.0) continue;
        const bool hot = (i == hoverCtrl_);

        if (c.kind == ControlKind::EffectCard) {
            // Card container
            brush_->SetColor(toColor(hot ? theme_.cardHover : theme_.cardBg));
            rt_->FillRoundedRectangle(rounded(c.rect, shell_.cardRadius), brush_.Get());
            brush_->SetColor(toColor(c.checked ? theme_.accent : theme_.border));
            rt_->DrawRoundedRectangle(rounded(c.rect, shell_.cardRadius), brush_.Get(), c.checked ? float(px(1.6)) : 1.f);

            // Procedural artwork thumbnail at top of card (animates only while hovered)
            const double artPad = px(8.0);
            const double artH = px(92.0);
            const Rect artRect{c.rect.x + artPad, c.rect.y + artPad, std::max(0.0, c.rect.w - artPad * 2), artH};
            const double phase = (hot && hoverAnimActive) ? std::max(0.0, now - hoverAnimStart_) : 0.0;
            ui::drawEffectPreviewArtwork(rt_.Get(), brush_.Get(), artRect, px(7.0), c.effectId, c.checked, phase);

            // Top-left code badge (E01..E45)
            const Rect codePill{artRect.x + px(6.0), artRect.y + px(6.0), px(36.0), px(18.0)};
            brush_->SetColor(D2D1::ColorF(0.f, 0.f, 0.f, 0.56f));
            rt_->FillRoundedRectangle(rounded(codePill, px(5.0)), brush_.Get());
            brush_->SetColor(D2D1::ColorF(1.f, 1.f, 1.f, 0.94f));
            rt_->DrawTextW(c.badgeText.c_str(), UINT32(c.badgeText.size()), fmtBadge_.Get(), toRect(codePill), brush_.Get());

            // Top-right ON pill when active
            if (c.checked) {
                const Rect onPill{artRect.right() - px(40.0), artRect.y + px(6.0), px(34.0), px(18.0)};
                brush_->SetColor(toColor(theme_.accent));
                rt_->FillRoundedRectangle(rounded(onPill, px(9.0)), brush_.Get());
                brush_->SetColor(toColor(theme_.accentText));
                rt_->DrawTextW(vi ? L"BẬT" : L"ON", 3 - !vi, fmtBadge_.Get(), toRect(onPill), brush_.Get());
            }

            // Title & wrapped short description
            const double textX = c.rect.x + px(10.0);
            const double textW = std::max(0.0, c.rect.w - px(20.0));
            const double titleY = artRect.bottom() + px(7.0);
            brush_->SetColor(toColor(theme_.textPrimary));
            rt_->DrawTextW(c.title.c_str(), UINT32(c.title.size()), fmtHeading_.Get(),
                           toRect({textX, titleY, textW, px(20.0)}), brush_.Get());
            brush_->SetColor(toColor(theme_.textMuted));
            {
                // Two lines at most, ending in an ellipsis: the full text is on the Parameters tab.
                Microsoft::WRL::ComPtr<IDWriteTextLayout> lay;
                const float descH = float(px(31.0));
                if (SUCCEEDED(dwrite_->CreateTextLayout(c.subtitle.c_str(), UINT32(c.subtitle.size()), fmtSubWrap_.Get(),
                                                        float(textW), descH, &lay))) {
                    DWRITE_TRIMMING trim{DWRITE_TRIMMING_GRANULARITY_WORD, 0, 0};
                    Microsoft::WRL::ComPtr<IDWriteInlineObject> ellip;
                    if (SUCCEEDED(dwrite_->CreateEllipsisTrimmingSign(lay.Get(), &ellip))) lay->SetTrimming(&trim, ellip.Get());
                    rt_->PushAxisAlignedClip(toRect({textX, titleY + px(21.0), textW, double(descH)}), D2D1_ANTIALIAS_MODE_ALIASED);
                    rt_->DrawTextLayout(D2D1::Point2F(float(textX), float(titleY + px(21.0))), lay.Get(), brush_.Get());
                    rt_->PopAxisAlignedClip();
                }
            }

            // Bottom status hint + Tune button
            const double footY = c.auxHitRect.y;
            brush_->SetColor(toColor(c.checked ? theme_.accent : theme_.textMuted));
            const wchar_t* hint = c.checked ? (vi ? L"Đang bật — bấm để tắt" : L"Active — click to disable") : (vi ? L"Bấm để bật" : L"Click to enable");
            rt_->DrawTextW(hint, UINT32(wcslen(hint)), fmtSub_.Get(),
                           toRect({textX, footY, std::max(0.0, c.auxHitRect.x - textX - px(6.0)), c.auxHitRect.h}), brush_.Get());

            const bool tuneHot = hot && hoverAux_;
            brush_->SetColor(toColor(tuneHot ? theme_.accent : theme_.keycapBg));
            rt_->FillRoundedRectangle(rounded(c.auxHitRect, px(6.0)), brush_.Get());
            if (!tuneHot) {
                brush_->SetColor(toColor(theme_.border));
                rt_->DrawRoundedRectangle(rounded(c.auxHitRect, px(6.0)), brush_.Get(), 1.f);
            }
            brush_->SetColor(toColor(tuneHot ? theme_.accentText : theme_.textPrimary));
            rt_->DrawTextW(vi ? L"Chỉnh" : L"Tune", vi ? 5 : 4, fmtBadge_.Get(), toRect(c.auxHitRect), brush_.Get());
        } else if (c.kind == ControlKind::ThemeCard) {
            brush_->SetColor(toColor(hot ? theme_.cardHover : theme_.cardBg));
            rt_->FillRoundedRectangle(rounded(c.rect, shell_.cardRadius), brush_.Get());
            brush_->SetColor(toColor(c.checked ? theme_.accent : (c.selected ? theme_.textMuted : theme_.border)));
            rt_->DrawRoundedRectangle(rounded(c.rect, shell_.cardRadius), brush_.Get(), c.checked ? float(px(1.8)) : 1.f);
            // Emoji tile on the left, name and next date beside it.
            const Rect tile{c.rect.x + px(10.0), c.rect.y + px(10.0), px(44.0), px(44.0)};
            brush_->SetColor(toColor(theme_.keycapBg));
            rt_->FillRoundedRectangle(rounded(tile, px(10.0)), brush_.Get());
            brush_->SetColor(toColor(theme_.textPrimary));
            rt_->DrawTextW(c.badgeText.c_str(), UINT32(c.badgeText.size()), fmtTitle_.Get(),
                           toRect({tile.x, tile.y + px(4.0), tile.w, tile.h}), brush_.Get(), D2D1_DRAW_TEXT_OPTIONS_ENABLE_COLOR_FONT);
            const double tx = tile.right() + px(10.0), tw = std::max(0.0, c.rect.right() - tx - px(10.0));
            rt_->DrawTextW(c.title.c_str(), UINT32(c.title.size()), fmtHeading_.Get(), toRect({tx, c.rect.y + px(10.0), tw, px(20.0)}),
                           brush_.Get(), D2D1_DRAW_TEXT_OPTIONS_CLIP);
            brush_->SetColor(toColor(theme_.textMuted));
            rt_->DrawTextW(c.subtitle.c_str(), UINT32(c.subtitle.size()), fmtSub_.Get(), toRect({tx, c.rect.y + px(32.0), tw, px(18.0)}),
                           brush_.Get(), D2D1_DRAW_TEXT_OPTIONS_CLIP);
            if (c.checked) {
                const Rect onPill{c.rect.x + px(10.0), c.rect.bottom() - px(32.0), px(86.0), px(22.0)};
                brush_->SetColor(toColor(theme_.accent));
                rt_->FillRoundedRectangle(rounded(onPill, px(11.0)), brush_.Get());
                brush_->SetColor(toColor(theme_.accentText));
                const wchar_t* t = vi ? L"ĐANG DÙNG" : L"IN USE";
                rt_->DrawTextW(t, UINT32(wcslen(t)), fmtBadge_.Get(), toRect(onPill), brush_.Get());
            }
            if (c.auxHitRect.w > 0.0) {
                const bool auxHot = hot && hoverAux_;
                brush_->SetColor(toColor(auxHot ? theme_.accent : (c.primary ? theme_.keycapBg : theme_.cardBg)));
                rt_->FillRoundedRectangle(rounded(c.auxHitRect, px(11.0)), brush_.Get());
                brush_->SetColor(toColor(theme_.border));
                rt_->DrawRoundedRectangle(rounded(c.auxHitRect, px(11.0)), brush_.Get(), 1.f);
                brush_->SetColor(toColor(auxHot ? theme_.accentText : (c.primary ? theme_.textPrimary : theme_.textMuted)));
                rt_->DrawTextW(c.valueText.c_str(), UINT32(c.valueText.size()), fmtBadge_.Get(), toRect(c.auxHitRect), brush_.Get());
            }
        } else if (c.kind == ControlKind::Toggle) {
            if (hot) {
                brush_->SetColor(toColor(theme_.cardHover));
                Rect bg{c.rect.x - px(8.0), c.rect.y, c.rect.w + px(16.0), c.rect.h};
                rt_->FillRoundedRectangle(rounded(bg, shell_.itemRadius), brush_.Get());
            }
            const double textW = std::max(0.0, c.hitRect.x - c.rect.x - px(12.0));
            if (c.subtitle.empty()) {
                brush_->SetColor(toColor(theme_.textPrimary));
                rt_->DrawTextW(c.title.c_str(), UINT32(c.title.size()), fmtBody_.Get(),
                               toRect({c.rect.x, c.rect.y, textW, c.rect.h}), brush_.Get());
            } else {
                brush_->SetColor(toColor(theme_.textPrimary));
                rt_->DrawTextW(c.title.c_str(), UINT32(c.title.size()), fmtBody_.Get(),
                               toRect({c.rect.x, c.rect.y + px(4.0), textW, px(21.0)}), brush_.Get());
                brush_->SetColor(toColor(theme_.textMuted));
                rt_->DrawTextW(c.subtitle.c_str(), UINT32(c.subtitle.size()), fmtSub_.Get(),
                               toRect({c.rect.x, c.rect.y + px(25.0), textW, px(18.0)}), brush_.Get());
            }
            const double rad = c.hitRect.h * 0.5;
            brush_->SetColor(toColor(c.checked ? (hot ? theme_.accentHover : theme_.accent) : theme_.switchTrackOff));
            rt_->FillRoundedRectangle(rounded(c.hitRect, rad), brush_.Get());
            const double knobR = c.hitRect.h * 0.36;
            const double knobCx = c.checked ? (c.hitRect.right() - rad) : (c.hitRect.x + rad);
            const double knobCy = c.hitRect.y + rad;
            brush_->SetColor(toColor(theme_.switchKnob));
            rt_->FillEllipse(D2D1::Ellipse(D2D1::Point2F(float(knobCx), float(knobCy)), float(knobR), float(knobR)), brush_.Get());
        } else if (c.kind == ControlKind::Slider) {
            const double textW = std::max(0.0, c.hitRect.x - c.rect.x - px(12.0));
            brush_->SetColor(toColor(theme_.textPrimary));
            rt_->DrawTextW(c.title.c_str(), UINT32(c.title.size()), fmtBody_.Get(),
                           toRect({c.rect.x, c.rect.y, textW, c.rect.h}), brush_.Get());
            const double barH = px(4.0);
            const double barY = c.hitRect.y + (c.hitRect.h - barH) * 0.5;
            const Rect track{c.hitRect.x, barY, c.hitRect.w, barH};
            brush_->SetColor(toColor(theme_.sliderTrack));
            rt_->FillRoundedRectangle(rounded(track, barH * 0.5), brush_.Get());
            const double fillW = c.hitRect.w * std::clamp(c.value, 0.0, 1.0);
            if (fillW > 0.5) {
                brush_->SetColor(toColor(theme_.accent));
                rt_->FillRoundedRectangle(rounded({track.x, barY, fillW, barH}, barH * 0.5), brush_.Get());
            }
            const double thumbR = hot || dragSliderId_ == c.id ? px(8.0) : px(6.5);
            const double thumbX = track.x + fillW;
            const double thumbY = c.hitRect.y + c.hitRect.h * 0.5;
            brush_->SetColor(toColor(theme_.switchKnob));
            rt_->FillEllipse(D2D1::Ellipse(D2D1::Point2F(float(thumbX), float(thumbY)), float(thumbR), float(thumbR)), brush_.Get());
            brush_->SetColor(toColor(theme_.accent));
            rt_->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(float(thumbX), float(thumbY)), float(thumbR), float(thumbR)), brush_.Get(), float(px(1.5)));
            brush_->SetColor(toColor(theme_.textSecondary));
            rt_->DrawTextW(c.valueText.c_str(), UINT32(c.valueText.size()), fmtSub_.Get(),
                           toRect({c.hitRect.right() + px(8.0), c.rect.y, c.rect.right() - c.hitRect.right() - px(8.0), c.rect.h}),
                           brush_.Get());
        } else if (c.kind == ControlKind::Button || c.kind == ControlKind::Segment) {
            const bool active = (c.kind == ControlKind::Segment) ? c.selected : c.primary;
            ui::ColorRGBA bg = active ? (hot ? theme_.accentHover : theme_.accent)
                                      : (hot ? theme_.cardHover : theme_.keycapBg);
            brush_->SetColor(toColor(bg));
            rt_->FillRoundedRectangle(rounded(c.rect, shell_.itemRadius), brush_.Get());
            if (!active) {
                brush_->SetColor(toColor(theme_.border));
                rt_->DrawRoundedRectangle(rounded(c.rect, shell_.itemRadius), brush_.Get(), 1.f);
            }
            brush_->SetColor(toColor(active ? theme_.accentText : theme_.textPrimary));
            rt_->DrawTextW(c.title.c_str(), UINT32(c.title.size()), fmtBadge_.Get(), toRect(c.rect), brush_.Get());
        }
    }

    // Subtle scrollbar when content overflows
    if (contentHeight_ > shell_.viewport.h + 1.0) {
        const double ratio = shell_.viewport.h / contentHeight_;
        const double barH = std::max(px(28.0), shell_.viewport.h * ratio);
        const double maxScroll = contentHeight_ - shell_.viewport.h;
        const double barY = shell_.viewport.y + (scrollY_ / maxScroll) * (shell_.viewport.h - barH);
        const Rect bar{shell_.viewport.right() - px(6.0), barY, px(3.5), barH};
        brush_->SetColor(toColor(theme_.textMuted));
        rt_->FillRoundedRectangle(rounded(bar, px(2.0)), brush_.Get());
    }

    rt_->PopAxisAlignedClip();

    const HRESULT hr = rt_->EndDraw();
    if (hr == D2DERR_RECREATE_TARGET) {
        preview_.reset();
        rt_.Reset();
        brush_.Reset();
        InvalidateRect(hwnd_, nullptr, FALSE);
    }

    if (stillAnim) frame_pacer::request(hwnd_);
    else animating_ = false;
}

void ControlCenterWindow::onClickControl(const Control& c, bool auxClicked) {
    const bool vi = host_.config && host_.config().language == "vi";
    auto editFx = [&](auto&& fn) {
        if (!host_.effectsConfig || !host_.applyEffectsConfig) return;
        effects::EffectsConfig ec = host_.effectsConfig();
        fn(ec);
        host_.applyEffectsConfig(ec);
    };

    if (c.id >= ID_FX_THEME_GRP_BASE && c.id <= ID_FX_THEME_GRP_BASE + int(effects::ThemeGroup::Count)) {
        fxThemeGroup_ = c.id - ID_FX_THEME_GRP_BASE;
        rebuildScene();
        InvalidateRect(hwnd_, nullptr, FALSE);
        return;
    }
    if (c.id >= ID_FX_BEDTIME_BASE && c.id < ID_FX_BEDTIME_BASE + 4) {
        static constexpr int hours[4] = {-1, 22, 23, 0};
        const int hr = hours[c.id - ID_FX_BEDTIME_BASE];
        editFx([&](effects::EffectsConfig& ec) { ec.bedtimeHour = hr; });
        rebuildScene();
        InvalidateRect(hwnd_, nullptr, FALSE);
        return;
    }
    if (c.id >= ID_FX_PE_KIND && c.id <= ID_FX_PE_DELETE) {
        std::wstring label;
        if (c.id == ID_FX_PE_RENAME) {
            const auto cur = host_.effectsConfig ? host_.effectsConfig() : effects::EffectsConfig{};
            if (c.extraIndex < 0 || c.extraIndex >= int(cur.personalEvents.size())) return;
            label = toWide(cur.personalEvents[std::size_t(c.extraIndex)].label);
            if (!promptText(hwnd_, vi ? L"Tên của ngày này" : L"Label for this date", label)) return;
        }
        editFx([&](effects::EffectsConfig& ec) {
            if (c.extraIndex < 0 || c.extraIndex >= int(ec.personalEvents.size())) return;
            auto& e = ec.personalEvents[std::size_t(c.extraIndex)];
            const int yr = e.year > 0 ? e.year : 2024;  // a leap year: 29/02 stays possible for yearly dates
            switch (c.id) {
            case ID_FX_PE_KIND: e.kind = effects::PersonalEventKind((int(e.kind) + 1) % 5); break;
            case ID_FX_PE_DAY_DEC: e.day = e.day <= 1 ? effects::daysInMonth(yr, e.month) : e.day - 1; break;
            case ID_FX_PE_DAY_INC: e.day = e.day >= effects::daysInMonth(yr, e.month) ? 1 : e.day + 1; break;
            case ID_FX_PE_MON_DEC: e.month = e.month <= 1 ? 12 : e.month - 1; break;
            case ID_FX_PE_MON_INC: e.month = e.month >= 12 ? 1 : e.month + 1; break;
            case ID_FX_PE_YEAR_DEC: e.year = e.year <= 0 ? 0 : (e.year <= todayLocal().year ? 0 : e.year - 1); break;
            case ID_FX_PE_YEAR_INC: e.year = e.year <= 0 ? todayLocal().year : std::min(2200, e.year + 1); break;
            case ID_FX_PE_HOUR_DEC: e.hour = (e.hour + 23) % 24; break;
            case ID_FX_PE_HOUR_INC: e.hour = (e.hour + 1) % 24; break;
            case ID_FX_PE_RENAME: e.label = effects::clampUtf8(toUtf8(label), effects::kMaxPersonalLabelBytes); break;
            case ID_FX_PE_DELETE: ec.personalEvents.erase(ec.personalEvents.begin() + c.extraIndex); return;
            default: break;
            }
            e.day = std::min(e.day, effects::daysInMonth(e.year > 0 ? e.year : 2024, e.month));
        });
        rebuildScene();
        InvalidateRect(hwnd_, nullptr, FALSE);
        return;
    }
    if (c.id >= ID_FX_CAT_BASE && c.id < ID_FX_CAT_BASE + 8) {
        fxCatFilter_ = c.id - ID_FX_CAT_BASE;
        scrollY_ = 0.0;
        rebuildScene();
        InvalidateRect(hwnd_, nullptr, FALSE);
        return;
    }

    switch (c.id) {
    case ID_HOME_OPEN_OVERVIEW:
        if (host_.openOverview) host_.openOverview();
        return;
    case ID_HOME_GOTO_MC:
        selectPage(ui::ControlCenterPage::MissionControl);
        return;
    case ID_HOME_GOTO_TRAFFIC:
        selectPage(ui::ControlCenterPage::TrafficLights);
        return;
    case ID_HOME_GOTO_EFFECTS:
        selectPage(ui::ControlCenterPage::Effects);
        return;
    case ID_HOME_TOGGLE_TRAFFIC:
    case ID_TL_ENABLE:
        if (host_.setTrafficRunning) host_.setTrafficRunning(!c.checked);
        break;
    case ID_HOME_TOGGLE_EFFECTS:
    case ID_FX_MASTER:
        editFx([&](effects::EffectsConfig& ec) { ec.masterEnabled = !ec.masterEnabled; });
        break;
    case ID_FX_CLEAR_DEP:
        if (host_.clearEffectsDeposits) host_.clearEffectsDeposits();
        return;
    case ID_FX_CELEBRATE:
        if (host_.triggerEffectsCelebration) host_.triggerEffectsCelebration();
        return;
    case ID_FX_RETRY_GPU:
        if (host_.retryEffectsGpu) host_.retryEffectsGpu();
        break;
    case ID_FX_RESET:
        if (host_.resetEffectsConfig) host_.resetEffectsConfig();
        break;
    case ID_FX_SUBTAB_CATALOG:
    case ID_FX_SUBTAB_PARAMS:
    case ID_FX_SUBTAB_AUTO:
    case ID_FX_SUBTAB_PERF:
    case ID_FX_SUBTAB_THEMES:
        fxSubTab_ = c.id - ID_FX_SUBTAB_CATALOG;
        scrollY_ = 0.0;
        break;
    case ID_FX_THEME_CARD:
        fxThemeSel_ = c.themeId;
        if (auxClicked) {
            editFx([&](effects::EffectsConfig& ec) {
                const auto* t = effects::themeById(c.themeId);
                if (!t) return;
                const bool on = !effects::themeAutoEnabled(ec, *t);
                auto it = std::find_if(ec.themeAuto.begin(), ec.themeAuto.end(), [&](const auto& o) { return o.themeId == c.themeId; });
                if (on == t->autoByDefault) {
                    if (it != ec.themeAuto.end()) ec.themeAuto.erase(it);  // back to the default: nothing to store
                } else if (it != ec.themeAuto.end()) {
                    it->autoOn = on;
                } else if (ec.themeAuto.size() < effects::kMaxThemeOverrides) {
                    ec.themeAuto.push_back({c.themeId, on});
                }
                if (on) ec.automationEnabled = true;
            });
        } else {
            editFx([&](effects::EffectsConfig& ec) {
                auto& on = ec.manualThemeIds;
                if (const auto it = std::find(on.begin(), on.end(), c.themeId); it != on.end()) {
                    on.erase(it);
                } else {
                    if (on.size() >= effects::kMaxManualThemes) on.erase(on.begin());  // the oldest pick makes room
                    on.push_back(c.themeId);
                    ec.masterEnabled = true;
                }
            });
        }
        break;
    case ID_FX_THEME_CLEAR:
        editFx([](effects::EffectsConfig& ec) { ec.manualThemeIds.clear(); });
        break;
    case ID_FX_THEME_DECORATE:
        if (host_.openDecorate) host_.openDecorate(fxThemeSel_);
        return;
    case ID_FX_MORNING:
        editFx([](effects::EffectsConfig& ec) { ec.morningGreeting = !ec.morningGreeting; });
        break;
    case ID_FX_PE_ADD:
        editFx([&](effects::EffectsConfig& ec) {
            if (ec.personalEvents.size() >= effects::kMaxPersonalEvents) return;
            effects::PersonalEvent e;
            for (int n = 1;; ++n) {  // a free id
                const std::string id = "date-" + std::to_string(n);
                if (std::none_of(ec.personalEvents.begin(), ec.personalEvents.end(), [&](const auto& o) { return o.id == id; })) {
                    e.id = id;
                    break;
                }
            }
            const auto t = todayLocal();
            e.month = t.month;
            e.day = t.day;
            e.hour = 9;
            ec.personalEvents.push_back(e);
        });
        break;
    case ID_FX_CARD:
        fxSelected_ = c.effectId;
        if (auxClicked) {
            fxSubTab_ = 1;
            scrollY_ = 0.0;
        } else {
            editFx([&](effects::EffectsConfig& ec) {
                auto& vec = layerVecFor(ec, c.effectId);
                auto it = std::find_if(vec.begin(), vec.end(), [&](const auto& l) { return l.effectId == c.effectId; });
                if (it != vec.end() && it->enabled) {
                    vec.erase(it);
                } else {
                    auto& layer = ensureEffectLayer(ec, c.effectId);
                    layer.enabled = true;
                    ec.masterEnabled = true;  // auto-enable master when user picks an effect from gallery
                    if (effects::descriptorOf(c.effectId).caps & effects::CapPocProxy) ec.allowPocEffects = true;
                }
            });
        }
        break;
    case ID_FX_PARAM_ENABLE:
        editFx([&](effects::EffectsConfig& ec) {
            auto& vec = layerVecFor(ec, fxSelected_);
            auto it = std::find_if(vec.begin(), vec.end(), [&](const auto& l) { return l.effectId == fxSelected_; });
            if (it != vec.end() && it->enabled) {
                vec.erase(it);
            } else {
                auto& layer = ensureEffectLayer(ec, fxSelected_);
                layer.enabled = true;
                ec.masterEnabled = true;
            }
        });
        break;
    case ID_FX_CHK_COLLISION:
    case ID_FX_CHK_ACCUM:
    case ID_FX_CHK_TASKBAR:
    case ID_FX_CHK_CURSOR:
    case ID_FX_CHK_FLASH:
        editFx([&](effects::EffectsConfig& ec) {
            auto& layer = ensureEffectLayer(ec, fxSelected_);
            if (c.id == ID_FX_CHK_COLLISION) layer.params.collision = !layer.params.collision;
            else if (c.id == ID_FX_CHK_ACCUM) layer.params.accumulation = !layer.params.accumulation;
            else if (c.id == ID_FX_CHK_TASKBAR) layer.params.taskbarAccumulation = !layer.params.taskbarAccumulation;
            else if (c.id == ID_FX_CHK_CURSOR) layer.params.cursorInteraction = !layer.params.cursorInteraction;
            else if (c.id == ID_FX_CHK_FLASH) layer.params.flashOptIn = !layer.params.flashOptIn;
        });
        break;
    case ID_FX_AUTO_ENABLE:
        editFx([](effects::EffectsConfig& ec) { ec.automationEnabled = !ec.automationEnabled; });
        break;
    case ID_FX_AUTO_OVERRIDE:
        editFx([](effects::EffectsConfig& ec) { ec.manualOverride = !ec.manualOverride; });
        break;
    case ID_FX_WEATHER_ENABLE:
        editFx([](effects::EffectsConfig& ec) { ec.weather.enabled = !ec.weather.enabled; });
        break;
    case ID_FX_RULE_TOGGLE:
        editFx([&](effects::EffectsConfig& ec) {
            if (c.extraIndex >= 0 && c.extraIndex < int(ec.rules.size()))
                ec.rules[std::size_t(c.extraIndex)].enabled = !ec.rules[std::size_t(c.extraIndex)].enabled;
        });
        break;
    case ID_FX_QUAL_AUTO:
        editFx([](effects::EffectsConfig& ec) { ec.quality = effects::QualityLevel::Auto; });
        break;
    case ID_FX_QUAL_LOW:
        editFx([](effects::EffectsConfig& ec) { ec.quality = effects::QualityLevel::Low; });
        break;
    case ID_FX_QUAL_BALANCED:
        editFx([](effects::EffectsConfig& ec) { ec.quality = effects::QualityLevel::Balanced; });
        break;
    case ID_FX_QUAL_HIGH:
        editFx([](effects::EffectsConfig& ec) { ec.quality = effects::QualityLevel::High; });
        break;
    case ID_FX_FPS_30:
        editFx([](effects::EffectsConfig& ec) { ec.fpsLimit = 30; });
        break;
    case ID_FX_FPS_60:
        editFx([](effects::EffectsConfig& ec) { ec.fpsLimit = 60; });
        break;
    case ID_FX_FPS_120:
        editFx([](effects::EffectsConfig& ec) { ec.fpsLimit = 120; });
        break;
    case ID_FX_FPS_144:
        editFx([](effects::EffectsConfig& ec) { ec.fpsLimit = 144; });
        break;
    case ID_FX_FPS_180:
        editFx([](effects::EffectsConfig& ec) { ec.fpsLimit = 180; });
        break;
    case ID_FX_FPS_240:
        editFx([](effects::EffectsConfig& ec) { ec.fpsLimit = 240; });
        break;
    case ID_FX_SCOPE_ALL:
        editFx([](effects::EffectsConfig& ec) { ec.monitorScope = effects::MonitorScope::All; });
        break;
    case ID_FX_SCOPE_PRIMARY:
        editFx([](effects::EffectsConfig& ec) { ec.monitorScope = effects::MonitorScope::PrimaryOnly; });
        break;
    case ID_FX_LAYER_OVER:
        editFx([](effects::EffectsConfig& ec) { ec.windowLayering = effects::WindowLayering::OverWindows; });
        break;
    case ID_FX_LAYER_BEHIND:
        editFx([](effects::EffectsConfig& ec) { ec.windowLayering = effects::WindowLayering::BehindWindows; });
        break;
    case ID_FX_LAYER_BEHIND_FOCUSED:
        editFx([](effects::EffectsConfig& ec) { ec.windowLayering = effects::WindowLayering::BehindFocused; });
        break;
    case ID_FX_PAUSE_FS:
        editFx([](effects::EffectsConfig& ec) { ec.pauseOnFullscreen = !ec.pauseOnFullscreen; });
        break;
    case ID_FX_PAUSE_BATT:
        editFx([](effects::EffectsConfig& ec) { ec.pauseOnBatterySaver = !ec.pauseOnBatterySaver; });
        break;
    case ID_FX_REDUCE_MOTION:
        editFx([](effects::EffectsConfig& ec) { ec.respectReduceMotion = !ec.respectReduceMotion; });
        break;
    case ID_FX_QUIET_MODE:
        editFx([](effects::EffectsConfig& ec) { ec.quietMode = !ec.quietMode; });
        break;
    case ID_FX_ALLOW_POC:
        editFx([](effects::EffectsConfig& ec) { ec.allowPocEffects = !ec.allowPocEffects; });
        break;

    case ID_MC_TAKEOVER_WINTAB:
    case ID_MC_WINKEY_ALONE:
    case ID_MC_CAPSLOCK:
    case ID_MC_TOUCHPAD:
    case ID_MC_SWITCHER:
    case ID_MC_SLIDE_KEYS:
    case ID_MC_SEARCH:
    case ID_MC_SEARCH_WINKEY:
    case ID_MC_CARD_TRAFFIC:
    case ID_MC_MOVE_DESKTOPS:
    case ID_MC_SAME_APP_CYCLE:
    case ID_MC_BLUR_ENABLED:
    case ID_MC_FEEL_SNAPPY:
    case ID_MC_FEEL_BALANCED:
    case ID_MC_FEEL_MAC:
    case ID_MC_HC_TL:
    case ID_MC_HC_TR:
    case ID_MC_HC_BL:
    case ID_MC_HC_BR:
    case ID_MC_DIMMER_ENABLE:
    case ID_HOME_TOGGLE_DIMMER:
    case ID_TL_TILING_HOTKEYS:
    case ID_SYS_LANG_EN:
    case ID_SYS_LANG_VI:
        if (host_.config && host_.applyConfig) {
            AnimationConfig cfg = host_.config();
            if (c.id == ID_MC_TAKEOVER_WINTAB) cfg.takeoverWinTab = !cfg.takeoverWinTab;
            else if (c.id == ID_MC_WINKEY_ALONE) {
                cfg.winKeyAlone = !cfg.winKeyAlone;
                if (cfg.winKeyAlone) cfg.searchWithWinKey = false;  // one key, one job
            }
            else if (c.id == ID_MC_CAPSLOCK) cfg.capsLockOverview = !cfg.capsLockOverview;
            else if (c.id == ID_MC_SWITCHER) cfg.appSwitcher = !cfg.appSwitcher;
            else if (c.id == ID_MC_TOUCHPAD) {
                cfg.touchpadGestures = !cfg.touchpadGestures;
                if (cfg.touchpadGestures && Touchpad::windowsUsesGestures())  // both would act on the same swipe
                    ShellExecuteW(nullptr, L"open", L"ms-settings:devices-touchpad", nullptr, nullptr, SW_SHOWNORMAL);
            }
            else if (c.id == ID_MC_SLIDE_KEYS) cfg.slideDesktopKeys = !cfg.slideDesktopKeys;
            else if (c.id == ID_MC_SEARCH) {
                cfg.search = !cfg.search;
                if (!cfg.search) cfg.searchWithWinKey = false;
            } else if (c.id == ID_MC_SEARCH_WINKEY) {
                cfg.searchWithWinKey = !cfg.searchWithWinKey;
                if (cfg.searchWithWinKey) { cfg.search = true; cfg.winKeyAlone = false; }
            }
            else if (c.id == ID_MC_CARD_TRAFFIC) cfg.trafficLights = !cfg.trafficLights;
            else if (c.id == ID_MC_MOVE_DESKTOPS) cfg.moveBetweenDesktops = !cfg.moveBetweenDesktops;
            else if (c.id == ID_MC_SAME_APP_CYCLE) cfg.sameAppCycleHotkey = !cfg.sameAppCycleHotkey;
            else if (c.id == ID_MC_BLUR_ENABLED) cfg.blurEnabled = !cfg.blurEnabled;
            else if (c.id == ID_MC_HC_TL) cfg.hotCornerTopLeft = nextHotCornerAction(cfg.hotCornerTopLeft);
            else if (c.id == ID_MC_HC_TR) cfg.hotCornerTopRight = nextHotCornerAction(cfg.hotCornerTopRight);
            else if (c.id == ID_MC_HC_BL) cfg.hotCornerBottomLeft = nextHotCornerAction(cfg.hotCornerBottomLeft);
            else if (c.id == ID_MC_HC_BR) cfg.hotCornerBottomRight = nextHotCornerAction(cfg.hotCornerBottomRight);
            else if (c.id == ID_MC_DIMMER_ENABLE || c.id == ID_HOME_TOGGLE_DIMMER) cfg.focusDimmerEnabled = !cfg.focusDimmerEnabled;
            else if (c.id == ID_TL_TILING_HOTKEYS) cfg.tilingHotkeys = !cfg.tilingHotkeys;
            else if (c.id == ID_SYS_LANG_EN) cfg.language = "en";
            else if (c.id == ID_SYS_LANG_VI) cfg.language = "vi";
            else {
                const ui::FeelPreset p = c.id == ID_MC_FEEL_SNAPPY ? ui::FeelPreset::Snappy
                                       : c.id == ID_MC_FEEL_MAC ? ui::FeelPreset::MacSmooth
                                                                : ui::FeelPreset::Balanced;
                const auto sp = ui::springsForFeel(p);
                cfg.entranceSpring = sp.entrance;
                cfg.exitSpring = sp.exit;
            }
            host_.applyConfig(cfg);
        }
        break;
    case ID_MC_REC_HOTKEY:
        recordingHotkey_ = (recordingHotkey_ == 1) ? 0 : 1;
        break;
    case ID_MC_REC_APPEXPOSE:
        recordingHotkey_ = (recordingHotkey_ == 2) ? 0 : 2;
        break;
    case ID_SYS_EXPORT_CFG:
        if (host_.config) {
            wchar_t file[MAX_PATH] = L"veloralumina-setup.json";
            OPENFILENAMEW ofn{sizeof ofn};
            ofn.hwndOwner = hwnd_;
            ofn.lpstrFilter = L"JSON Config (*.json)\0*.json\0All files\0*.*\0";
            ofn.lpstrFile = file;
            ofn.nMaxFile = MAX_PATH;
            ofn.lpstrDefExt = L"json";
            ofn.Flags = OFN_OVERWRITEPROMPT | OFN_NOCHANGEDIR;
            if (GetSaveFileNameW(&ofn)) {
                const std::string text = serializeAnimationConfig(host_.config());
                FILE* f = nullptr;
                const bool ok = (_wfopen_s(&f, file, L"wb") == 0 && f && fwrite(text.data(), 1, text.size(), f) == text.size());
                if (f) fclose(f);
                configToastOk_ = ok;
                configToast_ = vi ? (ok ? L"Đã xuất" : L"Xuất thất bại") : (ok ? L"Exported" : L"Export failed");
            }
        }
        break;
    case ID_SYS_IMPORT_CFG:
        if (host_.config && host_.applyConfig) {
            wchar_t file[MAX_PATH] = {};
            OPENFILENAMEW ofn{sizeof ofn};
            ofn.hwndOwner = hwnd_;
            ofn.lpstrFilter = L"JSON Config (*.json)\0*.json\0All files\0*.*\0";
            ofn.lpstrFile = file;
            ofn.nMaxFile = MAX_PATH;
            ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
            if (GetOpenFileNameW(&ofn)) {
                FILE* f = nullptr;
                std::string text;
                if (_wfopen_s(&f, file, L"rb") == 0 && f) {
                    char buf[4096];
                    for (std::size_t n; (n = fread(buf, 1, sizeof buf, f)) > 0 && text.size() < 256 * 1024;)
                        text.append(buf, n);
                    fclose(f);
                }
                AnimationConfig loaded = host_.config();
                const auto errs = loadAnimationConfig(text, loaded);
                if (!text.empty() && errs.empty()) {
                    host_.applyConfig(loaded);
                    configToastOk_ = true;
                    configToast_ = vi ? L"Đã nhập" : L"Imported";
                } else {
                    configToastOk_ = false;
                    configToast_ = vi ? L"JSON không hợp lệ" : L"Invalid JSON";
                }
            }
        }
        break;
    case ID_SYS_CHECK_UPDATE:
        if (host_.updateStatus) {
            const auto upd = host_.updateStatus();
            if (upd.state == UpdateResult::State::UpdateAvailable && host_.openUrl && !upd.releaseUrl.empty()) {
                host_.openUrl(toWide(upd.releaseUrl));
                return;
            }
        }
        if (host_.checkUpdates) host_.checkUpdates();
        break;
    case ID_SYS_OPEN_GITHUB:
        if (host_.openGitHub) host_.openGitHub();
        return;
    case ID_TL_MODE_ALL:
    case ID_TL_MODE_VERIFIED:
    case ID_TL_MODE_LISTED:
        if (host_.trafficUser && host_.trafficChanged) {
            host_.trafficUser().mode = c.id == ID_TL_MODE_ALL ? CoverMode::AllCompatible
                                     : c.id == ID_TL_MODE_VERIFIED ? CoverMode::VerifiedOnly
                                                                   : CoverMode::ListedApps;
            host_.trafficChanged();
        }
        break;
    case ID_TL_SUBTAB_DETECTED:
    case ID_TL_SUBTAB_CUSTOM:
    case ID_TL_SUBTAB_EXCLUDED:
        tlSubTab_ = c.id - ID_TL_SUBTAB_DETECTED;
        scrollY_ = 0.0;
        break;
    case ID_TL_REFRESH:
        break;
    case ID_TL_RESET_RULES:
        if (host_.trafficUser && host_.trafficChanged) {
            host_.trafficUser().apps.clear();
            host_.trafficChanged();
        }
        break;
    case ID_TL_ADD_APP:
        if (host_.trafficUser && host_.trafficChanged) {
            wchar_t file[MAX_PATH] = {};
            OPENFILENAMEW ofn{sizeof ofn};
            ofn.hwndOwner = hwnd_;
            ofn.lpstrFilter = L"Applications (*.exe)\0*.exe\0All files\0*.*\0";
            ofn.lpstrFile = file;
            ofn.nMaxFile = MAX_PATH;
            ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
            if (GetOpenFileNameW(&ofn)) {
                const wchar_t* slash = wcsrchr(file, L'\\');
                std::wstring exe = slash ? (slash + 1) : file;
                for (auto& ch : exe) ch = towlower(ch);
                if (!exe.empty()) {
                    host_.trafficUser().apps[exe].enabled = (tlSubTab_ != 2);
                    host_.trafficChanged();
                }
            }
        }
        break;
    case ID_TL_APP_TOGGLE:
        if (host_.trafficUser && host_.trafficChanged && !c.extraKey.empty()) {
            auto& user = host_.trafficUser();
            const std::vector<AppInfo> detected = host_.trafficDetected ? host_.trafficDetected() : std::vector<AppInfo>{};
            const AppInfo* info = nullptr;
            for (const auto& a : detected)
                if (a.exe == c.extraKey) { info = &a; break; }
            const bool nextOn = !c.checked;
            if (nextOn == trafficCoversByDefault(user.mode, c.extraKey, info)) {
                auto it = user.apps.find(c.extraKey);
                if (it != user.apps.end()) {
                    it->second.enabled.reset();
                    if (!it->second.any()) user.apps.erase(it);
                }
            } else {
                user.apps[c.extraKey].enabled = nextOn;
            }
            host_.trafficChanged();
        }
        break;
    case ID_SYS_AUTOSTART:
        if (host_.setAutostart) host_.setAutostart(!c.checked);
        break;
    case ID_SYS_OPEN_FOLDER:
        if (host_.openConfigFolder) host_.openConfigFolder();
        return;
    case ID_SYS_RESET_MC:
        if (host_.resetConfig) host_.resetConfig();
        break;
    default:
        break;
    }
    rebuildScene();
    InvalidateRect(hwnd_, nullptr, FALSE);
}

void ControlCenterWindow::updateSliderAt(int id, double x) {
    for (const auto& c : controls_) {
        if (c.id != id || c.kind != ControlKind::Slider) continue;
        const double t = ui::sliderValueFromX(c.hitRect, x);
        if (id == ID_MC_SLD_DIM || id == ID_MC_SLD_BLUR || id == ID_MC_SLD_HOVER || id == ID_MC_SLD_DIMMER) {
            if (!host_.config || !host_.applyConfig) return;
            AnimationConfig cfg = host_.config();
            if (id == ID_MC_SLD_DIM) cfg.dimOpacity = std::round(t * 100.0) / 100.0;
            else if (id == ID_MC_SLD_BLUR) {
                cfg.blurIntensity = std::round(t * 100.0) / 100.0;
                if (cfg.blurIntensity > 0.01) cfg.blurEnabled = true;
            } else if (id == ID_MC_SLD_HOVER) {
                cfg.hoverScale = std::round((1.0 + t * 0.12) * 100.0) / 100.0;
            } else if (id == ID_MC_SLD_DIMMER) {
                cfg.focusDimmerOpacity = std::round((0.05 + t * 0.70) * 100.0) / 100.0;
                cfg.focusDimmerEnabled = true;
            }
            host_.applyConfig(cfg);
        } else if (id >= ID_FX_SLD_DENSITY && id <= ID_FX_SLD_CURSTR) {
            if (!host_.effectsConfig || !host_.applyEffectsConfig) return;
            effects::EffectsConfig ec = host_.effectsConfig();
            auto& layer = ensureEffectLayer(ec, fxSelected_);
            auto& p = layer.params;
            if (id == ID_FX_SLD_DENSITY) p.density = std::round(t * 100.0) / 100.0;
            else if (id == ID_FX_SLD_SIZE) p.size = std::round((0.1 + t * 1.9) * 100.0) / 100.0;
            else if (id == ID_FX_SLD_SPEED) p.speed = std::round((0.1 + t * 1.9) * 100.0) / 100.0;
            else if (id == ID_FX_SLD_OPACITY) p.opacity = std::round((0.05 + t * 0.95) * 100.0) / 100.0;
            else if (id == ID_FX_SLD_GLOW) p.glow = std::round(t * 100.0) / 100.0;
            else if (id == ID_FX_SLD_WIND) p.windStrength = std::round(t * 100.0) / 100.0;
            else if (id == ID_FX_SLD_WINDDIR) p.windDirection = std::round((t * 2.0 - 1.0) * 100.0) / 100.0;
            else if (id == ID_FX_SLD_GRAVITY) p.gravity = std::round((t * 2.0) * 100.0) / 100.0;
            else if (id == ID_FX_SLD_DEPTH) p.maxDepthDip = std::round(2.0 + t * 30.0);
            else if (id == ID_FX_SLD_MELT) p.meltRate = std::round(t * 100.0) / 100.0;
            else if (id == ID_FX_SLD_RATIO) p.petalRatio = std::round(t * 100.0) / 100.0;
            else if (id == ID_FX_SLD_CURSTR) p.cursorStrength = std::round((t * 2.0 - 1.0) * 100.0) / 100.0;
            effects::clampParams(p);
            host_.applyEffectsConfig(ec);
        }
        rebuildScene();
        InvalidateRect(hwnd_, nullptr, FALSE);
        return;
    }
}

LRESULT ControlCenterWindow::onMessage(UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_CREATE:
        dpi_ = int(GetDpiForWindow(hwnd_));
        refreshThemeAndBackdrop();
        {
            RECT rc{};
            GetClientRect(hwnd_, &rc);
            width_ = rc.right - rc.left;
            height_ = rc.bottom - rc.top;
        }
        rebuildScene();
        navIndicatorY_.jump(shell_.navItems[std::size_t(page_)].y);
        return 0;

    case WM_GETMINMAXINFO: {
        auto* mmi = reinterpret_cast<MINMAXINFO*>(lp);
        mmi->ptMinTrackSize.x = MulDiv(740, dpi_, 96);
        mmi->ptMinTrackSize.y = MulDiv(500, dpi_, 96);
        return 0;
    }

    case WM_SIZE:
        width_ = LOWORD(lp);
        height_ = HIWORD(lp);
        if (rt_ && width_ > 0 && height_ > 0) rt_->Resize(D2D1::SizeU(UINT32(width_), UINT32(height_)));
        rebuildScene();
        navIndicatorY_.jump(shell_.navItems[std::size_t(page_)].y);
        InvalidateRect(hwnd_, nullptr, FALSE);
        return 0;

    case WM_DPICHANGED: {
        dpi_ = HIWORD(wp);
        fmtBrand_.Reset();
        fmtTitle_.Reset();
        fmtHeading_.Reset();
        fmtBody_.Reset();
        fmtSub_.Reset();
        fmtSubWrap_.Reset();
        fmtBadge_.Reset();
        const auto* r = reinterpret_cast<const RECT*>(lp);
        SetWindowPos(hwnd_, nullptr, r->left, r->top, r->right - r->left, r->bottom - r->top, SWP_NOZORDER | SWP_NOACTIVATE);
        rebuildScene();
        navIndicatorY_.jump(shell_.navItems[std::size_t(page_)].y);
        InvalidateRect(hwnd_, nullptr, FALSE);
        return 0;
    }

    case WM_SETTINGCHANGE:
        refreshThemeAndBackdrop();
        InvalidateRect(hwnd_, nullptr, FALSE);
        return 0;

    case WM_ERASEBKGND:
        return 1;

    case WM_PAINT: {
        PAINTSTRUCT ps;
        BeginPaint(hwnd_, &ps);
        render();
        EndPaint(hwnd_, &ps);
        return 0;
    }

    case frame_pacer::kMsgFrame:
        InvalidateRect(hwnd_, nullptr, FALSE);
        return 0;

    case WM_MOUSEMOVE: {
        if (!trackingMouse_) {
            TRACKMOUSEEVENT tme{sizeof tme, TME_LEAVE, hwnd_, 0};
            TrackMouseEvent(&tme);
            trackingMouse_ = true;
        }
        const double x = double(GET_X_LPARAM(lp));
        const double y = double(GET_Y_LPARAM(lp));
        if (dragSliderId_ != 0) {
            updateSliderAt(dragSliderId_, x);
            return 0;
        }
        const int prevNav = hoverNav_;
        const int prevCtrl = hoverCtrl_;
        const bool prevAux = hoverAux_;
        hoverNav_ = ui::hitSidebarItem(shell_, x, y);
        hoverCtrl_ = -1;
        hoverAux_ = false;
        if (shell_.viewport.contains(x, y)) {
            for (int i = 0; i < int(controls_.size()); ++i) {
                const auto& c = controls_[std::size_t(i)];
                const Rect& hr = (c.kind == ControlKind::Toggle) ? c.rect : c.hitRect;
                if (hr.contains(x, y)) {
                    hoverCtrl_ = i;
                    hoverAux_ = (c.kind == ControlKind::EffectCard || c.kind == ControlKind::ThemeCard) && c.auxHitRect.contains(x, y);
                    break;
                }
            }
        }
        if (hoverNav_ != prevNav || hoverCtrl_ != prevCtrl || hoverAux_ != prevAux) {
            if (hoverCtrl_ != prevCtrl && hoverCtrl_ >= 0 && hoverCtrl_ < int(controls_.size()) &&
                controls_[std::size_t(hoverCtrl_)].kind == ControlKind::EffectCard && !reducedMotion()) {
                hoverAnimStart_ = nowSec();
                scheduleAnim();
            }
            InvalidateRect(hwnd_, nullptr, FALSE);
        }
        return 0;
    }

    case WM_MOUSELEAVE:
        trackingMouse_ = false;
        if (hoverNav_ != -1 || hoverCtrl_ != -1 || hoverAux_) {
            hoverNav_ = -1;
            hoverCtrl_ = -1;
            hoverAux_ = false;
            InvalidateRect(hwnd_, nullptr, FALSE);
        }
        return 0;

    case WM_LBUTTONDOWN: {
        const double x = double(GET_X_LPARAM(lp));
        const double y = double(GET_Y_LPARAM(lp));
        const int nav = ui::hitSidebarItem(shell_, x, y);
        if (nav >= 0) {
            selectPage(ui::ControlCenterPage(nav));
            return 0;
        }
        if (shell_.viewport.contains(x, y)) {
            for (const auto& c : controls_) {
                if (c.kind == ControlKind::Slider && c.hitRect.contains(x, y)) {
                    dragSliderId_ = c.id;
                    SetCapture(hwnd_);
                    updateSliderAt(c.id, x);
                    return 0;
                }
                const Rect& hr = (c.kind == ControlKind::Toggle) ? c.rect : c.hitRect;
                if (hr.contains(x, y)) {
                    const bool aux = (c.kind == ControlKind::EffectCard || c.kind == ControlKind::ThemeCard) && c.auxHitRect.contains(x, y);
                    onClickControl(c, aux);
                    return 0;
                }
            }
        }
        return 0;
    }

    case WM_LBUTTONUP:
        if (dragSliderId_ != 0) {
            dragSliderId_ = 0;
            ReleaseCapture();
            InvalidateRect(hwnd_, nullptr, FALSE);
        }
        return 0;

    case WM_MOUSEWHEEL: {
        const int delta = GET_WHEEL_DELTA_WPARAM(wp);
        const double step = std::round(56.0 * dpiScale());
        const double next = ui::clampScrollOffset(scrollY_ - (double(delta) / 120.0) * step, contentHeight_, shell_.viewport.h);
        if (std::abs(next - scrollY_) > 0.5) {
            scrollY_ = next;
            rebuildScene();
            InvalidateRect(hwnd_, nullptr, FALSE);
        }
        return 0;
    }

    case WM_SYSKEYDOWN:
    case WM_KEYDOWN:
        if (recordingHotkey_ != 0) {
            if (wp == VK_ESCAPE) {
                recordingHotkey_ = 0;
                rebuildScene();
                InvalidateRect(hwnd_, nullptr, FALSE);
                return 0;
            }
            if (wp == VK_BACK && recordingHotkey_ == 1 && host_.config && host_.applyConfig) {
                AnimationConfig cfg = host_.config();
                cfg.hotkey.clear();  // the overview hotkey is optional; Win+Tab stays
                host_.applyConfig(cfg);
                recordingHotkey_ = 0;
                rebuildScene();
                InvalidateRect(hwnd_, nullptr, FALSE);
                return 0;
            }
            // Ignore bare modifier presses until a primary key is pressed
            if (wp == VK_CONTROL || wp == VK_LCONTROL || wp == VK_RCONTROL ||
                wp == VK_SHIFT || wp == VK_LSHIFT || wp == VK_RSHIFT ||
                wp == VK_MENU || wp == VK_LMENU || wp == VK_RMENU ||
                wp == VK_LWIN || wp == VK_RWIN) {
                return 0;
            }
            unsigned mods = 0;
            if (GetKeyState(VK_CONTROL) < 0) mods |= MOD_CONTROL;
            if (GetKeyState(VK_SHIFT) < 0) mods |= MOD_SHIFT;
            if (GetKeyState(VK_MENU) < 0) mods |= MOD_ALT;
            if (GetKeyState(VK_LWIN) < 0 || GetKeyState(VK_RWIN) < 0) mods |= MOD_WIN;
            const std::string formatted = formatHotkey({mods, unsigned(wp)});
            if (!formatted.empty() && host_.config && host_.applyConfig) {
                AnimationConfig cfg = host_.config();
                const std::string& other = (recordingHotkey_ == 1) ? cfg.appExposeHotkey : cfg.hotkey;
                if (formatted != other) {
                    if (recordingHotkey_ == 1) cfg.hotkey = formatted;
                    else cfg.appExposeHotkey = formatted;
                    host_.applyConfig(cfg);
                    recordingHotkey_ = 0;
                    rebuildScene();
                    InvalidateRect(hwnd_, nullptr, FALSE);
                }
            }
            return 0;
        }
        if (wp == VK_ESCAPE) {
            DestroyWindow(hwnd_);
            return 0;
        }
        if (wp >= '1' && wp <= '5') {
            selectPage(ui::ControlCenterPage(wp - '1'));
            return 0;
        }
        return 0;

    case WM_NCDESTROY:
        discardD2D();
        cards_.clear();
        controls_.clear();
        keycaps_.clear();
        banners_.clear();
        hwnd_ = nullptr;
        animating_ = false;
        trackingMouse_ = false;
        dragSliderId_ = 0;
        if (host_.onClosed) host_.onClosed();
        return 0;
    }
    return DefWindowProcW(hwnd_, msg, wp, lp);
}

// ---------- Live effect demo (Parameters tab) ----------

struct ControlCenterWindow::EffectPreview {
    effects::EffectsSimulation sim{0x9E37A11u};
    effects::PerformancePolicy perf;
    effects::EffectAssets assets;
    Microsoft::WRL::ComPtr<ID2D1BitmapRenderTarget> target;
    Microsoft::WRL::ComPtr<ID2D1DeviceContext> dc;
    UINT w = 0, h = 0;
    bool hasEffect = false;
    effects::EffectId id = effects::EffectId::E01_WinterSnow;
    effects::EffectParams params;
    effects::SceneSnapshot snap;
    double start = 0.0, last = 0.0, cycleT = 0.0;
    double offsetX = 0.0, vx = 0.0, ax = 0.0;
    bool wasMinimized = false;
    std::string key;  // the theme shown, if any
};

namespace {

double smooth01(double t) {
    t = std::clamp(t, 0.0, 1.0);
    return t * t * (3.0 - 2.0 * t);
}

// The mock window slides over and back once every 9 s: slowly out, briskly back, so what lies on it rides along
// and then slides; window-motion effects get a move, a refocus and (for the dissolve) a minimize to show.
double demoWindowOffset(double t, double amp) {
    if (t >= 5.0 && t < 6.4) return amp * smooth01((t - 5.0) / 1.4);
    if (t >= 6.4 && t < 6.9) return amp * (1.0 - smooth01((t - 6.4) / 0.5));
    return 0.0;
}

bool isCursorEffect(effects::EffectId id) {
    return id == effects::EffectId::E42_CursorTrail || id == effects::EffectId::E43_ClickRipple ||
           id == effects::EffectId::E44_ParticleAttraction || id == effects::EffectId::E45_CursorSpotlight ||
           id == effects::EffectId::E19_MagicDust;
}

}  // namespace

bool ControlCenterWindow::drawEffectPreview(const PreviewBanner& b, double now) {
    using namespace effects;
    if (!rt_ || IsIconic(hwnd_)) return false;
    const UINT W = UINT(std::max(1.0, std::round(b.artRect.w)));
    const UINT H = UINT(std::max(1.0, std::round(b.artRect.h)));
    if (!preview_) preview_ = std::make_shared<EffectPreview>();
    auto& pv = *preview_;
    if (!pv.target || pv.w != W || pv.h != H) {
        pv.target.Reset();
        pv.dc.Reset();
        if (FAILED(rt_->CreateCompatibleRenderTarget(D2D1::SizeF(float(W), float(H)), D2D1::SizeU(W, H),
                                                     D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED),
                                                     D2D1_COMPATIBLE_RENDER_TARGET_OPTIONS_NONE, &pv.target)) ||
            FAILED(pv.target.As(&pv.dc))) {
            preview_.reset();
            return false;
        }
        if (!pv.assets.ready()) {
            Microsoft::WRL::ComPtr<ID2D1Device> dev;
            pv.dc->GetDevice(&dev);
            if (!dev || !pv.assets.init(dev.Get(), d2dFactory_.Get())) {
                preview_.reset();
                return false;
            }
        }
        pv.w = W;
        pv.h = H;
        pv.hasEffect = false;  // a new size is a new scene
    }

    const float sceneDpi = float(dpiScale() * 0.8);
    const double winW = W * 0.56, winY = H * 0.44;
    const bool restart = !pv.hasEffect || pv.id != b.effectId || pv.key != b.key;
    if (!b.layers.empty()) {
        if (restart) pv.sim.setEffectiveLayers(b.layers, reducedMotion(), true);
    } else if (restart || !(pv.params == b.params)) {
        pv.sim.setEffectiveLayers({EffectLayerConfig{b.effectId, true, b.params}}, reducedMotion(), true);
        pv.params = b.params;
    }
    if (restart) {
        pv.key = b.key;
        pv.sim.clearRuntimeDeposits();
        pv.id = b.effectId;
        pv.hasEffect = true;
        pv.perf.configure(QualityLevel::High, 60, false);
        pv.snap = {};
        pv.snap.revision = 1;
        pv.snap.desktopValid = true;
        pv.snap.desktopToken = 1;
        pv.snap.monitors = {{"PREVIEW", {0, 0, double(W), double(H)}, {0, 0, double(W), double(H)}, sceneDpi, 60, true, true}};
        WindowGeom win;
        win.id = {0x56454C4Fu, 1};
        win.bounds = {W * 0.2, winY, winW, H * 0.62};
        win.dpiScale = sceneDpi;
        win.focused = true;
        pv.snap.windows = {win};
        pv.offsetX = pv.vx = pv.ax = 0.0;
        pv.wasMinimized = false;
        pv.start = pv.last = now;
        pv.cycleT = 0.0;
        // Start from a scene that has been running a while, so what settles on the window is already there (slow
        // snow takes seconds to get down): 10 s, four of its 60 Hz steps per call (the most it takes at once).
        for (int i = 0; i < 150; ++i) pv.sim.update(4.0 / 60.0, pv.snap, {}, pv.perf);
        pv.sim.setBanner(std::string(), -1);
        pv.sim.setBanner(b.bannerText, -1);  // after the warm-up, so the greeting shows now
    }

    // Script one 9 s cycle of window motion.
    const double dt = std::clamp(now - pv.last, 0.0, 0.05);
    pv.last = now;
    const double prevT = pv.cycleT;
    pv.cycleT = std::fmod(now - pv.start, 9.0);
    const bool wrapped = pv.cycleT < prevT;
    auto& win = pv.snap.windows[0];
    const double off = reducedMotion() ? 0.0 : demoWindowOffset(pv.cycleT, W * 0.16);
    const double vx = dt > 0.0 ? (off - pv.offsetX) / dt : 0.0;
    win.ax = dt > 0.0 ? std::clamp((vx - pv.vx) / std::max(dt, 1.0 / 60.0), -15000.0, 15000.0) : 0.0;
    win.ax = pv.ax + (win.ax - pv.ax) * std::min(1.0, dt / 0.06);
    pv.ax = win.ax;
    pv.vx = vx;
    win.vx = vx;
    win.vy = win.ay = 0.0;
    const bool moved = std::abs(off - pv.offsetX) > 1e-6;
    pv.offsetX = off;
    win.bounds.x = W * 0.2 + off;
    const bool focused = !(pv.cycleT > 7.6 && pv.cycleT < 8.0);
    const bool minimized = b.effectId == EffectId::E36_ParticleDissolve && pv.cycleT > 7.2 && pv.cycleT < 8.4;
    if (moved || focused != win.focused || minimized != win.minimized) ++pv.snap.revision;
    win.focused = focused;
    win.minimized = minimized;
    if (b.effectId == EffectId::E41_WorkspaceTransition && wrapped) {
        ++pv.snap.desktopToken;
        ++pv.snap.revision;
    }
    if ((b.effectId == EffectId::E29_NewYear || b.effectId == EffectId::E32_Birthday) && (wrapped || prevT < 1.0) && pv.cycleT >= 1.0)
        pv.sim.triggerCelebrationBurst(b.effectId, &pv.snap);

    // The pointer: the real one over the demo, or for pointer effects a drawn path with a click now and then.
    EphemeralCursorInput cur;
    POINT pt{};
    if (GetCursorPos(&pt) && ScreenToClient(hwnd_, &pt) && b.artRect.contains(double(pt.x), double(pt.y))) {
        cur = {double(pt.x) - b.artRect.x, double(pt.y) - b.artRect.y, true, false, false};
    } else if (isCursorEffect(b.effectId)) {
        const double t = now - pv.start;
        cur = {W * (0.5 + 0.34 * std::sin(t * 1.3)), H * (0.42 + 0.26 * std::sin(t * 2.1 + 0.7)), true, false, false};
        cur.clickedLeft = b.effectId == EffectId::E43_ClickRipple && std::fmod(t, 1.2) < dt;
    }
    pv.sim.update(dt, pv.snap, cur, pv.perf);
    RenderPacket pkt = pv.sim.buildRenderPacket(pv.snap);
    pkt.layering = WindowLayering::OverWindows;

    // Mock desktop: a dusk wallpaper and one window, then the effect on top, as on the real desktop.
    auto* dc = pv.dc.Get();
    pv.target->BeginDraw();
    pv.target->SetTransform(D2D1::Matrix3x2F::Identity());
    {
        Microsoft::WRL::ComPtr<ID2D1GradientStopCollection> stops;
        const D2D1_GRADIENT_STOP gs[] = {{0.0f, D2D1::ColorF(0x1B2440)}, {0.6f, D2D1::ColorF(0x34466B)}, {1.0f, D2D1::ColorF(0x58607E)}};
        Microsoft::WRL::ComPtr<ID2D1LinearGradientBrush> sky;
        if (SUCCEEDED(dc->CreateGradientStopCollection(gs, 3, &stops)) &&
            SUCCEEDED(dc->CreateLinearGradientBrush(D2D1::LinearGradientBrushProperties(D2D1::Point2F(0, 0), D2D1::Point2F(0, float(H))),
                                                    stops.Get(), &sky)))
            dc->FillRectangle(D2D1::RectF(0, 0, float(W), float(H)), sky.Get());
        else
            dc->Clear(D2D1::ColorF(0x2A3656));
    }
    if (!win.minimized) {
        Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> br;
        dc->CreateSolidColorBrush(D2D1::ColorF(0x2B303B), &br);
        const float r = float(8.0 * sceneDpi);
        const auto& wb = win.bounds;
        const D2D1_RECT_F body = D2D1::RectF(float(wb.x), float(wb.y), float(wb.right()), float(wb.bottom()));
        dc->FillRoundedRectangle(D2D1::RoundedRect(body, r, r), br.Get());
        br->SetColor(D2D1::ColorF(0x3A404D));
        const float bar = float(26.0 * sceneDpi);
        dc->FillRectangle(D2D1::RectF(body.left, body.top + bar, body.right, body.top + bar + 1.0f), br.Get());
        const D2D1_COLOR_F dots[] = {D2D1::ColorF(0xFF5F57), D2D1::ColorF(0xFEBC2E), D2D1::ColorF(0x28C840)};
        for (int i = 0; i < 3; ++i) {
            br->SetColor(dots[i]);
            const float cx = body.left + float((14.0 + 18.0 * i) * sceneDpi), cy = body.top + bar * 0.5f;
            dc->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), float(5.0 * sceneDpi), float(5.0 * sceneDpi)), br.Get());
        }
        br->SetColor(D2D1::ColorF(0x4A5160));
        for (int i = 0; i < 4; ++i) {
            const float ly = body.top + bar + float((16.0 + 14.0 * i) * sceneDpi);
            const float lw = float(wb.w) * (i % 2 ? 0.55f : 0.78f);
            dc->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(body.left + float(14 * sceneDpi), ly,
                                                                   body.left + float(14 * sceneDpi) + lw - float(28 * sceneDpi),
                                                                   ly + float(6 * sceneDpi)), 3.f, 3.f), br.Get());
        }
    }
    drawPacketToContext(dc, d2dFactory_.Get(), dwrite_.Get(), pv.assets, pkt, pv.sim.collision(), {0, 0, double(W), double(H)},
                        0, sceneDpi, 1.0f);
    dc->SetTransform(D2D1::Matrix3x2F::Identity());
    if (pv.target->EndDraw() == D2DERR_RECREATE_TARGET) {
        preview_.reset();
        return false;
    }

    Microsoft::WRL::ComPtr<ID2D1Bitmap> bmp;
    Microsoft::WRL::ComPtr<ID2D1BitmapBrush> brush;
    if (SUCCEEDED(pv.target->GetBitmap(&bmp)) && SUCCEEDED(rt_->CreateBitmapBrush(bmp.Get(), &brush))) {
        brush->SetTransform(D2D1::Matrix3x2F::Translation(float(b.artRect.x), float(b.artRect.y)));
        const float r = float(std::round(10.0 * dpiScale()));
        rt_->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(float(b.artRect.x), float(b.artRect.y), float(b.artRect.right()),
                                                                float(b.artRect.bottom())), r, r), brush.Get());
    }
    return true;
}

}  // namespace mc
