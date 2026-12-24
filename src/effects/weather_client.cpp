#include "effects/weather_client.h"

#include <windows.h>
#include <winhttp.h>

#include <algorithm>
#include <cmath>
#include <cstdio>

#include "config/json.h"

namespace mc::effects {

WeatherCondition wmoToCondition(int code) {
    if (code == 0 || code == 1) return WeatherCondition::Clear;
    if (code == 2 || code == 3 || code == 45 || code == 48) return WeatherCondition::Cloudy;
    if ((code >= 51 && code <= 67) || (code >= 80 && code <= 82)) return WeatherCondition::Rain;
    if ((code >= 71 && code <= 77) || (code == 85 || code == 86)) return WeatherCondition::Snow;
    if (code >= 95) return WeatherCondition::Storm;
    return WeatherCondition::Unknown;
}

namespace {

const char* condLabel(WeatherCondition c) {
    switch (c) {
    case WeatherCondition::Clear: return "Clear";
    case WeatherCondition::Cloudy: return "Cloudy";
    case WeatherCondition::Rain: return "Rain";
    case WeatherCondition::Snow: return "Snow";
    case WeatherCondition::Storm: return "Storm";
    case WeatherCondition::Unknown: return "Unknown";
    }
    return "Unknown";
}

}  // namespace

bool httpsGet(const wchar_t* host, const wchar_t* path, std::string& bodyOut) {
    HINTERNET ses = WinHttpOpen(L"VeloraEffects/1.0", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!ses) return false;
    WinHttpSetTimeouts(ses, 3000, 3000, 3000, 4000);
    HINTERNET conn = WinHttpConnect(ses, host, INTERNET_DEFAULT_HTTPS_PORT, 0);
    HINTERNET req = conn ? WinHttpOpenRequest(conn, L"GET", path, nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE) : nullptr;
    bool ok = false;
    if (req && WinHttpSendRequest(req, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) && WinHttpReceiveResponse(req, nullptr)) {
        DWORD status = 0, sz = sizeof status;
        if (WinHttpQueryHeaders(req, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX, &status, &sz, WINHTTP_NO_HEADER_INDEX) && status == 200) {
            bodyOut.clear();
            char buf[4096];
            DWORD avail = 0;
            while (WinHttpQueryDataAvailable(req, &avail) && avail > 0 && bodyOut.size() < 64 * 1024) {
                DWORD read = 0;
                const DWORD want = avail < sizeof buf ? avail : DWORD(sizeof buf);
                if (!WinHttpReadData(req, buf, want, &read) || read == 0) break;
                bodyOut.append(buf, read);
            }
            ok = !bodyOut.empty();
        }
    }
    if (req) WinHttpCloseHandle(req);
    if (conn) WinHttpCloseHandle(conn);
    WinHttpCloseHandle(ses);
    return ok;
}

void WeatherClient::configure(const WeatherConfig& cfg) {
    std::lock_guard l(mutex_);
    const bool changed = !(cfg == cfg_);
    cfg_ = cfg;
    if (!cfg_.enabled) {
        state_ = {};
        state_.summary = "Weather disabled (offline)";
    } else if (changed) {
        state_.lastFetchMonotonic = -1e9;  // Refresh on next poll
    }
}

void WeatherClient::stop() {
    cancelled_ = true;
    if (worker_.joinable()) worker_.join();
    cancelled_ = false;
}

WeatherStatus WeatherClient::status(double monotonicNowSec) {
    WeatherConfig cfgCopy;
    WeatherStatus st;
    bool needFetch = false;
    {
        std::lock_guard l(mutex_);
        cfgCopy = cfg_;
        st = state_;
        if (!cfg_.enabled) return st;  // Zero network traffic when disabled (M-18, T20)
        const double ttl = double(std::clamp(cfg_.refreshMinutes, 15, 180)) * 60.0;
        if ((monotonicNowSec - state_.lastFetchMonotonic) > ttl * 2.0) state_.fresh = false;
        if (!fetching_ && (monotonicNowSec - state_.lastFetchMonotonic) >= ttl) needFetch = true;
        st = state_;
    }
    if (needFetch) {
        if (worker_.joinable()) worker_.join();
        fetching_ = true;
        worker_ = std::thread([this, cfgCopy, monotonicNowSec] { fetchAsync(cfgCopy, monotonicNowSec); });
    }
    return st;
}

void WeatherClient::fetchAsync(WeatherConfig cfg, double nowSec) {
    double lat = cfg.latitude, lon = cfg.longitude;
    // Default coarse fallback if user provided city name without lat/lon: geocode once via Open-Meteo geocoding.
    if (std::abs(lat) < 1e-4 && std::abs(lon) < 1e-4 && !cfg.city.empty() && !cancelled_) {
        std::wstring q = L"/v1/search?count=1&format=json&name=";
        for (char ch : cfg.city) {
            if ((ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9')) q.push_back(wchar_t(ch));
            else if (ch == ' ') q += L"%20";
        }
        std::string body;
        if (httpsGet(L"geocoding-api.open-meteo.com", q.c_str(), body)) {
            if (auto parsed = json::parse(body, 16, 65536); parsed.value) {
                if (const auto* results = parsed.value->find("results"); results && results->type == json::Value::Type::Array && !results->array.empty()) {
                    const auto& r0 = results->array.front();
                    if (const auto* la = r0.find("latitude"); la && la->type == json::Value::Type::Number) lat = la->number;
                    if (const auto* lo = r0.find("longitude"); lo && lo->type == json::Value::Type::Number) lon = lo->number;
                }
            }
        }
    }

    WeatherStatus next;
    next.lastFetchMonotonic = nowSec;
    if (!cancelled_ && (std::abs(lat) > 1e-4 || std::abs(lon) > 1e-4)) {
        wchar_t path[256];
        swprintf_s(path, L"/v1/forecast?latitude=%.3f&longitude=%.3f&current=weather_code", lat, lon);
        std::string body;
        if (httpsGet(L"api.open-meteo.com", path, body)) {
            if (auto parsed = json::parse(body, 16, 65536); parsed.value) {
                if (const auto* cur = parsed.value->find("current"); cur && cur->type == json::Value::Type::Object) {
                    if (const auto* wc = cur->find("weather_code"); wc && wc->type == json::Value::Type::Number) {
                        next.condition = wmoToCondition(int(wc->number));
                        next.fresh = true;
                        next.summary = std::string("Open-Meteo: ") + condLabel(next.condition);
                    }
                }
            }
        }
    }
    if (!next.fresh) next.summary = "Weather unavailable (using offline fallback)";

    {
        std::lock_guard l(mutex_);
        if (cfg_.enabled) state_ = std::move(next);
    }
    fetching_ = false;
}

}  // namespace mc::effects
