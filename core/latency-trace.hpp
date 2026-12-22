#pragma once
// Opt-in end-to-end latency budget snapshot for the desktop live path.
//
// Enabled with VORACLE_LATENCY_TRACE=1 (same value rules as
// VORACLE_STARTUP_TIMING); disabled by default, in which case
// reportSnapshot() is a single cached-flag check and no per-sample
// work is added anywhere. When enabled, liveAudio() emits ONE
// snapshot line to stderr after the devices and resamplers are open:
//
//   [voracle-latency] backend=wasapi bufferMs=350 capPeriodMs=...
//
// Field semantics (all durations in ms unless suffixed otherwise):
//   capPeriodMs     device default period (WASAPI GetDevicePeriod);
//                   Pulse/ALSA: the configured tlength/buffer (=bufferMs);
//                   PipeWire: -1 (daemon quantum, bufferMs ignored there)
//   renderBufMs     granted render buffer duration (frames / mix rate)
//   enginePeriodMs  IAudioClient3 default engine period (-1 legacy);
//                   engineFundamental/Min/MaxMs give the full ladder
//                   the endpoint offered (frames in engine*Frames)
//   *LatencyMs      GetStreamLatency per endpoint (-1 unavailable)
//   *Granted        GetBufferSize frames granted after Initialize
//   *_latency       r8brain input samples before first output
//                   (getInLenBeforeOutStart); -1 with libsamplerate,
//                   whose group delay the wrapper does not expose
//   breathDelay     breath-gate ring delay in samples at 48 kHz
//                   (applies only while the gate is enabled)
//   beatrice(...)   frame-accumulation requirements of the engine
//                   (phone/pitch buffered samples, startup trim),
//                   mirroring core/beatrice/stream.cpp
//
// The snapshot is a budget attribution aid, not a wall-clock latency
// measurement: device periods and algorithmic priming sum to the
// steady-state floor; userspace queue occupancy is covered by the
// existing backlog instrumentation (core/audio-backlog.hpp).
#include "startup-timing.hpp"
#include <cstdio>
#include <cstdlib>
#include <string>

namespace voracle::latency {

inline bool enabled() {
    static const bool on = voracle::startup::enabledFromValue(std::getenv("VORACLE_LATENCY_TRACE"));
    return on;
}

struct Snapshot {
    const char *backend = "";
    int bufferMsRequested = 0;
    double capturePeriodMs = -1.0;
    double captureBufferMs = -1.0;
    double renderPeriodMs = -1.0;
    double renderBufferMs = -1.0;
    double enginePeriodMs = -1.0;
    // Client3 engine-period ladder (frames) + granted state; -1 = legacy.
    long long engineDefaultFrames = -1, engineFundamentalFrames = -1;
    long long engineMinFrames = -1, engineMaxFrames = -1;
    double engineFundamentalMs = -1.0, engineMinMs = -1.0, engineMaxMs = -1.0;
    double captureStreamLatencyMs = -1.0, renderStreamLatencyMs = -1.0;
    double engineCurrentMs = -1.0;  // GetCurrentSharedModeEnginePeriod (Client3)
    double renderEngineCurrentMs = -1.0;
    long long captureGrantedFrames = -1, renderGrantedFrames = -1;
    bool client3 = false;
    bool captureEventDriven = false;
    bool renderEventDriven = false;
    long long down48to16Latency = -1;
    long long up24to48Latency = -1;
    long long breathDownLatency = -1;
    long long deviceRateLatency = -1;
    int breathDelaySamples = 0;
    int beatricePhoneNeedSamples = 400;
    int beatricePitchNeedSamples = 560;
    int beatriceTrimSamples = 120;
    int masterFrameSamples48k = 480;
};

inline std::string formatMs(double value) {
    if (value < 0.0) return "-1";
    char buf[32];
    std::snprintf(buf, sizeof(buf), "%.3f", value);
    return buf;
}

// Pure formatting (unit-tested); reportSnapshot() adds the newline on stderr.
inline std::string formatSnapshot(const Snapshot &s) {
    char buf[1536];
    std::snprintf(buf, sizeof(buf),
                  "[voracle-latency] backend=%s bufferMs=%d "
                  "capPeriodMs=%s capBufMs=%s renderPeriodMs=%s renderBufMs=%s "
                  "enginePeriodMs=%s engineFundamentalMs=%s engineMinMs=%s engineMaxMs=%s "
                  "engineCurrentMs=%s renderEngineCurrentMs=%s "
                  "capLatencyMs=%s renderLatencyMs=%s capGranted=%lld renderGranted=%lld "
                  "client3=%d capEvent=%d renderEvent=%d "
                  "down48to16=%lld up24to48=%lld breathDown=%lld deviceRate=%lld "
                  "breathDelay=%d beatrice(phoneNeed=%d,pitchNeed=%d,trim=%d) frame48k=%d",
                  s.backend[0] ? s.backend : "-", s.bufferMsRequested,
                  formatMs(s.capturePeriodMs).c_str(), formatMs(s.captureBufferMs).c_str(),
                  formatMs(s.renderPeriodMs).c_str(), formatMs(s.renderBufferMs).c_str(),
                  formatMs(s.enginePeriodMs).c_str(), formatMs(s.engineFundamentalMs).c_str(),
                  formatMs(s.engineMinMs).c_str(), formatMs(s.engineMaxMs).c_str(), formatMs(s.engineCurrentMs).c_str(),
                  formatMs(s.renderEngineCurrentMs).c_str(),
                  formatMs(s.captureStreamLatencyMs).c_str(),
                  formatMs(s.renderStreamLatencyMs).c_str(),
                  s.captureGrantedFrames, s.renderGrantedFrames, s.client3 ? 1 : 0,
                  s.captureEventDriven ? 1 : 0, s.renderEventDriven ? 1 : 0,
                  s.down48to16Latency, s.up24to48Latency, s.breathDownLatency,
                  s.deviceRateLatency, s.breathDelaySamples, s.beatricePhoneNeedSamples,
                  s.beatricePitchNeedSamples, s.beatriceTrimSamples, s.masterFrameSamples48k);
    return buf;
}

inline void reportSnapshot(const Snapshot &snapshot) {
    if (!enabled()) return;
    std::fprintf(stderr, "%s\n", formatSnapshot(snapshot).c_str());
    std::fflush(stderr);
}

}  // namespace voracle::latency
