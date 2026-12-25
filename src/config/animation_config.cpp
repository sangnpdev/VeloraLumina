#include "config/animation_config.h"

#include <cmath>
#include <initializer_list>

#include "config/json.h"

namespace mc {

namespace {

void checkRange(std::vector<std::string>& errs, const std::string& name, double v, double lo, double hi) {
    if (!std::isfinite(v) || v < lo || v > hi)
        errs.push_back(name + " must be in [" + std::to_string(lo) + ", " + std::to_string(hi) + "], got " + std::to_string(v));
}
void checkSpring(std::vector<std::string>& errs, const std::string& name, const anim::SpringParams& s) {
    checkRange(errs, name + ".stiffness", s.stiffness, 1.0, 5000.0);
    checkRange(errs, name + ".dampingRatio", s.dampingRatio, 0.05, 5.0);
    checkRange(errs, name + ".mass", s.mass, 0.01, 100.0);
    checkRange(errs, name + ".initialVelocity", s.initialVelocity, -100.0, 100.0);
}
void checkEasing(std::vector<std::string>& errs, const std::string& name, const anim::CubicBezier& b) {
    // x control points must stay in [0,1] or the curve is not a function of time.
    checkRange(errs, name + "[0]", b.x1, 0.0, 1.0);
    checkRange(errs, name + "[1]", b.y1, -2.0, 3.0);
    checkRange(errs, name + "[2]", b.x2, 0.0, 1.0);
    checkRange(errs, name + "[3]", b.y2, -2.0, 3.0);
}

// Reads one JSON object into config fields, collecting errors with the full key path.
class Reader {
public:
    explicit Reader(std::vector<std::string>& errs) : errs_(errs) {}

    // Checks `v` is an object and only has keys from `allowed`.
    bool object(const json::Value* v, const std::string& path, std::initializer_list<const char*> allowed) {
        if (!v) return false;
        if (v->type != json::Value::Type::Object) { errs_.push_back(path + " must be an object"); return false; }
        for (auto& [k, _] : v->object) {
            bool ok = false;
            for (const char* a : allowed) ok = ok || k == a;
            if (!ok) errs_.push_back("unknown key " + join(path, k));
        }
        return true;
    }
    void number(const json::Value& obj, const std::string& path, const char* key, double& out) {
        if (const json::Value* v = obj.find(key)) {
            if (v->type == json::Value::Type::Number) out = v->number;
            else errs_.push_back(join(path, key) + " must be a number");
        }
    }
    void boolean(const json::Value& obj, const std::string& path, const char* key, bool& out) {
        if (const json::Value* v = obj.find(key)) {
            if (v->type == json::Value::Type::Bool) out = v->boolean;
            else errs_.push_back(join(path, key) + " must be true or false");
        }
    }
    void text(const json::Value& obj, const std::string& path, const char* key, std::string& out) {
        if (const json::Value* v = obj.find(key)) {
            if (v->type == json::Value::Type::String) out = v->string;
            else errs_.push_back(join(path, key) + " must be a string");
        }
    }
    void textList(const json::Value& obj, const std::string& path, const char* key, std::vector<std::string>& out) {
        const json::Value* v = obj.find(key);
        if (!v) return;
        if (v->type != json::Value::Type::Array) { errs_.push_back(join(path, key) + " must be an array of strings"); return; }
        std::vector<std::string> items;
        for (const auto& e : v->array) {
            if (e.type != json::Value::Type::String || e.string.empty()) { errs_.push_back(join(path, key) + " must contain only non-empty strings"); return; }
            items.push_back(e.string);
        }
        out = std::move(items);
    }
    void spring(const json::Value& obj, const std::string& path, const char* key, anim::SpringParams& out) {
        const json::Value* v = obj.find(key);
        const std::string p = join(path, key);
        if (!object(v, p, {"stiffness", "dampingRatio", "mass", "initialVelocity"})) return;
        number(*v, p, "stiffness", out.stiffness);
        number(*v, p, "dampingRatio", out.dampingRatio);
        number(*v, p, "mass", out.mass);
        number(*v, p, "initialVelocity", out.initialVelocity);
    }
    // A preset name or [x1, y1, x2, y2].
    void easing(const json::Value& obj, const std::string& path, const char* key, anim::CubicBezier& out) {
        const json::Value* v = obj.find(key);
        if (!v) return;
        const std::string p = join(path, key);
        if (v->type == json::Value::Type::String) {
            static const std::pair<const char*, anim::CubicBezier> presets[] = {
                {"linear", anim::easing::linear}, {"easeIn", anim::easing::easeIn}, {"easeOut", anim::easing::easeOut},
                {"easeInOut", anim::easing::easeInOut}, {"emphasized", anim::easing::emphasized}};
            for (auto& [name, bez] : presets)
                if (v->string == name) { out = bez; return; }
            errs_.push_back(p + ": unknown easing \"" + v->string + "\" (linear, easeIn, easeOut, easeInOut, emphasized, or [x1,y1,x2,y2])");
            return;
        }
        if (v->type == json::Value::Type::Array && v->array.size() == 4) {
            double c[4];
            for (int i = 0; i < 4; ++i) {
                if (v->array[i].type != json::Value::Type::Number) { errs_.push_back(p + " must contain 4 numbers"); return; }
                c[i] = v->array[i].number;
            }
            out = {c[0], c[1], c[2], c[3]};
            return;
        }
        errs_.push_back(p + " must be an easing name or [x1, y1, x2, y2]");
    }

private:
    static std::string join(const std::string& path, const std::string& key) { return path.empty() ? key : path + "." + key; }
    std::vector<std::string>& errs_;
};

}  // namespace

bool parseHotkey(std::string_view text, Hotkey& out) {
    // Virtual-key codes from WinUser.h, duplicated so this module stays free of <windows.h>.
    constexpr unsigned kAlt = 1, kCtrl = 2, kShift = 4, kWin = 8;
    constexpr unsigned kSpace = 0x20, kLeft = 0x25, kUp = 0x26, kRight = 0x27, kDown = 0x28, kF1 = 0x70, kPause = 0x13;
    Hotkey h;
    bool haveKey = false;
    while (!text.empty()) {
        const size_t plus = text.find('+');
        std::string part(text.substr(0, plus));
        text = plus == std::string_view::npos ? std::string_view{} : text.substr(plus + 1);
        if (plus != std::string_view::npos && text.empty()) return false;  // trailing '+'
        for (char& ch : part) ch = char(ch >= 'a' && ch <= 'z' ? ch - 32 : ch);
        unsigned mod = 0, vk = 0;
        if (part == "CTRL" || part == "CONTROL") mod = kCtrl;
        else if (part == "ALT") mod = kAlt;
        else if (part == "SHIFT") mod = kShift;
        else if (part == "WIN") mod = kWin;
        else if (part == "SPACE") vk = kSpace;
        else if (part == "LEFT") vk = kLeft;
        else if (part == "UP") vk = kUp;
        else if (part == "RIGHT") vk = kRight;
        else if (part == "DOWN") vk = kDown;
        else if (part == "PAUSE") vk = kPause;
        else if (part.size() == 1 && ((part[0] >= 'A' && part[0] <= 'Z') || (part[0] >= '0' && part[0] <= '9'))) vk = unsigned(part[0]);
        else if (part.size() >= 2 && part.size() <= 3 && part[0] == 'F' && part[1] >= '1' && part[1] <= '9' &&
                 (part.size() == 2 || (part[2] >= '0' && part[2] <= '9'))) {
            const int n = std::stoi(part.substr(1));
            if (n < 1 || n > 24) return false;
            vk = kF1 + unsigned(n - 1);
        } else return false;
        if (mod) {
            if (h.mods & mod) return false;  // repeated modifier
            h.mods |= mod;
        } else {
            if (haveKey) return false;  // two keys
            h.vk = vk;
            haveKey = true;
        }
    }
    if (!haveKey || (h.mods == 0 && h.vk != kPause)) return false;  // no other key may be taken from every app
    out = h;
    return true;
}

std::string formatHotkey(const Hotkey& hk) {
    constexpr unsigned kAlt = 1, kCtrl = 2, kShift = 4, kWin = 8;
    constexpr unsigned kSpace = 0x20, kLeft = 0x25, kUp = 0x26, kRight = 0x27, kDown = 0x28, kF1 = 0x70, kPause = 0x13;
    if (hk.mods == 0 && hk.vk != kPause) return {};
    std::string key;
    if (hk.vk == kSpace) key = "Space";
    else if (hk.vk == kLeft) key = "Left";
    else if (hk.vk == kUp) key = "Up";
    else if (hk.vk == kRight) key = "Right";
    else if (hk.vk == kDown) key = "Down";
    else if (hk.vk == kPause) key = "Pause";
    else if ((hk.vk >= 'A' && hk.vk <= 'Z') || (hk.vk >= '0' && hk.vk <= '9')) key.push_back(char(hk.vk));
    else if (hk.vk >= kF1 && hk.vk < kF1 + 24) key = "F" + std::to_string(hk.vk - kF1 + 1);
    else return {};

    std::string out;
    if (hk.mods & kCtrl) out += "Ctrl+";
    if (hk.mods & kShift) out += "Shift+";
    if (hk.mods & kAlt) out += "Alt+";
    if (hk.mods & kWin) out += "Win+";
    out += key;
    return out;
}

bool isValidHotCornerAction(std::string_view action) {
    return action == "off" || action == "overview" || action == "appExpose" || action == "showDesktop";
}

std::vector<std::string> validate(const AnimationConfig& c) {
    std::vector<std::string> errs;
    checkSpring(errs, "entrance.spring", c.entranceSpring);
    checkRange(errs, "entrance.staggerStep", c.staggerStep, 0.0, 0.2);
    checkRange(errs, "entrance.staggerMax", c.staggerMax, 0.0, 1.0);
    checkRange(errs, "entrance.minimizedStartScale", c.minimizedStartScale, 0.1, 1.0);
    checkSpring(errs, "exit.spring", c.exitSpring);
    checkRange(errs, "dim.opacity", c.dimOpacity, 0.0, 1.0);
    checkRange(errs, "dim.inDuration", c.dimInDuration, 0.0, 2.0);
    checkRange(errs, "dim.outDuration", c.dimOutDuration, 0.0, 2.0);
    checkEasing(errs, "dim.inEasing", c.dimInEasing);
    checkEasing(errs, "dim.outEasing", c.dimOutEasing);
    checkRange(errs, "hover.scale", c.hoverScale, 0.5, 2.0);
    checkSpring(errs, "hover.spring", c.hoverSpring);
    checkRange(errs, "trafficLights.diameter", c.trafficDiameter, 6.0, 24.0);
    checkRange(errs, "trafficLights.spacing", c.trafficSpacing, 8.0, 40.0);
    if (c.trafficSpacing < c.trafficDiameter + 2) errs.push_back("trafficLights.spacing must exceed the diameter");
    checkRange(errs, "desktopTransition.duration", c.desktopDuration, 0.0, 3.0);
    checkEasing(errs, "desktopTransition.easing", c.desktopEasing);
    checkRange(errs, "desktopTransition.parallax", c.desktopParallax, 0.0, 1.0);
    checkRange(errs, "gesture.rubberBand", c.gestureRubberBand, 0.0, 1.0);
    checkRange(errs, "gesture.projection", c.gestureProjection, 0.0, 1.0);
    checkSpring(errs, "gesture.spring", c.gestureSpring);
    checkRange(errs, "blur.intensity", c.blurIntensity, 0.0, 1.0);
    if (c.language != "en" && c.language != "vi") errs.push_back("ui.language must be \"en\" or \"vi\"");
    if (!isValidHotCornerAction(c.hotCornerTopLeft)) errs.push_back("hotCorners.topLeft must be off, overview, appExpose, or showDesktop");
    if (!isValidHotCornerAction(c.hotCornerTopRight)) errs.push_back("hotCorners.topRight must be off, overview, appExpose, or showDesktop");
    if (!isValidHotCornerAction(c.hotCornerBottomLeft)) errs.push_back("hotCorners.bottomLeft must be off, overview, appExpose, or showDesktop");
    if (!isValidHotCornerAction(c.hotCornerBottomRight)) errs.push_back("hotCorners.bottomRight must be off, overview, appExpose, or showDesktop");
    checkRange(errs, "focusDimmer.opacity", c.focusDimmerOpacity, 0.05, 0.75);
    return errs;
}

std::vector<std::string> loadAnimationConfig(std::string_view jsonText, AnimationConfig& out) {
    auto parsed = json::parse(jsonText);
    if (!parsed.value) return {"config is not valid JSON: " + parsed.error};

    std::vector<std::string> errs;
    AnimationConfig c = out;
    Reader r(errs);
    const json::Value& root = *parsed.value;
    if (!r.object(&root, "", {"$schemaVersion", "entrance", "exit", "dim", "hover", "trafficLights", "globalTrafficLights", "desktopTransition", "gesture", "blur", "integration", "ui", "hotCorners", "focusDimmer"}))
        return errs;
    if (const json::Value* ver = root.find("$schemaVersion"); ver && !(ver->type == json::Value::Type::Number && ver->number == 1.0))
        errs.push_back("$schemaVersion must be 1");

    if (auto* v = root.find("entrance"); r.object(v, "entrance", {"spring", "staggerStep", "staggerMax", "minimizedStartScale"})) {
        r.spring(*v, "entrance", "spring", c.entranceSpring);
        r.number(*v, "entrance", "staggerStep", c.staggerStep);
        r.number(*v, "entrance", "staggerMax", c.staggerMax);
        r.number(*v, "entrance", "minimizedStartScale", c.minimizedStartScale);
    }
    if (auto* v = root.find("exit"); r.object(v, "exit", {"spring"})) r.spring(*v, "exit", "spring", c.exitSpring);
    if (auto* v = root.find("dim"); r.object(v, "dim", {"opacity", "inDuration", "outDuration", "inEasing", "outEasing"})) {
        r.number(*v, "dim", "opacity", c.dimOpacity);
        r.number(*v, "dim", "inDuration", c.dimInDuration);
        r.number(*v, "dim", "outDuration", c.dimOutDuration);
        r.easing(*v, "dim", "inEasing", c.dimInEasing);
        r.easing(*v, "dim", "outEasing", c.dimOutEasing);
    }
    if (auto* v = root.find("hover"); r.object(v, "hover", {"scale", "spring"})) {
        r.number(*v, "hover", "scale", c.hoverScale);
        r.spring(*v, "hover", "spring", c.hoverSpring);
    }
    if (auto* v = root.find("trafficLights"); r.object(v, "trafficLights", {"enabled", "diameter", "spacing"})) {
        r.boolean(*v, "trafficLights", "enabled", c.trafficLights);
        r.number(*v, "trafficLights", "diameter", c.trafficDiameter);
        r.number(*v, "trafficLights", "spacing", c.trafficSpacing);
    }
    if (auto* g = root.find("globalTrafficLights"); r.object(g, "globalTrafficLights", {"experimentalOverlay"})) {
        if (auto* v = g->find("experimentalOverlay"); r.object(v, "globalTrafficLights.experimentalOverlay", {"enabled", "titleContains", "extraApps", "excludeApps", "mode", "apps", "windows", "animations", "side"})) {
            r.boolean(*v, "globalTrafficLights.experimentalOverlay", "enabled", c.edgePocEnabled);
            r.text(*v, "globalTrafficLights.experimentalOverlay", "titleContains", c.edgePocTitle);
            r.textList(*v, "globalTrafficLights.experimentalOverlay", "extraApps", c.edgePocExtraApps);
            r.textList(*v, "globalTrafficLights.experimentalOverlay", "excludeApps", c.edgePocExcludeApps);
            json::Value reg;  // only the registry keys go to the registry parser
            reg.type = json::Value::Type::Object;
            for (auto& [k, val] : v->object)
                if (k == "mode" || k == "apps" || k == "windows" || k == "animations" || k == "side") reg.object.emplace_back(k, val);
            parseRegistry(reg, "globalTrafficLights.experimentalOverlay", c.edgePocRegistry, errs);
        }
    }
    if (auto* v = root.find("desktopTransition"); r.object(v, "desktopTransition", {"duration", "easing", "parallax"})) {
        r.number(*v, "desktopTransition", "duration", c.desktopDuration);
        r.easing(*v, "desktopTransition", "easing", c.desktopEasing);
        r.number(*v, "desktopTransition", "parallax", c.desktopParallax);
    }
    if (auto* v = root.find("gesture"); r.object(v, "gesture", {"rubberBand", "projection", "spring"})) {
        r.number(*v, "gesture", "rubberBand", c.gestureRubberBand);
        r.number(*v, "gesture", "projection", c.gestureProjection);
        r.spring(*v, "gesture", "spring", c.gestureSpring);
    }
    if (auto* v = root.find("blur"); r.object(v, "blur", {"enabled", "intensity"})) {
        r.boolean(*v, "blur", "enabled", c.blurEnabled);
        r.number(*v, "blur", "intensity", c.blurIntensity);
    }
    if (auto* v = root.find("integration"); r.object(v, "integration", {"takeoverWinTab", "winKeyAlone", "slideDesktopKeys", "search", "searchWithWinKey", "capsLockOverview", "appSwitcher", "touchpadGestures", "moveBetweenDesktops", "compositionThumbnails", "hotkey", "appExposeHotkey", "tilingHotkeys", "sameAppCycleHotkey"})) {
        r.boolean(*v, "integration", "takeoverWinTab", c.takeoverWinTab);
        r.boolean(*v, "integration", "winKeyAlone", c.winKeyAlone);
        r.boolean(*v, "integration", "slideDesktopKeys", c.slideDesktopKeys);
        r.boolean(*v, "integration", "search", c.search);
        r.boolean(*v, "integration", "searchWithWinKey", c.searchWithWinKey);
        r.boolean(*v, "integration", "capsLockOverview", c.capsLockOverview);
        r.boolean(*v, "integration", "appSwitcher", c.appSwitcher);
        r.boolean(*v, "integration", "touchpadGestures", c.touchpadGestures);
        r.boolean(*v, "integration", "moveBetweenDesktops", c.moveBetweenDesktops);
        r.boolean(*v, "integration", "compositionThumbnails", c.compositionThumbnails);
        r.boolean(*v, "integration", "tilingHotkeys", c.tilingHotkeys);
        r.boolean(*v, "integration", "sameAppCycleHotkey", c.sameAppCycleHotkey);
        r.text(*v, "integration", "hotkey", c.hotkey);
        r.text(*v, "integration", "appExposeHotkey", c.appExposeHotkey);
        if (Hotkey hk; !c.hotkey.empty() && !parseHotkey(c.hotkey, hk))
            errs.push_back("integration.hotkey \"" + c.hotkey + "\" is not a valid chord (example: \"Ctrl+Alt+Space\")");
        if (Hotkey hk; !parseHotkey(c.appExposeHotkey, hk))
            errs.push_back("integration.appExposeHotkey \"" + c.appExposeHotkey + "\" is not a valid chord (example: \"Ctrl+Shift+Alt+Down\")");
        if (c.appExposeHotkey == c.hotkey) errs.push_back("integration.appExposeHotkey must differ from integration.hotkey");
    }
    if (auto* v = root.find("ui"); r.object(v, "ui", {"language"})) {
        r.text(*v, "ui", "language", c.language);
    }
    if (auto* v = root.find("hotCorners"); r.object(v, "hotCorners", {"topLeft", "topRight", "bottomLeft", "bottomRight"})) {
        r.text(*v, "hotCorners", "topLeft", c.hotCornerTopLeft);
        r.text(*v, "hotCorners", "topRight", c.hotCornerTopRight);
        r.text(*v, "hotCorners", "bottomLeft", c.hotCornerBottomLeft);
        r.text(*v, "hotCorners", "bottomRight", c.hotCornerBottomRight);
    }
    if (auto* v = root.find("focusDimmer"); r.object(v, "focusDimmer", {"enabled", "opacity"})) {
        r.boolean(*v, "focusDimmer", "enabled", c.focusDimmerEnabled);
        r.number(*v, "focusDimmer", "opacity", c.focusDimmerOpacity);
    }

    if (errs.empty()) errs = validate(c);
    if (errs.empty()) out = c;
    return errs;
}

namespace {

std::string jsonEscape(std::string_view s) {
    std::string out;
    out.reserve(s.size() + 2);
    out.push_back('"');
    for (unsigned char ch : s) {
        switch (ch) {
        case '"': out += "\\\""; break;
        case '\\': out += "\\\\"; break;
        case '\b': out += "\\b"; break;
        case '\f': out += "\\f"; break;
        case '\n': out += "\\n"; break;
        case '\r': out += "\\r"; break;
        case '\t': out += "\\t"; break;
        default:
            if (ch < 0x20) {
                char buf[8];
                std::snprintf(buf, sizeof buf, "\\u%04x", ch);
                out += buf;
            } else {
                out.push_back(char(ch));
            }
            break;
        }
    }
    out.push_back('"');
    return out;
}

std::string fmtNum(double v) {
    if (!std::isfinite(v)) return "0";
    if (std::abs(v - std::round(v)) < 1e-6) return std::to_string(static_cast<long long>(std::llround(v)));
    char buf[48];
    std::snprintf(buf, sizeof buf, "%.4f", v);
    std::string s(buf);
    while (s.size() > 1 && s.back() == '0') s.pop_back();
    if (!s.empty() && s.back() == '.') s.pop_back();
    return s;
}

std::string fmtSpring(const anim::SpringParams& s) {
    return "{ \"stiffness\": " + fmtNum(s.stiffness) + ", \"dampingRatio\": " + fmtNum(s.dampingRatio) +
           ", \"mass\": " + fmtNum(s.mass) + ", \"initialVelocity\": " + fmtNum(s.initialVelocity) + " }";
}

std::string fmtEasing(const anim::CubicBezier& b) {
    return "[" + fmtNum(b.x1) + ", " + fmtNum(b.y1) + ", " + fmtNum(b.x2) + ", " + fmtNum(b.y2) + "]";
}

std::string fmtStrList(const std::vector<std::string>& v) {
    std::string out = "[";
    for (std::size_t i = 0; i < v.size(); ++i) {
        if (i) out += ", ";
        out += jsonEscape(v[i]);
    }
    out.push_back(']');
    return out;
}

}  // namespace

std::string serializeAnimationConfig(const AnimationConfig& c) {
    std::string s;
    s.reserve(1400);
    s += "{\n";
    s += "  \"$schemaVersion\": 1,\n";
    s += "  \"entrance\": {\n";
    s += "    \"spring\": " + fmtSpring(c.entranceSpring) + ",\n";
    s += "    \"staggerStep\": " + fmtNum(c.staggerStep) + ",\n";
    s += "    \"staggerMax\": " + fmtNum(c.staggerMax) + ",\n";
    s += "    \"minimizedStartScale\": " + fmtNum(c.minimizedStartScale) + "\n";
    s += "  },\n";
    s += "  \"exit\": {\n";
    s += "    \"spring\": " + fmtSpring(c.exitSpring) + "\n";
    s += "  },\n";
    s += "  \"dim\": {\n";
    s += "    \"opacity\": " + fmtNum(c.dimOpacity) + ",\n";
    s += "    \"inDuration\": " + fmtNum(c.dimInDuration) + ",\n";
    s += "    \"outDuration\": " + fmtNum(c.dimOutDuration) + ",\n";
    s += "    \"inEasing\": " + fmtEasing(c.dimInEasing) + ",\n";
    s += "    \"outEasing\": " + fmtEasing(c.dimOutEasing) + "\n";
    s += "  },\n";
    s += "  \"hover\": {\n";
    s += "    \"scale\": " + fmtNum(c.hoverScale) + ",\n";
    s += "    \"spring\": " + fmtSpring(c.hoverSpring) + "\n";
    s += "  },\n";
    s += "  \"trafficLights\": {\n";
    s += "    \"enabled\": " + std::string(c.trafficLights ? "true" : "false") + ",\n";
    s += "    \"diameter\": " + fmtNum(c.trafficDiameter) + ",\n";
    s += "    \"spacing\": " + fmtNum(c.trafficSpacing) + "\n";
    s += "  },\n";
    s += "  \"globalTrafficLights\": {\n";
    s += "    \"experimentalOverlay\": {\n";
    s += "      \"enabled\": " + std::string(c.edgePocEnabled ? "true" : "false") + ",\n";
    s += "      \"titleContains\": " + jsonEscape(c.edgePocTitle) + ",\n";
    s += "      \"extraApps\": " + fmtStrList(c.edgePocExtraApps) + ",\n";
    s += "      \"excludeApps\": " + fmtStrList(c.edgePocExcludeApps) + "\n";
    s += "    }\n";
    s += "  },\n";
    s += "  \"desktopTransition\": {\n";
    s += "    \"duration\": " + fmtNum(c.desktopDuration) + ",\n";
    s += "    \"easing\": " + fmtEasing(c.desktopEasing) + ",\n";
    s += "    \"parallax\": " + fmtNum(c.desktopParallax) + "\n";
    s += "  },\n";
    s += "  \"gesture\": {\n";
    s += "    \"rubberBand\": " + fmtNum(c.gestureRubberBand) + ",\n";
    s += "    \"projection\": " + fmtNum(c.gestureProjection) + ",\n";
    s += "    \"spring\": " + fmtSpring(c.gestureSpring) + "\n";
    s += "  },\n";
    s += "  \"blur\": {\n";
    s += "    \"enabled\": " + std::string(c.blurEnabled ? "true" : "false") + ",\n";
    s += "    \"intensity\": " + fmtNum(c.blurIntensity) + "\n";
    s += "  },\n";
    s += "  \"integration\": {\n";
    s += "    \"takeoverWinTab\": " + std::string(c.takeoverWinTab ? "true" : "false") + ",\n";
    s += "    \"winKeyAlone\": " + std::string(c.winKeyAlone ? "true" : "false") + ",\n";
    s += "    \"slideDesktopKeys\": " + std::string(c.slideDesktopKeys ? "true" : "false") + ",\n";
    s += "    \"search\": " + std::string(c.search ? "true" : "false") + ",\n";
    s += "    \"searchWithWinKey\": " + std::string(c.searchWithWinKey ? "true" : "false") + ",\n";
    s += "    \"capsLockOverview\": " + std::string(c.capsLockOverview ? "true" : "false") + ",\n";
    s += "    \"appSwitcher\": " + std::string(c.appSwitcher ? "true" : "false") + ",\n";
    s += "    \"touchpadGestures\": " + std::string(c.touchpadGestures ? "true" : "false") + ",\n";
    s += "    \"moveBetweenDesktops\": " + std::string(c.moveBetweenDesktops ? "true" : "false") + ",\n";
    s += "    \"compositionThumbnails\": " + std::string(c.compositionThumbnails ? "true" : "false") + ",\n";
    s += "    \"tilingHotkeys\": " + std::string(c.tilingHotkeys ? "true" : "false") + ",\n";
    s += "    \"sameAppCycleHotkey\": " + std::string(c.sameAppCycleHotkey ? "true" : "false") + ",\n";
    s += "    \"hotkey\": " + jsonEscape(c.hotkey) + ",\n";
    s += "    \"appExposeHotkey\": " + jsonEscape(c.appExposeHotkey) + "\n";
    s += "  },\n";
    s += "  \"ui\": {\n";
    s += "    \"language\": " + jsonEscape(c.language) + "\n";
    s += "  },\n";
    s += "  \"hotCorners\": {\n";
    s += "    \"topLeft\": " + jsonEscape(c.hotCornerTopLeft) + ",\n";
    s += "    \"topRight\": " + jsonEscape(c.hotCornerTopRight) + ",\n";
    s += "    \"bottomLeft\": " + jsonEscape(c.hotCornerBottomLeft) + ",\n";
    s += "    \"bottomRight\": " + jsonEscape(c.hotCornerBottomRight) + "\n";
    s += "  },\n";
    s += "  \"focusDimmer\": {\n";
    s += "    \"enabled\": " + std::string(c.focusDimmerEnabled ? "true" : "false") + ",\n";
    s += "    \"opacity\": " + fmtNum(c.focusDimmerOpacity) + "\n";
    s += "  }\n";
    s += "}\n";
    return s;
}

}  // namespace mc
