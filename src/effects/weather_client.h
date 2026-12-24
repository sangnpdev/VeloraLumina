#pragma once
// Optional consent-based Live Weather fetcher (16-DYNAMIC-EFFECTS.md DYN-03, M-18).
// Strictly OFF by default: makes ZERO network requests unless user explicitly enables weather.
// Uses native WinHTTP over HTTPS with Open-Meteo (no API key, coarse coordinates/city only, TTL cached).
#include <atomic>
#include <mutex>
#include <string>
#include <thread>

#include "effects/effects_rules.h"
#include "effects/effects_types.h"

namespace mc::effects {

// One GET over HTTPS, at most 64 KB; blocks for up to 3 s per phase. Also used by the search panel (ADR-021).
bool httpsGet(const wchar_t* host, const wchar_t* path, std::string& bodyOut);
WeatherCondition wmoToCondition(int code);

struct WeatherStatus {
    WeatherCondition condition = WeatherCondition::Unknown;
    bool fresh = false;
    double lastFetchMonotonic = -1e9;
    std::string summary = "Weather disabled (offline)";
};

class WeatherClient {
public:
    ~WeatherClient() { stop(); }

    void configure(const WeatherConfig& cfg);
    void stop();

    // Non-blocking poll from simulation/manager loop; starts async fetch only if enabled & TTL expired.
    WeatherStatus status(double monotonicNowSec);

private:
    void fetchAsync(WeatherConfig cfg, double nowSec);

    std::mutex mutex_;
    WeatherConfig cfg_;
    WeatherStatus state_;
    std::atomic<bool> fetching_{false};
    std::atomic<bool> cancelled_{false};
    std::thread worker_;
};

}  // namespace mc::effects
