// Equivalence test for core/audio-pipeline.hpp against the original
// inline live.hpp math (reference implementations below, copied from the
// pre-extraction code). Bit-exact for gain/enhance/AGC paths.
#include "audio-pipeline.hpp"
#include <cmath>
#include <cstdio>
#include <iostream>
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
