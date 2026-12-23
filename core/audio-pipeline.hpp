#pragma once
// Shared, GUI-independent audio-frame helpers.
//
// The Qt frontend, the FLTK frontend and the CLI all run this
// per-frame math (gains, enhancement mix, AGC, RNNoise blend), keeping
// their audio output identical. Equivalence with the reference
// implementation is covered by tests/desktop/audio-pipeline-test.cpp.
//
// All functions are allocation-free and lock-free (single audio thread);
// disabled-effect bypass is explicit: callers skip rnnoise/enhance/AGC
// entirely when the smoothed mix is zero (see the bypass notes in
// live.hpp — bypassing changes nothing audible because the mix at 0 is
// the dry signal; the test asserts identity at mix==0).
#include "live-settings.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <rnnoise.h>

// Slow AGC shared by the input enhancer and the output limiter: tracks the
// short-term RMS in `power_` and eases the gain toward the level that would
// make the RMS match the target (gain correction band-limited to [1, 4],
// sample clamped to ±0.98). One instance per stage (different targets);
// single-threaded by design.
class Agc {
    float power_ = 0, gain_ = 1;
    const float targetRms_;

public:
    explicit Agc(float targetRms) : targetRms_(targetRms) {}
    float apply(float sample) {
        const float square = sample * sample;
        power_ += (square - power_) * (square > power_ ? .00104f : .000104f);
        const float rms = std::sqrt(std::max(power_, 1e-12f));
        const float target = rms > .003f ? std::clamp(targetRms_ / rms, 1.f, 4.f) : 1.f;
        gain_ += (target - gain_) * (target < gain_ ? .00208f : .000208f);
        return std::clamp(sample * gain_, -.98f, .98f);
    }
    float power() const { return power_; }
    float gain() const { return gain_; }
};

namespace voracle::pipeline {

// Apply a linear gain ramp (start,end) across the frame with clamp.
// Identical to the inline gain loops in live.hpp.
inline void applyGainRamp(float *x, std::size_t n, float g0, float g1, float lo, float hi) {
    for (std::size_t i = 0; i < n; ++i) {
        const float g = g0 + (g1 - g0) * float(i) / float(n);
        x[i] = std::clamp(x[i] * g, lo, hi);
    }
}

// RNNoise blend with the library's one-frame synthesis delay
// compensated. rnnoise_process_frame() synthesizes the *previous*
// input frame (its delayed_X) on every call and returns it in place
// of the current one. Blending that wet frame with the current dry
// frame therefore sounds like a 10 ms double voice/echo whenever
// strength < 1. NoiseStage delays the dry component by the same
// frame, so the blend pairs dry[k-1] with denoised[k-1] and emits it
// in frame k. The first frame after reset()+priming passes through
// dry: there is no aligned wet frame for it yet (the library's first
// output is its zero-filled delayed state). A zero strength always
// passes the current dry frame through and keeps the delay line
// primed with it, matching the old bypass behaviour.
struct NoiseStage {
    std::array<float, 480> delayedDry{};
    bool primed = false;

    void reset() {
        delayedDry.fill(0.f);
        primed = false;
    }

    void apply(DenoiseState *state, float *v, std::size_t n, float strength) {
        if (!state || !v || n == 0) return;
        const std::size_t m = std::min(n, delayedDry.size());
        const float s = std::clamp(strength, 0.f, 1.f);
        std::array<float, 480> dry{};
        std::array<float, 480> wet{};
        for (std::size_t i = 0; i < m; ++i) {
            dry[i] = v[i];
            wet[i] = dry[i] * 32768.f;
        }
        rnnoise_process_frame(state, wet.data(), wet.data());
        for (std::size_t i = 0; i < m; ++i) {
            const float wetSample = wet[i] / 32768.f;
            v[i] = (!primed || s == 0.f) ? dry[i]
                                         : delayedDry[i] * (1.f - s) + wetSample * s;
            delayedDry[i] = dry[i];
        }
        primed = true;
    }
};

// Input enhancement: high-pass + band-emphasis through AGC, mixed with
// the dry signal by a per-sample ramp (m0..m1). State (prev/hp/lp and the
// AGC) is caller-owned audio-thread state, exactly as in live.hpp.
struct EnhanceState {
    float prev = 0, hp = 0, lp = 0;
    Agc agc{0.08f};
    float inEnergy = 0;
};

inline void applyEnhance(float *x, std::size_t n, float m0, float m1, EnhanceState &st) {
    for (std::size_t i = 0; i < n; ++i) {
        float v = x[i];
        st.hp = .98958f * (st.hp + v - st.prev);
        st.prev = v;
        st.lp += .23033f * (st.hp - st.lp);
        const float enh = st.agc.apply(st.hp + .35f * (st.hp - st.lp));
        v += (enh - v) * (m0 + (m1 - m0) * float(i) / float(n));
        x[i] = v;
        st.inEnergy += v * v;
    }
}

// Output AGC mix: dry signal blended toward AGC output by ramp (m0..m1).
inline void applyOutputAgc(float *z, std::size_t n, float m0, float m1, Agc &agc) {
    for (std::size_t i = 0; i < n; ++i) {
        const float raw = z[i];
        const float agced = agc.apply(raw);
        z[i] = raw + (agced - raw) * (m0 + (m1 - m0) * float(i) / float(n));
    }
}

}  // namespace voracle::pipeline
