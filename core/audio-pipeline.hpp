#pragma once
// Shared, GUI-independent audio-frame helpers (2.6.0 phase 2).
//
// Extracted verbatim from apps/desktop/live.hpp so the Qt frontend, the
// FLTK frontend and the CLI run byte-identical per-frame math (gains,
// enhancement mix, AGC, RNNoise blend). live.hpp now calls these; the
// equivalence is covered by tests/desktop/audio-pipeline-test.cpp against
// a reference implementation of the original inline code.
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

// RNNoise blend: scale to int16 range, denoise in place, mix back with
// dry signal: out = dry*(1-strength) + denoised/32768*strength. The dry
// copy lives in caller-provided scratch (no stack copy here beyond the
// caller's own array, same as the original lambda).
inline void applyNoise(DenoiseState *state, float *v, std::size_t n, float strength,
                       float *dryScratch) {
    if (!state) return;
    for (std::size_t i = 0; i < n; ++i) dryScratch[i] = v[i];
    for (std::size_t i = 0; i < n; ++i) v[i] = dryScratch[i] * 32768.f;
    rnnoise_process_frame(state, v, v);
    for (std::size_t i = 0; i < n; ++i)
        v[i] = dryScratch[i] * (1 - strength) + v[i] / 32768.f * strength;
}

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
