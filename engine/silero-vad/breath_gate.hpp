#pragma once
// Streaming post-Beatrice breath gate (optional, default OFF at call sites).
//
// Follows the validated pilot parameters (voracle-breath-test REPORT.md,
// condition 03/05): Silero speech probability per 32 ms chunk, hysteresis
// on=0.60 / off=0.35 on 10 ms frames, 30 ms lookahead re-open, 120 ms
// hangover, attack tau 5 ms / release tau 25 ms. The floor is the adjustable
// attenuation (0..40 dB). Audio is delayed by a fixed 70 ms ring when the
// gate is active so lookahead decisions are available; when bypassed
// (enabled=false and the ~20 ms bypass ramp has settled) process() is a
// bit-exact pass-through with no delay and no VAD work.
//
// The caller feeds the same signal downsampled to 16 kHz (vad16) alongside
// the gated audio. Resampler group delay in that side chain shifts the VAD
// timeline by a few samples, well inside the lookahead margin; the caller
// must reset its downsampler when `enabled` rises (the gate resets its VAD
// state at the same edge) so both timelines restart together.
//
// Single-threaded stream object: no allocations after construction, no
// locking. Hot `enabled`/`attenuationDb` changes are plain parameters read
// once per process() call, so they are safe to update from the UI thread
// through atomics at the call site.
#include <cstddef>
#include <cstdint>
#include <vector>

#include "silero_vad.hpp"

class BreathGate {
public:
    explicit BreathGate(int sampleRate);
    // Full reset (stream start, sample-rate change): VAD, mask, gain, ring.
    void reset();
    // True while the gate still needs the 16 kHz side signal: enabled, or
    // still ramping out of bypass-crossfade after a disable edge.
    bool active() const { return lastEnabled_ || bypassMix_ < 1.f; }
    // Algorithmic latency when active, in audio samples (70 ms ring).
    int delaySamples() const { return delaySamples_; }

    void process(float* audio, size_t n, const float* vad16, size_t nVad16,
                 bool enabled, float attenuationDb);

private:
    void resetVadAndMask();
    void feedVad(const float* samples, size_t n);
    float probAt(int64_t frame) const;
    void updateMask(int64_t frame);

    int rate_;
    int delaySamples_ = 0;
    size_t ringCap_ = 0;
    std::vector<float> ring_;
    SileroVad vad_;
    // Probability per 10 ms frame, ring indexed by frame % 128.
    struct ProbSlot { int64_t frame = -1; float prob = 1.f; };
    ProbSlot probs_[128];
    float lastProb_ = 1.f;
    int64_t vad16Pos_ = 0;      // absolute 16 kHz timeline position
    int64_t rebasePos16_ = 0;   // vad16Pos_ at the last VAD reset
    int64_t inIndex_ = 0;       // total audio samples processed (all modes)
    int64_t curFrame_ = -1;     // frame whose target gain is active
    bool open_ = true;
    int hangoverLeft_ = 0;
    float gain_ = 1.f;
    float targetGain_ = 1.f;
    float attenuationDb_ = 16.f;
    float bypassMix_ = 1.f;     // 1 = pure bypass, 0 = fully gated
    bool lastEnabled_ = false;
    float attackCoef_ = 0.f;    // per-sample one-pole coefficients
    float releaseCoef_ = 0.f;
    float mixCoef_ = 0.f;
};
