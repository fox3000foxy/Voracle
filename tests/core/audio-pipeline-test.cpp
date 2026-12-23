// Equivalence test for core/audio-pipeline.hpp against the original
// inline live.hpp math (reference implementations below, copied from the
// pre-extraction code). Bit-exact for gain/enhance/AGC paths.
#include "audio-pipeline.hpp"
#include <array>
#include <cmath>
#include <cstdio>
#include <iostream>
#include <memory>
#include <vector>

static int failures = 0;
static void check(bool cond, const char *what) {
    if (!cond) { std::cerr << "FAIL: " << what << "\n"; ++failures; }
    else std::cout << "ok: " << what << "\n";
}

struct RefAgc {
    float power_ = 0, gain_ = 1;
    const float targetRms_;
    explicit RefAgc(float t) : targetRms_(t) {}
    float apply(float sample) {
        const float square = sample * sample;
        power_ += (square - power_) * (square > power_ ? .00104f : .000104f);
        const float rms = std::sqrt(std::max(power_, 1e-12f));
        const float target = rms > .003f ? std::clamp(targetRms_ / rms, 1.f, 4.f) : 1.f;
        gain_ += (target - gain_) * (target < gain_ ? .00208f : .000208f);
        return std::clamp(sample * gain_, -.98f, .98f);
    }
};

static bool closeVec(const std::vector<float> &a, const std::vector<float> &b) {
    if (a.size() != b.size()) return false;
    for (std::size_t i = 0; i < a.size(); ++i)
        if (a[i] != b[i]) return false;  // bit-exact: same operations in same order
    return true;
}

int main() {
    std::vector<float> base(480);
    for (std::size_t i = 0; i < base.size(); ++i)
        base[i] = 0.5f * std::sin(float(i) * 0.05f) + 0.1f * std::sin(float(i) * 0.31f);

    // Gain ramp.
    {
        auto a = base, b = base;
        voracle::pipeline::applyGainRamp(a.data(), a.size(), 0.8f, 1.2f, -1.f, 1.f);
        for (std::size_t i = 0; i < b.size(); ++i) {
            const float g = 0.8f + (1.2f - 0.8f) * float(i) / float(b.size());
            b[i] = std::clamp(b[i] * g, -1.f, 1.f);
        }
        check(closeVec(a, b), "gain ramp bit-exact");
    }
    // Enhance (input AGC .08, hp/lp state).
    {
        auto a = base, b = base;
        voracle::pipeline::EnhanceState st;
        voracle::pipeline::applyEnhance(a.data(), a.size(), 0.25f, 0.75f, st);
        float prev = 0, hp = 0, lp = 0;
        RefAgc agc(.08f);
        float energy = 0;
        for (std::size_t i = 0; i < b.size(); ++i) {
            float v = b[i];
            hp = .98958f * (hp + v - prev); prev = v; lp += .23033f * (hp - lp);
            const float enh = agc.apply(hp + .35f * (hp - lp));
            v += (enh - v) * (0.25f + (0.75f - 0.25f) * float(i) / float(b.size()));
            b[i] = v; energy += v * v;
        }
        check(closeVec(a, b), "enhance bit-exact");
        check(st.inEnergy == energy, "enhance energy matches");
    }
    // Output AGC mix.
    {
        auto a = base, b = base;
        Agc agc(.10f);
        voracle::pipeline::applyOutputAgc(a.data(), a.size(), 0.3f, 0.9f, agc);
        RefAgc ref(.10f);
        for (std::size_t i = 0; i < b.size(); ++i) {
            const float raw = b[i];
            const float agced = ref.apply(raw);
            b[i] = raw + (agced - raw) * (0.3f + (0.9f - 0.3f) * float(i) / float(b.size()));
        }
        check(closeVec(a, b), "output AGC mix bit-exact");
    }
    // RNNoise one-frame delay compensation: raw rnnoise_process_frame
    // output for frame k is the denoised version of frame k-1. The
    // stage must blend dry[k-1] with that wet frame (not dry[k]),
    // pass frame 0 through dry, and pass everything through at
    // strength 0.
    {
        using Frame = std::array<float, 480>;
        std::vector<Frame> frames(4);
        for (std::size_t f = 0; f < frames.size(); ++f)
            for (std::size_t i = 0; i < frames[f].size(); ++i)
                frames[f][i] = 0.35f * std::sin(float(i + f * 37) * 0.07f) +
                               0.12f * std::sin(float(i + f * 91) * 0.23f);
        auto makeState = [] {
            return std::unique_ptr<DenoiseState, decltype(&rnnoise_destroy)>(
                rnnoise_create(nullptr), &rnnoise_destroy);
        };
        // Raw wet sequence from a twin state fed the same frames.
        std::vector<Frame> rawWet;
        {
            auto st = makeState();
            for (const auto &dry : frames) {
                Frame wet{};
                for (std::size_t i = 0; i < wet.size(); ++i) wet[i] = dry[i] * 32768.f;
                rnnoise_process_frame(st.get(), wet.data(), wet.data());
                for (std::size_t i = 0; i < wet.size(); ++i) wet[i] /= 32768.f;
                rawWet.push_back(wet);
            }
        }
        auto runStage = [&](float strength) {
            auto st = makeState();
            voracle::pipeline::NoiseStage stage;
            std::vector<Frame> out;
            for (const auto &dry : frames) {
                Frame v = dry;
                stage.apply(st.get(), v.data(), v.size(), strength);
                out.push_back(v);
            }
            return out;
        };
        const float s = 0.7f;
        auto blended = runStage(s);
        std::vector<Frame> expected = {frames[0]};
        for (std::size_t k = 1; k < frames.size(); ++k) {
            Frame e{};
            for (std::size_t i = 0; i < e.size(); ++i)
                e[i] = frames[k - 1][i] * (1.f - s) + rawWet[k][i] * s;
            expected.push_back(e);
        }
        bool delayedBlend = true;
        for (std::size_t k = 0; k < frames.size(); ++k)
            delayedBlend = delayedBlend && closeVec(blended[k].data() ? std::vector<float>(blended[k].begin(), blended[k].end()) : std::vector<float>{},
                                                    std::vector<float>(expected[k].begin(), expected[k].end()));
        check(delayedBlend, "noise stage blends delayed dry with previous wet frame");
        check(closeVec(std::vector<float>(blended[0].begin(), blended[0].end()),
                       std::vector<float>(frames[0].begin(), frames[0].end())),
              "noise stage first frame passes dry");
        auto zero = runStage(0.f);
        bool zeroDry = true;
        for (std::size_t k = 0; k < frames.size(); ++k)
            zeroDry = zeroDry && closeVec(std::vector<float>(zero[k].begin(), zero[k].end()),
                                          std::vector<float>(frames[k].begin(), frames[k].end()));
        check(zeroDry, "noise stage strength 0 passes current dry");
        auto full = runStage(1.f);
        bool fullWet = closeVec(std::vector<float>(full[2].begin(), full[2].end()),
                                std::vector<float>(rawWet[2].begin(), rawWet[2].end()));
        check(fullWet, "noise stage strength 1 emits previous wet frame");
    }

    // Bypass identity: mix 0 leaves samples untouched (modulo gain clamp).
    {
        auto a = base;
        voracle::pipeline::EnhanceState st;
        voracle::pipeline::applyEnhance(a.data(), a.size(), 0.f, 0.f, st);
        bool same = true;
        for (std::size_t i = 0; i < a.size(); ++i) same = same && (a[i] == base[i]);
        check(same, "enhance mix=0 is identity");
    }
    std::cout << (failures ? "FAILURES: " : "ALL OK, failures: ") << failures << "\n";
    return failures ? 1 : 0;
}
