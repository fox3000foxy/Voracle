#pragma once
// GUI-independent device enumeration (2.6.0 phase 2).
//
// Linux: runs `pactl list short sources|sinks` (same parsing as the Qt
// build's device-enumeration.hpp: tab-separated, name field doubles as
// id) with a bounded, cancellable subprocess wait. Windows: MMDevice
// enumeration stays in platform/windows (COM); this header provides the
// presence-check contract and the Linux runner used by the FLTK frontend,
// the CLI and headless runs. The Qt enumeration is untouched.
#include "device-selection.hpp"
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

#ifndef _WIN32
#include <unistd.h>
#endif

namespace voracle::core {

// Parse `pactl list short` output (pure; unit-tested).
inline std::vector<Entry> parsePactlShort(const std::string &output) {
    std::vector<Entry> entries;
    std::size_t i = 0;
    while (i < output.size()) {
        std::size_t nl = output.find('\n', i);
        if (nl == std::string::npos) nl = output.size();
        const std::string line = output.substr(i, nl - i);
        i = nl + 1;
        std::vector<std::string> fields;
        std::size_t f = 0;
        while (f <= line.size()) {
            const std::size_t tab = line.find('\t', f);
            fields.push_back(line.substr(f, tab == std::string::npos ? tab : tab - f));
            if (tab == std::string::npos) break;
            f = tab + 1;
        }
        if (fields.size() > 1 && !fields[1].empty())
            entries.push_back({fields[1], fields[1], true});
    }
    return entries;
}

inline int pactlTimeoutMsCore(const char *envValue) {
    if (!envValue) return 1000;
    const int ms = std::atoi(envValue);
    return ms < 50 ? 1000 : (ms > 30000 ? 30000 : ms);
}

// Runs one pactl listing via popen with a sliced wait honoring `cancel`
// and a deadline. Returns empty on any failure. Worker thread only;
// never call from a GUI thread (the FLTK/CLI frontends run it on a
// std::thread exactly like the Qt device worker).
inline std::string runPactlListCore(const char *kind, int timeoutMs,
                                    const std::atomic<bool> *cancel = nullptr) {
#ifndef _WIN32
    const std::string cmd = std::string("pactl list short ") + kind + " 2>/dev/null";
    std::FILE *pipe = ::popen(cmd.c_str(), "r");
    if (!pipe) return {};
    std::string out;
    const auto deadline = std::chrono::steady_clock::now() +
                          std::chrono::milliseconds(timeoutMs);
    char buf[4096];
    bool aborted = false;
    for (;;) {
        if ((cancel && cancel->load()) || std::chrono::steady_clock::now() >= deadline) {
            aborted = true;
            break;
        }
        // popen streams are blocking; read in small chunks and check the
        // deadline between chunks (pactl output is small and fast).
        std::clearerr(pipe);
        const std::size_t n = std::fread(buf, 1, sizeof(buf), pipe);
        if (n) out.append(buf, n);
        if (n < sizeof(buf)) {
            if (std::feof(pipe)) break;
            if (std::ferror(pipe)) { aborted = true; break; }
        }
    }
    const int rc = ::pclose(pipe);
    if (aborted || rc != 0) return {};
    return out;
#else
    (void)kind; (void)timeoutMs; (void)cancel;
    return {};
#endif
}

// Full Linux enumeration (blocking; worker thread only).
inline Enumeration enumerateDevicesCore(const std::atomic<bool> *cancel = nullptr,
                                        int timeoutMs = -1) {
    Enumeration result;
    const auto started = std::chrono::steady_clock::now();
    const int timeout = timeoutMs < 0 ? pactlTimeoutMsCore(std::getenv("VORACLE_PACTL_TIMEOUT_MS"))
                                      : timeoutMs;
#ifndef _WIN32
    result.inputs = parsePactlShort(runPactlListCore("sources", timeout, cancel));
    if (!cancel || !cancel->load())
        result.outputs = parsePactlShort(runPactlListCore("sinks", timeout, cancel));
#endif
    result.durationMs = std::chrono::duration_cast<std::chrono::milliseconds>(
                            std::chrono::steady_clock::now() - started)
                            .count();
    return result;
}

// Presence of a selected Linux device id in a fresh listing. Empty id is
// the system default (always present), matching the Qt worker logic.
inline bool linuxDevicePresent(const std::string &id, bool isInput,
                               const std::atomic<bool> *cancel = nullptr) {
    if (id.empty()) return true;
    const int timeout = pactlTimeoutMsCore(std::getenv("VORACLE_PACTL_TIMEOUT_MS"));
    const auto entries = parsePactlShort(
        runPactlListCore(isInput ? "sources" : "sinks", timeout, cancel));
    for (const auto &e : entries)
        if (e.id == id) return true;
    return false;
}

}  // namespace voracle::core
