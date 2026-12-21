#pragma once
// Opt-in monotonic startup-stage instrumentation for the desktop app.
//
// Enabled with VORACLE_STARTUP_TIMING=1 (or "true"/"yes"/"on"); disabled by
// default, in which case a mark is a single cached-flag check. Marks go to
// stderr as one line per stage:
//   [voracle-startup] <stage> +<ms since begin>ms (stage <ms>ms)
// so a hung stage shows up as the delta before the next mark. Stages emitted
// by main.cpp: app-created, qt-app, qt-setup, window-ctor-enter,
// catalog-loaded, devices-requested, window-built, tray-shown/tray-skipped,
// window-shown, first-loop-turn, devices-ready, devices-applied (with the
// worker-side enumeration duration).
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <string>

namespace voracle::startup {

inline bool enabledFromValue(const char *value) {
    if (!value) return false;
    std::string s(value);
    for (char &c : s)
        if (c >= 'A' && c <= 'Z') c = char(c - 'A' + 'a');
    return s == "1" || s == "true" || s == "yes" || s == "on";
}

inline bool enabled() {
    static const bool on = enabledFromValue(std::getenv("VORACLE_STARTUP_TIMING"));
    return on;
}

class Timer {
public:
    void begin() {
        const std::lock_guard<std::mutex> lock(mutex_);
        start_ = last_ = std::chrono::steady_clock::now();
        started_ = true;
    }
    void mark(const char *stage) {
        if (!enabled()) return;
        const std::lock_guard<std::mutex> lock(mutex_);
        const auto now = std::chrono::steady_clock::now();
        if (!started_) { start_ = last_ = now; started_ = true; }
        auto ms = [](std::chrono::steady_clock::time_point a,
                     std::chrono::steady_clock::time_point b) {
            return std::chrono::duration_cast<std::chrono::milliseconds>(b - a).count();
        };
        std::fprintf(stderr, "[voracle-startup] %s +%lldms (stage %lldms)\n", stage,
                     (long long)ms(start_, now), (long long)ms(last_, now));
        std::fflush(stderr);
        last_ = now;
    }

private:
    std::mutex mutex_;
    std::chrono::steady_clock::time_point start_{};
    std::chrono::steady_clock::time_point last_{};
    bool started_ = false;
};

inline Timer &timer() {
    static Timer instance;
    return instance;
}

}  // namespace voracle::startup
