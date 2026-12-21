#pragma once
// Thread-safe live settings for the desktop audio worker.
//
// GUI-independent (moved from apps/desktop in the 2.6.0 phase-1 extraction;
// the Qt frontend and any future frontend write these atomics).
//
// The UI thread stores into these atomics (typically from slider/toggle
// handlers, so stores happen hundreds of times per second while dragging);
// the audio thread loads them once per 10 ms frame and smooths transitions
// itself. No locks, no allocation, and no blocking on either side: loads
// are relaxed and every value is clamped where it is consumed.
#include <atomic>
#include <algorithm>
#include <cmath>
#include <utility>

struct LiveSettings {
    std::atomic<int> addedPitch{0};                 // semitones, on top of the voice pitch
    std::atomic<float> inputGain{1.f};
    std::atomic<float> outputGain{0.8f};
    std::atomic<bool> preEnabled{false};
    std::atomic<float> preStrength{1.f};
    std::atomic<bool> postEnabled{true};
    std::atomic<float> postStrength{0.7f};
    std::atomic<bool> enhance{true};                // source enhancement (HP/LP + input AGC)
    std::atomic<bool> outputAgc{true};
    std::atomic<bool> breathEnabled{false};         // post-Beatrice breath gate, default OFF
    std::atomic<float> breathAttenuationDb{16.f};   // gate floor, 0..40 dB
};

inline float clampLive(float v, float lo, float hi) { return std::clamp(v, lo, hi); }

// Per-frame one-pole smoother returning a (start, end) pair per frame so the
// caller can linearly interpolate across the frame (click-free gain, mix and
// strength changes). The first frame snaps to the target, so a setting that
// is already active at stream start produces no startup ramp.
struct FrameRamp {
    float cur = 0.f;
    bool init = false;
    FrameRamp() = default;
    explicit FrameRamp(float initial) : cur(initial), init(true) {}
    std::pair<float, float> frame(float target, float coefPerFrame) {
        if (!init) { cur = target; init = true; }
        const float end = cur + (target - cur) * coefPerFrame;
        const auto r = std::pair<float, float>{cur, end};
        cur = end;
        return r;
    }
    float value() const { return cur; }
};
