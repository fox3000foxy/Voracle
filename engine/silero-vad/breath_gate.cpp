#include "breath_gate.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace {
constexpr float kOnThresh = 0.60f;
constexpr float kOffThresh = 0.35f;
constexpr int64_t kLookaheadFrames = 3;    // 30 ms
constexpr int kHangoverFrames = 12;        // 120 ms
constexpr double kDelayMs = 70.0;          // >= 32 ms VAD chunk + 30 ms lookahead
float perSampleCoef(double tauMs, int rate) {
    return static_cast<float>(1.0 - std::exp(-1.0 / (tauMs * 0.001 * rate)));
}
}  // namespace

BreathGate::BreathGate(int sampleRate) : rate_(sampleRate) {
    delaySamples_ = static_cast<int>(rate_ * kDelayMs / 1000.0);
    ringCap_ = static_cast<size_t>(delaySamples_) + static_cast<size_t>(rate_);
    ring_.assign(ringCap_, 0.f);
    attackCoef_ = perSampleCoef(5.0, rate_);
    releaseCoef_ = perSampleCoef(25.0, rate_);
    mixCoef_ = perSampleCoef(5.0, rate_);
    reset();
}

void BreathGate::reset() {
    std::fill(ring_.begin(), ring_.end(), 0.f);
    inIndex_ = 0;
    curFrame_ = -1;
    bypassMix_ = 1.f;
    lastEnabled_ = false;
    resetVadAndMask();
}

void BreathGate::resetVadAndMask() {
    vad_.reset();
    for (auto& slot : probs_) slot = ProbSlot{};
    lastProb_ = 1.f;
    // Rebase the 16 kHz timeline onto the current audio timeline so chunk
    // frame indices stay comparable across a bypass gap.
    vad16Pos_ = rate_ > 0 ? inIndex_ * 16000 / rate_ : 0;
    rebasePos16_ = vad16Pos_;
    open_ = true;
    hangoverLeft_ = 0;
    gain_ = 1.f;
    targetGain_ = 1.f;
}

float BreathGate::probAt(int64_t frame) const {
    const ProbSlot& slot = probs_[static_cast<size_t>(frame % 128)];
    if (slot.frame == frame) return slot.prob;
    return lastProb_;
}

void BreathGate::updateMask(int64_t frame) {
    const float p = probAt(frame);
    const float pAhead = probAt(frame + kLookaheadFrames);
    if (pAhead > kOnThresh) open_ = true;
    else if (p < kOffThresh) open_ = false;
    if (open_) hangoverLeft_ = kHangoverFrames;
    const bool audible = open_ || hangoverLeft_ > 0;
    if (!open_ && hangoverLeft_ > 0) --hangoverLeft_;
    const float floorGain = std::pow(10.f, -attenuationDb_ / 20.f);
    targetGain_ = audible ? 1.f : floorGain;
}

void BreathGate::feedVad(const float* samples, size_t n) {
    float prob = 0.f;
    int64_t chunkStart = 0;
    const bool done = vad_.push16k(samples, n, prob, chunkStart);
    vad16Pos_ += static_cast<int64_t>(n);
    if (!done) return;
    lastProb_ = prob;
    // Assign the chunk probability to every 10 ms frame it overlaps
    // (160 samples @16 kHz per frame), as in the pilot's prob mapping.
    // chunkStart counts from the VAD reset point, whose absolute 16 kHz
    // timeline position is rebasePos16_.
    const int64_t chunkAbsStart = rebasePos16_ + chunkStart;
    const int64_t f0 = chunkAbsStart / 160;
    const int64_t f1 = (chunkAbsStart + 511) / 160;
    for (int64_t f = f0; f <= f1; ++f) {
        if (f < 0) continue;
        probs_[static_cast<size_t>(f % 128)] = ProbSlot{f, prob};
    }
}

void BreathGate::process(float* audio, size_t n, const float* vad16, size_t nVad16,
                         bool enabled, float attenuationDb) {
    if (enabled && !lastEnabled_) resetVadAndMask();
    lastEnabled_ = enabled;
    attenuationDb_ = std::clamp(attenuationDb, 0.f, 40.f);
    const bool feed = enabled || bypassMix_ < 1.f;

    for (size_t i = 0; i < n; ++i) {
        const float in = audio[i];
        ring_[static_cast<size_t>(inIndex_ % static_cast<int64_t>(ringCap_))] = in;
        const int64_t tOut = inIndex_ - delaySamples_;
        float out = in;
        if (tOut >= 0) {
            const float delayed =
                ring_[static_cast<size_t>(tOut % static_cast<int64_t>(ringCap_))];
            const int64_t frame = rate_ > 0 ? tOut * 100 / rate_ : 0;
            if (frame != curFrame_) {
                updateMask(frame);
                curFrame_ = frame;
            }
            const float coef = targetGain_ > gain_ ? attackCoef_ : releaseCoef_;
            gain_ += (targetGain_ - gain_) * coef;
            const float gated = delayed * gain_;
            const float mixTarget = enabled ? 0.f : 1.f;
            if (bypassMix_ != mixTarget) {
                bypassMix_ += (mixTarget - bypassMix_) * mixCoef_;
                if (std::abs(bypassMix_ - mixTarget) < 1e-4f) bypassMix_ = mixTarget;
            }
            if (bypassMix_ >= 1.f) out = in;
            else if (bypassMix_ <= 0.f) out = gated;
            else out = in * bypassMix_ + gated * (1.f - bypassMix_);
        } else if (bypassMix_ < 1.f) {
            // Gated but still priming the delay ring: output silence-blended
            // input so enabling mid-stream crossfades from bypass instead of
            // dropping the first 70 ms.
            const float mixTarget = enabled ? 0.f : 1.f;
            bypassMix_ += (mixTarget - bypassMix_) * mixCoef_;
            out = in * bypassMix_;
        }
        audio[i] = out;
        ++inIndex_;
    }

    if (feed && nVad16 > 0) feedVad(vad16, nVad16);
}
