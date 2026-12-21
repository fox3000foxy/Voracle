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
constexpr int64_t kVadFrameSamples = 160;  // 10 ms @16 kHz

// Voicing-protection thresholds (see docs/breath-gate-live-settings.md).
// Chosen with wide margins on synthetic formant vowels vs. breath noise,
// pure tones, mains hum and periodic fan noise.
constexpr float kVoiceRMin = 0.60f;          // normalized autocorrelation peak
constexpr float kVoiceRStrong = 0.75f;       // protects without speech context
constexpr float kVoiceUpperMin = 0.06f;      // energy fraction in harmonics k>=2
constexpr float kVoiceHarmInterMin = 20.f;   // harmonic/inter-harmonic power (f0>=100 Hz)
constexpr float kVoiceEnergyMinRms = 0.0018f;  // ~-55 dBFS window RMS
constexpr int kVoiceStrongHarmonics = 3;     // harmonics >=2% of peak harmonic power
constexpr int kVoiceHangoverFrames = 15;     // 150 ms
constexpr int kVoiceEpisodeGapFrames = 15;   // episode survives this many misses
constexpr int64_t kSpeechContextSamples = 3 * 16000;  // 3 s
constexpr int64_t kMainsContextSamples = 16000;       // 1 s (mains override)
constexpr float kMainsTolerance = 0.02f;     // 2% of a mains frequency
constexpr float kMainsMaxPitchRange = 0.004f;  // <0.4% pitch range over ~1 s

float perSampleCoef(double tauMs, int rate) {
    return static_cast<float>(1.0 - std::exp(-1.0 / (tauMs * 0.001 * rate)));
}

bool nearMains(float f0) {
    static constexpr float kMains[] = {50.f, 60.f, 100.f, 120.f};
    for (float m : kMains) {
        if (std::abs(f0 - m) <= kMainsTolerance * m) return true;
        if (std::abs(f0 * 0.5f - m) <= kMainsTolerance * m) return true;
        if (std::abs(f0 * 2.f - m) <= kMainsTolerance * m) return true;
    }
    return false;
}
}  // namespace

BreathGate::BreathGate(int sampleRate) : rate_(sampleRate) {
    delaySamples_ = static_cast<int>(rate_ * kDelayMs / 1000.0);
    ringCap_ = static_cast<size_t>(delaySamples_) + static_cast<size_t>(rate_);
    ring_.assign(ringCap_, 0.f);
    attackCoef_ = perSampleCoef(5.0, rate_);
    releaseCoef_ = perSampleCoef(25.0, rate_);
    mixCoef_ = perSampleCoef(5.0, rate_);
    constexpr double kPi = 3.14159265358979323846;
    for (int i = 0; i < kVoiceWindow; ++i)
        voiceWin_[i] = static_cast<float>(
            0.5 - 0.5 * std::cos(2.0 * kPi * i / (kVoiceWindow - 1)));
    reset();
}

void BreathGate::reset() {
    std::fill(ring_.begin(), ring_.end(), 0.f);
    inIndex_ = 0;
    ringWritePos_ = 0;
    ringReadPos_ = 0;
    curFrame_ = -1;
    bypassMix_ = 1.f;
    lastEnabled_ = false;
    resetVadAndMask();
}

void BreathGate::resetVoicing() {
    for (auto& slot : voiced_) slot = VoiceSlot{};
    voiceFed_ = 0;
    voiceHistPos_ = 0;
    voiceSinceAnalyze_ = 0;
    pitchRingPos_ = 0;
    pitchRingCount_ = 0;
    lastSpeechPos16_ = -1;
    voiceEpisode_ = false;
    voiceGap_ = 0;
    voiceRun_ = 0;
    voiceHoldLeft_ = 0;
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
    resetVoicing();
}

float BreathGate::probAt(int64_t frame) const {
    const ProbSlot& slot = probs_[static_cast<size_t>(frame % 128)];
    if (slot.frame == frame) return slot.prob;
    return lastProb_;
}

bool BreathGate::voicedAt(int64_t frame) const {
    const VoiceSlot& slot = voiced_[static_cast<size_t>(frame % 128)];
    return slot.frame == frame && slot.voiced;
}

void BreathGate::updateMask(int64_t frame) {
    const float p = probAt(frame);
    const float pAhead = probAt(frame + kLookaheadFrames);
    if (pAhead > kOnThresh) open_ = true;
    else if (p < kOffThresh) open_ = false;
    if (open_) hangoverLeft_ = kHangoverFrames;
    const bool sileroAudible = open_ || hangoverLeft_ > 0;
    if (!open_ && hangoverLeft_ > 0) --hangoverLeft_;

    // Continuous-vowel protection: a voiced analysis 30 ms ahead (same
    // lookahead as the Silero probability) holds the gate open, with its
    // own 150 ms hangover bridging brief analysis dips (deep vibrato).
    const bool voicedAhead = voicedAt(frame + kLookaheadFrames);
    if (voicedAhead) voiceHoldLeft_ = kVoiceHangoverFrames;
    const bool audible = sileroAudible || voiceHoldLeft_ > 0;
    if (!voicedAhead && voiceHoldLeft_ > 0) --voiceHoldLeft_;

    const float floorGain = std::pow(10.f, -attenuationDb_ / 20.f);
    targetGain_ = audible ? 1.f : floorGain;
}

float BreathGate::goertzelPower(const float* x, float freqHz) const {
    constexpr double kPi = 3.14159265358979323846;
    const double w = 2.0 * kPi * double(freqHz) / 16000.0;
    const double coeff = 2.0 * std::cos(w);
    double s1 = 0.0, s2 = 0.0;
    for (int i = 0; i < kVoiceWindow; ++i) {
        const double s = double(x[i]) * voiceWin_[i] + coeff * s1 - s2;
        s2 = s1;
        s1 = s;
    }
    const double power = s1 * s1 + s2 * s2 - coeff * s1 * s2;
    return static_cast<float>(power > 0.0 ? power : 0.0);
}

void BreathGate::analyzeVoicing(int64_t frame) {
    // Trailing 50 ms window from the history ring, mean-removed.
    double mean = 0.0;
    {
        // Two contiguous spans (capacity is a power of two; the window
        // is shorter than the ring, so at most one wrap).
        size_t start = static_cast<size_t>((voiceFed_ - kVoiceWindow) % kVoiceHistCapacity);
        const size_t first = std::min<size_t>(kVoiceWindow, kVoiceHistCapacity - start);
        for (size_t i = 0; i < first; ++i) {
            voiceBuf_[i] = voiceHist_[start + i];
            mean += voiceBuf_[i];
        }
        for (size_t i = first; i < static_cast<size_t>(kVoiceWindow); ++i) {
            voiceBuf_[i] = voiceHist_[i - first];
            mean += voiceBuf_[i];
        }
    }
    mean /= kVoiceWindow;
    double prefix[kVoiceWindow + 1];
    prefix[0] = 0.0;
    double energy = 0.0;
    for (int i = 0; i < kVoiceWindow; ++i) {
        voiceBuf_[i] = static_cast<float>(voiceBuf_[i] - mean);
        energy += double(voiceBuf_[i]) * voiceBuf_[i];
        prefix[i + 1] = energy;
    }
    const float rms = static_cast<float>(std::sqrt(energy / kVoiceWindow));

    // Normalized autocorrelation over the speech pitch range. Skipped
    // entirely when the energy floor already fails: candidate is false
    // either way, and -2 keeps rMax semantics (no pitch-track update).
    float r[kVoiceLagMax - kVoiceLagMin + 1] = {};
    float rMax = -2.f;
    int lagMax = kVoiceLagMin;
    if (rms < kVoiceEnergyMinRms) {
        // Nothing can be voiced below the energy floor.
    } else {
    for (int lag = kVoiceLagMin; lag <= kVoiceLagMax; ++lag) {
        double num = 0.0;
        const int overlap = kVoiceWindow - lag;
        for (int i = 0; i < overlap; ++i)
            num += double(voiceBuf_[i]) * voiceBuf_[i + lag];
        const double den = std::sqrt(prefix[overlap] * (prefix[kVoiceWindow] - prefix[lag]));
        const float v = den > 0.0 ? static_cast<float>(num / den) : 0.f;
        r[lag - kVoiceLagMin] = v;
        if (v > rMax) { rMax = v; lagMax = lag; }
    }
    }
    // Selected lag: smallest lag reaching 90% of the peak (the true period
    // rather than a multiple of it), refined by parabolic interpolation.
    int lagSel = lagMax;
    for (int lag = kVoiceLagMin; lag <= kVoiceLagMax; ++lag) {
        if (r[lag - kVoiceLagMin] >= 0.9f * rMax) { lagSel = lag; break; }
    }
    auto interpLag = [&](int lag) {
        if (lag <= kVoiceLagMin || lag >= kVoiceLagMax) return float(lag);
        const float a = r[lag - 1 - kVoiceLagMin], b = r[lag - kVoiceLagMin],
                    c = r[lag + 1 - kVoiceLagMin];
        const float denom = a - 2.f * b + c;
        if (std::abs(denom) < 1e-12f) return float(lag);
        float d = 0.5f * (a - c) / denom;
        if (d < -1.f || d > 1.f) d = 0.f;
        return lag + d;
    };
    const float f0Sel = 16000.f / interpLag(lagSel);
    const float f0Peak = 16000.f / interpLag(lagMax);

    // Harmonic richness at the selected pitch: upper-harmonic fraction,
    // strong-harmonic count, and harmonic/inter-harmonic separation.
    // Skipped when energy/autocorrelation already fail (breath, silence):
    // the candidate is false either way.
    float upperFrac = 0.f, harmInter = 0.f;
    int strongHarmonics = 0;
    if (rms >= kVoiceEnergyMinRms && rMax >= kVoiceRMin) {
        const int harmonics = std::max(2, std::min(kVoiceMaxHarmonics,
                                                   int(4000.f / std::max(f0Sel, 1.f))));
        float harmPower[kVoiceMaxHarmonics];
        float harmSum = 0.f, peakPower = 0.f;
        for (int k = 1; k <= harmonics; ++k) {
            harmPower[k - 1] = goertzelPower(voiceBuf_, k * f0Sel);
            harmSum += harmPower[k - 1];
            peakPower = std::max(peakPower, harmPower[k - 1]);
        }
        upperFrac = harmSum > 0.f ? (harmSum - harmPower[0]) / harmSum : 0.f;
        for (int k = 0; k < harmonics; ++k)
            if (harmPower[k] > 0.02f * peakPower) ++strongHarmonics;
        float interSum = 0.f;
        for (int k = 1; k < harmonics; ++k)
            interSum += goertzelPower(voiceBuf_, (k + 0.5f) * f0Sel);
        harmInter = interSum > 0.f ? harmSum / interSum : 0.f;
    }

    const bool candidate = rms >= kVoiceEnergyMinRms && rMax >= kVoiceRMin &&
                           f0Sel >= 55.f && f0Sel <= 450.f &&
                           upperFrac >= kVoiceUpperMin &&
                           strongHarmonics >= kVoiceStrongHarmonics &&
                           (f0Sel < 100.f || harmInter >= kVoiceHarmInterMin);

    // Pitch track for the mains-lock safeguard (peak-lag pitch, folded into
    // [90, 180) Hz so octave flips between period multiples do not inflate
    // the measured pitch range).
    float f0Folded = f0Peak;
    while (f0Folded < 90.f) f0Folded *= 2.f;
    while (f0Folded >= 180.f) f0Folded *= 0.5f;
    if (rMax >= kVoiceRMin) {
        pitchRing_[pitchRingPos_] = f0Folded;
        pitchRingPos_ = (pitchRingPos_ + 1) % kPitchRingSize;
        pitchRingCount_ = std::min(pitchRingCount_ + 1, kPitchRingSize);
    }

    const int64_t absPos16 = rebasePos16_ + voiceFed_;
    const bool speechContext = lastSpeechPos16_ >= 0 &&
        absPos16 - lastSpeechPos16_ <= kSpeechContextSamples;
    const bool speechContextShort = lastSpeechPos16_ >= 0 &&
        absPos16 - lastSpeechPos16_ <= kMainsContextSamples;

    bool mainsLocked = false;
    if (candidate && !speechContextShort && pitchRingCount_ >= 100 && nearMains(f0Folded)) {
        float lo = pitchRing_[0], hi = pitchRing_[0];
        // Ring holds the last (count) estimates ending at pitchRingPos_.
        for (int i = 0; i < pitchRingCount_; ++i) {
            const float v = pitchRing_[(pitchRingPos_ - 1 - i + kPitchRingSize * 2) %
                                       kPitchRingSize];
            lo = std::min(lo, v);
            hi = std::max(hi, v);
        }
        mainsLocked = (hi - lo) / (0.5f * (hi + lo)) < kMainsMaxPitchRange;
    }

    const bool strong = candidate && rMax >= kVoiceRStrong && !mainsLocked;
    if (strong) {
        voiceEpisode_ = true;
        voiceGap_ = 0;
    } else if (!candidate) {
        if (++voiceGap_ > kVoiceEpisodeGapFrames) voiceEpisode_ = false;
    } else {
        voiceGap_ = 0;
    }
    const bool voiced = candidate && !mainsLocked &&
                        (strong || speechContext || voiceEpisode_);
    voiceRun_ = voiced ? voiceRun_ + 1 : 0;
    voiced_[static_cast<size_t>(frame % 128)] =
        VoiceSlot{frame, voiced && voiceRun_ >= 2};
}

void BreathGate::feedVad(const float* samples, size_t n) {
    // Feed in 160-sample (10 ms) slices: a slice this small completes at
    // most one 512-sample Silero chunk, so every chunk probability is
    // recorded for its own frames even when the caller hands us a large
    // vad16 block (previously only the last chunk of a multi-chunk call
    // was reported, and earlier chunks were silently dropped).
    size_t done = 0;
    while (done < n) {
        const size_t take = std::min(n - done, static_cast<size_t>(kVadFrameSamples));
        for (size_t i = 0; i < take; ++i) {
            voiceHist_[voiceHistPos_] = samples[done + i];
            if (++voiceHistPos_ == kVoiceHistCapacity) voiceHistPos_ = 0;
            ++voiceFed_;
        }
        float prob = 0.f;
        int64_t chunkStart = 0;
        const bool chunkDone = vad_.push16k(samples + done, take, prob, chunkStart);
        vad16Pos_ += static_cast<int64_t>(take);
        if (chunkDone) {
            lastProb_ = prob;
            // Assign the chunk probability to every 10 ms frame it overlaps
            // (160 samples @16 kHz per frame), as in the pilot's prob mapping.
            // chunkStart counts from the VAD reset point, whose absolute
            // 16 kHz timeline position is rebasePos16_.
            const int64_t chunkAbsStart = rebasePos16_ + chunkStart;
            const int64_t f0 = chunkAbsStart / kVadFrameSamples;
            const int64_t f1 = (chunkAbsStart + SileroVad::kChunkSamples - 1) /
                               kVadFrameSamples;
            for (int64_t f = f0; f <= f1; ++f) {
                if (f < 0) continue;
                probs_[static_cast<size_t>(f % 128)] = ProbSlot{f, prob};
            }
            if (prob > kOnThresh)
                lastSpeechPos16_ = chunkAbsStart + SileroVad::kChunkSamples;
        }
        // One analysis per 10 ms of vad16 timeline, independent of how the
        // caller slices its blocks.
        voiceSinceAnalyze_ += static_cast<int64_t>(take);
        if (voiceFed_ >= kVoiceWindow && voiceSinceAnalyze_ >= kVadFrameSamples) {
            voiceSinceAnalyze_ = 0;
            const int64_t absPos16 = rebasePos16_ + voiceFed_;
            analyzeVoicing((absPos16 - 1) / kVadFrameSamples);
        }
        done += take;
    }
}

void BreathGate::process(float* audio, size_t n, const float* vad16, size_t nVad16,
                         bool enabled, float attenuationDb) {
    if (enabled && !lastEnabled_) resetVadAndMask();
    lastEnabled_ = enabled;
    attenuationDb_ = std::clamp(attenuationDb, 0.f, 40.f);
    const bool feed = enabled || bypassMix_ < 1.f;

    // Feed the VAD/voicing side chain before processing this block's audio
    // (vad16 is a separate caller-owned buffer, read here before any gating
    // of `audio`). Previously the side chain was fed after the loop, which
    // spent one block of the 70 ms ring before decisions became visible and
    // could starve the 30 ms lookahead at chunk boundaries.
    if (feed && nVad16 > 0) feedVad(vad16, nVad16);

    for (size_t i = 0; i < n; ++i) {
        const float in = audio[i];
        ring_[ringWritePos_] = in;
        if (++ringWritePos_ == ringCap_) ringWritePos_ = 0;
        const int64_t tOut = inIndex_ - delaySamples_;
        float out = in;
        if (tOut >= 0) {
            const float delayed = ring_[ringReadPos_];
            if (++ringReadPos_ == ringCap_) ringReadPos_ = 0;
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
}
