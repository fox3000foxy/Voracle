#pragma once
// Pure capture-backlog policy for the desktop live path (see live.hpp).
//
// The live loop consumes one 10 ms frame per iteration, but the capture
// device keeps filling its buffer while the worker is busy (playback write,
// scheduling delay, power throttling while occluded). If the worker stalls,
// device backlog grows without bound and so does end-to-end latency: the
// loop then dutifully processes ever-older audio. This policy decides when
// the backlog is excessive enough to resync (drain the device, drop the
// queued audio, reset engine/resamplers) instead of chasing stale speech.
//
// Thresholds are deliberately conservative and in device time:
//  * resync only above 150 ms of total backlog (device bytes plus the
//    48 kHz userspace queue) — ordinary scheduling jitter (tens of ms)
//    never reaches it, so normal speech is never dropped;
//  * after a resync, a ~0.5 s cooldown plus re-arm hysteresis (backlog at
//    or below 50 ms for 3 consecutive samples) prevents flapping while the
//    pipeline refills; under sustained overload (RTF > 1) resyncs repeat at
//    most every cooldown period, bounding latency at a few hundred ms
//    instead of letting it grow to seconds.
//
// The policy is pure logic (like audio-recovery.hpp) with no Qt or device
// types, so tests/desktop/audio-backlog-test.cpp can drive it through synthetic
// overload/recovery sequences without audio hardware.
#include <cstdint>

namespace voracle::backlog {

// One live.hpp frame is 10 ms; samples below are per processed frame.
inline constexpr std::int64_t kResyncTotalMs = 150;  // fire above this total backlog
inline constexpr std::int64_t kRearmTotalMs = 50;    // re-arm at or below this
inline constexpr int kRearmSamples = 3;              // consecutive low samples to re-arm
inline constexpr int kCooldownSamples = 50;          // ~0.5 s minimum between resyncs

// Device backlog in ms from a byte count and rate; 0 for unknown/invalid rates.
inline std::int64_t captureBacklogMs(std::int64_t readyBytes, std::int64_t bytesPerSecond) {
    return (bytesPerSecond > 0 && readyBytes > 0) ? readyBytes * 1000 / bytesPerSecond : 0;
}

// Output occupancy in ms: buffer size minus free bytes (WASAPI render
// padding on Windows; bytesFree on the old Qt path).
inline std::int64_t outputBacklogMs(std::int64_t bytesFree, std::int64_t bufferBytes,
                                    std::int64_t bytesPerSecond) {
    if (bytesPerSecond <= 0 || bufferBytes <= 0) return 0;
    std::int64_t occupied = bufferBytes - bytesFree;
    if (occupied < 0) occupied = 0;
    if (occupied > bufferBytes) occupied = bufferBytes;
    return occupied * 1000 / bytesPerSecond;
}

class BacklogPolicy {
    bool armed_ = true;
    int cooldown_ = 0;
    int lowStreak_ = 0;

public:
    // Sample once per processed frame with the actual device backlog
    // (`captureReadyBytes` at the device rate) plus the userspace queue
    // already resampled to 48 kHz mono. Returns true exactly on the sample
    // where the caller should resync; the caller drains/resets, then the
    // policy's cooldown/re-arm logic takes over from subsequent samples
    // (which will read near-zero once the device is drained).
    bool excessive(std::int64_t captureReadyBytes, std::int64_t bytesPerSecond,
                   std::int64_t queuedSamples48k) {
        const std::int64_t queuedMs = queuedSamples48k > 0 ? queuedSamples48k * 1000 / 48000 : 0;
        const std::int64_t total = captureBacklogMs(captureReadyBytes, bytesPerSecond) + queuedMs;
        if (cooldown_ > 0) --cooldown_;
        if (armed_ && total > kResyncTotalMs) {
            armed_ = false;
            cooldown_ = kCooldownSamples;
            lowStreak_ = 0;
            return true;
        }
        if (!armed_) {
            if (total <= kRearmTotalMs) {
                if (++lowStreak_ >= kRearmSamples) {
                    armed_ = true;
                    lowStreak_ = 0;
                }
            } else {
                lowStreak_ = 0;
            }
        }
        return false;
    }

    bool armed() const { return armed_; }
};

}  // namespace voracle::backlog
