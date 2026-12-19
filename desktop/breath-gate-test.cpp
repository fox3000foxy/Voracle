// Tests for the Silero VAD reimplementation and the streaming breath gate.
//
// Golden probabilities below were produced by ONNX Runtime 1.31 running the
// pinned Silero VAD v5.1.2 ONNX (sha256
// 2623a2953f6ff3d2c1e61740c6cdb7168133479b267dfef114a4a3cc5bdd788f) on the
// exact deterministic signals generated here. No audio files are needed.
#include <cmath>
#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif
#include <cstdint>
#include <cstdio>
#include <chrono>
#include <vector>

#include "../engine/silero-vad/breath_gate.hpp"
#include "../engine/silero-vad/silero_vad.hpp"

static int failures = 0;
#define CHECK(cond, ...)                                       \
    do {                                                       \
        if (!(cond)) {                                         \
            ++failures;                                        \
            std::printf("FAIL %s:%d: ", __FILE__, __LINE__);   \
            std::printf(__VA_ARGS__);                          \
            std::printf("\n");                                 \
        }                                                      \
    } while (0)


static std::vector<float> sigSilence(size_t n) { return std::vector<float>(n, 0.f); }

static std::vector<float> sigSine(size_t n, double freq, double amp) {
    std::vector<float> v(n);
    for (size_t k = 0; k < n; ++k)
        v[k] = static_cast<float>(amp * std::sin(2 * M_PI * freq * double(k) / 16000.0));
    return v;
}

static std::vector<float> sigBurst(size_t n) {
    std::vector<float> v(n);
    for (size_t k = 0; k < n; ++k) {
        if ((k / 2400) % 2 != 0) continue;
        const double t = double(k) / 16000.0;
        v[k] = static_cast<float>(0.2 * std::sin(2 * M_PI * 150 * t) +
                                  0.1 * std::sin(2 * M_PI * 300 * t) +
                                  0.05 * std::sin(2 * M_PI * 900 * t));
    }
    return v;
}

static std::vector<float> sigNoise(size_t n) {
    std::vector<float> v(n);
    uint32_t st = 12345;
    for (size_t k = 0; k < n; ++k) {
        st = st * 1664525u + 1013904223u;
        v[k] = static_cast<float>(((double((st >> 8) & 0xffffff) / 8388608.0) - 1.0) * 0.1);
    }
    return v;
}

static std::vector<float> vadProbs(const std::vector<float>& sig) {
    SileroVad vad;
    std::vector<float> out;
    float p = 0.f;
    int64_t start = 0;
    for (size_t i = 0; i < sig.size(); i += 160) {
        const size_t n = std::min<size_t>(160, sig.size() - i);
        if (vad.push16k(sig.data() + i, n, p, start)) out.push_back(p);
    }
    return out;
}

static void testSileroParity() {
    struct Case { const char* name; std::vector<float> (*gen)(size_t); size_t n; const float* expect; size_t nexpect; };
    static const float eSilence[] = {0.012012f, 0.007817f, 0.005424f};
    static const float eSine[] = {0.744714f, 0.622355f, 0.621689f, 0.428222f};
    static const float eBurst[] = {0.494836f, 0.371302f, 0.178960f, 0.072162f, 0.300448f, 0.315943f};
    static const float eNoise[] = {0.045423f, 0.033896f, 0.010123f, 0.018765f};
    auto genSilence = [](size_t n) { return sigSilence(n); };
    auto genSine = [](size_t n) { return sigSine(n, 220.0, 0.3); };
    auto genBurst = [](size_t n) { return sigBurst(n); };
    auto genNoise = [](size_t n) { return sigNoise(n); };
    const Case cases[] = {
        {"silence", genSilence, 512 * 3, eSilence, 3},
        {"sine220", genSine, 512 * 4, eSine, 4},
        {"burst", genBurst, 512 * 6, eBurst, 6},
        {"noise", genNoise, 512 * 4, eNoise, 4},
    };
    for (const auto& c : cases) {
        const auto got = vadProbs(c.gen(c.n));
        CHECK(got.size() == c.nexpect, "%s: %zu probs, want %zu", c.name, got.size(), c.nexpect);
        float maxDiff = 0.f;
        for (size_t i = 0; i < got.size() && i < c.nexpect; ++i)
            maxDiff = std::max(maxDiff, std::abs(got[i] - c.expect[i]));
        std::printf("silero parity %-8s max|diff| vs ORT = %.2g\n", c.name, maxDiff);
        CHECK(maxDiff < 1e-4f, "%s parity max diff %.3g >= 1e-4", c.name, maxDiff);
    }
}

// Runs the gate at 48 kHz. vad16 is the 16 kHz signal decimated by 3-point
// averaging of the 48 kHz signal (timeline-aligned by construction).
static std::vector<float> runGate48(const std::vector<float>& in48, bool enabled,
                                    float attDb, BreathGate* gateOut = nullptr) {
    BreathGate gate(48000);
    std::vector<float> out = in48;
    std::vector<float> vad16;
    vad16.reserve(in48.size() / 3);
    for (size_t i = 0; i + 2 < in48.size(); i += 3)
        vad16.push_back((in48[i] + in48[i + 1] + in48[i + 2]) / 3.f);
    size_t vpos = 0;
    for (size_t base = 0; base < out.size(); base += 480) {
        const size_t n = std::min<size_t>(480, out.size() - base);
        const size_t nv = std::min<size_t>(160, vad16.size() - vpos);
        gate.process(out.data() + base, n, vad16.data() + vpos, nv, enabled, attDb);
        vpos += nv;
    }
    if (gateOut) *gateOut = gate;
    return out;
}

static double rmsDb(const float* x, size_t begin, size_t end) {
    double acc = 0;
    for (size_t i = begin; i < end; ++i) acc += double(x[i]) * x[i];
    return 10 * std::log10(acc / double(end - begin) + 1e-12);
}

static void testBypassParity() {
    std::vector<float> in(48000 * 2);
    for (size_t i = 0; i < in.size(); ++i)
        in[i] = static_cast<float>(0.4 * std::sin(2 * M_PI * 440 * double(i) / 48000.0));
    const auto out = runGate48(in, false, 16.f);
    CHECK(out == in, "bypass must be bit-exact");
    BreathGate g(48000);
    CHECK(g.delaySamples() == 3360, "delaySamples %d, want 3360 (70 ms @48k)", g.delaySamples());
}

// Synthetic "speech": harmonic stack (f0=120 Hz) with 4 Hz syllabic AM.
// Silero rates this > 0.85 sustained (verified against the ONNX model),
// unlike a steady sine (~0.02). Normalized to -20 dBFS RMS.
static std::vector<float> speech48(size_t n) {
    std::vector<float> v(n);
    double phase = 0.0;
    double acc = 0.0;
    for (size_t i = 0; i < n; ++i) {
        const double t = double(i) / 48000.0;
        phase += 2 * M_PI * 120.0 / 48000.0;
        const double am = 0.5 + 0.5 * std::sin(2 * M_PI * 4.0 * t);
        const double env = 0.075 + 0.85 * am * am;
        double s = 0.0;
        for (int k = 1; k <= 25; ++k) s += std::sin(k * phase) / std::pow(double(k), 1.3);
        v[i] = static_cast<float>(env * s / 6.0);
        acc += double(v[i]) * v[i];
    }
    const double scale = std::pow(10.0, -20.0 / 20.0) / (std::sqrt(acc / double(n)) + 1e-12);
    for (auto& x : v) x = static_cast<float>(x * scale);
    return v;
}

static void fillNoise(std::vector<float>& v, size_t begin, size_t end, float rms) {
    uint32_t st = 99991;
    double acc = 0;
    for (size_t i = begin; i < end; ++i) {
        st = st * 1664525u + 1013904223u;
        v[i] = static_cast<float>(((double((st >> 8) & 0xffffff) / 8388608.0) - 1.0));
        acc += double(v[i]) * v[i];
    }
    const double scale = rms / (std::sqrt(acc / double(end - begin)) + 1e-12);
    for (size_t i = begin; i < end; ++i) v[i] = static_cast<float>(v[i] * scale);
}

static void testGateAttenuatesSilenceKeepsSpeech() {
    // 1 s synthetic speech, then 1 s low-level noise (-45 dBFS RMS breath-like).
    std::vector<float> in(48000 * 2, 0.f);
    const auto sp = speech48(48000);
    std::copy(sp.begin(), sp.end(), in.begin());
    fillNoise(in, 48000, 48000 * 2, 0.0056f);
    const auto gated = runGate48(in, true, 16.f);
    const auto bypass = runGate48(in, false, 16.f);
    const int D = 3360;
    const double speechDelta = rmsDb(gated.data(), 24000, 48000 - 4800) -
                               rmsDb(bypass.data(), 24000 - D, 48000 - 4800 - D);
    std::printf("gate speech delta (delay-aligned): %.2f dB\n", speechDelta);
    CHECK(std::abs(speechDelta) < 1.0, "speech must be preserved, delta %.2f dB", speechDelta);
    // Noise tail, well past hangover: expect roughly the -16 dB floor.
    const double tailDelta = rmsDb(gated.data(), 48000 + 24000, 48000 * 2) -
                             rmsDb(bypass.data(), 48000 + 24000 - D, 48000 * 2 - D);
    std::printf("gate noise-tail delta (delay-aligned): %.2f dB\n", tailDelta);
    CHECK(tailDelta < -10.0 && tailDelta > -22.0,
          "noise tail delta %.2f dB, want near -16 dB floor", tailDelta);
    // Onset protection: low noise, then speech at 200 ms; lookahead must
    // keep the first 40 ms of speech essentially intact.
    std::vector<float> in2(48000 * 2, 0.f);
    fillNoise(in2, 0, 9600, 0.0056f);
    const auto sp2 = speech48(48000 * 2 - 9600);
    std::copy(sp2.begin(), sp2.end(), in2.begin() + 9600);
    const auto gated2 = runGate48(in2, true, 16.f);
    const double onsetDelta = rmsDb(gated2.data(), 9600 + D, 9600 + D + 1920) -
                              rmsDb(in2.data(), 9600, 9600 + 1920);
    std::printf("gate onset delta (first 40 ms, aligned): %.2f dB\n", onsetDelta);
    CHECK(onsetDelta > -3.0, "lookahead must protect onset, delta %.2f dB", onsetDelta);
}

static void testTransitionsSmooth() {
    // Hot toggle on/off mid-stream and attenuation changes: no clicks
    // (bounded sample-to-sample delta relative to the signal's own slope).
    std::vector<float> in(48000 * 3);
    for (size_t i = 0; i < in.size(); ++i) {
        const double t = double(i) / 48000.0;
        in[i] = static_cast<float>(0.5 * std::sin(2 * M_PI * 220 * t));
        if (i >= 48000 && i < 96000) in[i] = 0.05f;  // quiet gap
    }
    BreathGate gate(48000);
    std::vector<float> out = in;
    std::vector<float> vad16;
    for (size_t i = 0; i + 2 < in.size(); i += 3)
        vad16.push_back((in[i] + in[i + 1] + in[i + 2]) / 3.f);
    size_t vpos = 0;
    float maxJump = 0.f;
    float prev = 0.f;
    bool first = true;
    for (size_t base = 0; base < out.size(); base += 480) {
        const double sec = double(base) / 48000.0;
        const bool enabled = sec < 1.0 || sec >= 1.5;  // off during [1.0,1.5)
        const float att = sec < 2.0 ? 16.f : 30.f;     // attenuation hot change
        const size_t nv = std::min<size_t>(160, vad16.size() - vpos);
        gate.process(out.data() + base, 480, vad16.data() + vpos, nv, enabled, att);
        vpos += nv;
        for (size_t i = base; i < base + 480; ++i) {
            if (!first) maxJump = std::max(maxJump, std::abs(out[i] - prev));
            prev = out[i];
            first = false;
        }
    }
    // A 220 Hz sine at amp .5 has max natural slope ~0.0144/sample; a switch
    // click would be an order of magnitude larger.
    std::printf("gate transition max sample jump: %.4f\n", maxJump);
    CHECK(maxJump < 0.05f, "transition click: max jump %.4f", maxJump);
    // After settling back to bypass (disabled at end is not the case here),
    // verify a fresh gate toggled off returns to bit-exact pass-through.
    BreathGate g2(48000);
    std::vector<float> o2 = in;
    size_t v2 = 0;
    for (size_t base = 0; base < o2.size(); base += 480) {
        const bool enabled = base < 48000 * 2;
        const size_t nv = std::min<size_t>(160, vad16.size() - v2);
        g2.process(o2.data() + base, 480, vad16.data() + v2, nv, enabled, 16.f);
        v2 += nv;
    }
    bool exact = true;
    for (size_t i = 48000 * 2 + 4800; i < o2.size(); ++i)
        if (o2[i] != in[i]) { exact = false; break; }
    CHECK(exact, "settled bypass after disable must be bit-exact");
}

// ---- Continuous-vowel protection (2.4.6 candidate) -----------------------
// Synthetic formant vowels only (source-filter harmonic stacks with jitter,
// shimmer and optional vibrato); these are NOT real recordings. The gate
// must hold sustained vowels/humming open even though Silero decays to ~0
// on them, while still closing on breath, pure tones, mains hum and
// periodic fan noise.

static std::vector<float> vowel48(double secs, double f0base, const double* formants,
                                  int nFormants, double rmsDb = -20.0,
                                  double vibratoCents = 35.0, double jitter = 0.006,
                                  double shimmer = 0.04, int seed = 7) {
    const int sr = 48000;
    const size_t n = static_cast<size_t>(secs * sr);
    std::vector<float> v(n);
    uint32_t st = static_cast<uint32_t>(seed * 7919 + 13);
    auto rnd = [&]() {
        st = st * 1664525u + 1013904223u;
        return (double((st >> 8) & 0xffffff) / 8388608.0) - 1.0;
    };
    double phases[200];
    for (double& p : phases) p = (rnd() * 0.5 + 0.5) * 2 * M_PI;
    double phase = 0.0, periodJitter = 1.0, ampShimmer = 1.0, curF0 = f0base;
    int sincePeriod = 0;
    double acc = 0.0;
    for (size_t i = 0; i < n; ++i) {
        const double t = double(i) / sr;
        if (sincePeriod <= 0) {
            periodJitter = 1.0 + jitter * rnd();
            ampShimmer = 1.0 + shimmer * rnd();
            sincePeriod = int(sr / curF0);
        }
        --sincePeriod;
        const double vib = std::pow(2.0, (vibratoCents / 1200.0) *
                                             std::sin(2 * M_PI * 5.5 * t));
        curF0 = f0base * vib * periodJitter;
        const double envSlow = 0.92 + 0.08 * std::sin(2 * M_PI * 0.13 * t + 1.0);
        double attack = std::min(1.0, t / 0.05);
        attack = 0.5 - 0.5 * std::cos(M_PI * attack);
        const double remain = secs - t;
        const double release = remain < 0.05
            ? 0.5 - 0.5 * std::cos(M_PI * std::max(0.0, remain / 0.05)) : 1.0;
        phase += 2 * M_PI * curF0 / sr;
        double s = 0.0;
        const int kmax = int(std::min<double>(200, 9000.0 / curF0));
        for (int k = 1; k <= kmax; ++k) {
            const double f = k * curF0;
            double env = 0.02;
            for (int j = 0; j < nFormants; ++j) {
                const double bw = j == 0 ? 0.55 : (j == 1 ? 0.7 : 0.9);
                const double d = std::log(f / formants[j]);
                env += std::exp(-(d * d) / (2 * bw * bw * 0.25));
            }
            s += env / std::pow(double(k), 1.1) * std::sin(k * phase + phases[k - 1]);
        }
        v[i] = static_cast<float>(s * attack * release * envSlow * ampShimmer);
        acc += double(v[i]) * v[i];
    }
    const double scale = std::pow(10.0, rmsDb / 20.0) /
                         (std::sqrt(acc / double(n)) + 1e-12);
    for (auto& x : v) x = static_cast<float>(x * scale);
    return v;
}

static std::vector<float> fan48(double secs, double rmsDb = -20.0) {
    const int sr = 48000;
    const size_t n = static_cast<size_t>(secs * sr);
    std::vector<float> v(n);
    uint32_t st = 4242;
    double lp = 0.0, acc = 0.0;
    for (size_t i = 0; i < n; ++i) {
        const double t = double(i) / sr;
        st = st * 1664525u + 1013904223u;
        const double w = (double((st >> 8) & 0xffffff) / 8388608.0) - 1.0;
        lp += 0.12 * (w - lp);
        const double mod = 0.55 + 0.45 * std::sin(2 * M_PI * 93.0 * t);
        const double s = lp * mod + 0.35 * std::sin(2 * M_PI * 93.0 * t) +
                         0.15 * std::sin(2 * M_PI * 186.0 * t);
        v[i] = static_cast<float>(s);
        acc += s * s;
    }
    const double scale = std::pow(10.0, rmsDb / 20.0) /
                         (std::sqrt(acc / double(n)) + 1e-12);
    for (auto& x : v) x = static_cast<float>(x * scale);
    return v;
}

static std::vector<float> mainsStack48(double secs, double freq, double rmsDb = -20.0) {
    const int sr = 48000;
    const size_t n = static_cast<size_t>(secs * sr);
    std::vector<float> v(n);
    double acc = 0.0;
    for (size_t i = 0; i < n; ++i) {
        const double t = double(i) / sr;
        double s = 0.0;
        for (int k = 1; k < 15; ++k) s += std::sin(2 * M_PI * freq * k * t) / k;
        v[i] = static_cast<float>(s);
        acc += s * s;
    }
    const double scale = std::pow(10.0, rmsDb / 20.0) /
                         (std::sqrt(acc / double(n)) + 1e-12);
    for (auto& x : v) x = static_cast<float>(x * scale);
    return v;
}

// Gate at 48 kHz with a caller-chosen block size (multiple of 3 so the
// aligned 16 kHz decimation stays exact). vad16 is consumed in slices
// inside the gate regardless of block size.
static std::vector<float> runGate48Block(const std::vector<float>& in48, size_t block) {
    BreathGate gate(48000);
    std::vector<float> out = in48;
    std::vector<float> vad16;
    vad16.reserve(in48.size() / 3);
    for (size_t i = 0; i + 2 < in48.size(); i += 3)
        vad16.push_back((in48[i] + in48[i + 1] + in48[i + 2]) / 3.f);
    size_t vpos = 0;
    for (size_t base = 0; base < out.size(); base += block) {
        const size_t n = std::min(block, out.size() - base);
        const size_t nv = std::min(block / 3, vad16.size() - vpos);
        gate.process(out.data() + base, n, vad16.data() + vpos, nv, true, 16.f);
        vpos += nv;
    }
    return out;
}

// Per-100 ms delay-aligned window gains (dB) over [beginSec, endSec) of the
// input timeline. Returns {worst, mean}.
static void windowGains(const std::vector<float>& out, const std::vector<float>& in48,
                        double beginSec, double endSec, double& worstDb, double& meanDb) {
    const int D = 3360, W = 4800;
    worstDb = 1e9;
    meanDb = 0.0;
    int count = 0;
    for (size_t st = static_cast<size_t>(beginSec * 48000);
         st + W <= static_cast<size_t>(endSec * 48000) && st + W <= in48.size();
         st += W) {
        double ao = 0.0, ai = 0.0;
        for (int i = 0; i < W; ++i) {
            ao += double(out[st + D + i]) * out[st + D + i];
            ai += double(in48[st + i]) * in48[st + i];
        }
        if (ai < 1e-12) continue;
        const double db = 10 * std::log10((ao + 1e-12) / (ai + 1e-12));
        worstDb = std::min(worstDb, db);
        meanDb += db;
        ++count;
    }
    if (count) meanDb /= count;
}

static void checkVowel(const char* name, const std::vector<float>& in, double secs) {
    const auto gated = runGate48Block(in, 480);
    double worst = 0, mean = 0;
    windowGains(gated, in, 0.5, secs - 0.2, worst, mean);
    std::printf("vowel %-24s worst100ms %6.2f dB mean %6.2f dB\n", name, worst, mean);
    CHECK(worst > -3.0, "%s: sustained vowel attenuated, worst window %.2f dB", name, worst);
    CHECK(mean > -1.0, "%s: sustained vowel attenuated, mean %.2f dB", name, mean);
}

static void checkCloses(const char* name, const std::vector<float>& in,
                        double beginSec, double endSec) {
    const auto gated = runGate48Block(in, 480);
    double worst = 0, mean = 0;
    windowGains(gated, in, beginSec, endSec, worst, mean);
    std::printf("closes %-23s mean %6.2f dB (worst %6.2f dB) in [%.1f,%.1f)s\n",
                name, mean, worst, beginSec, endSec);
    CHECK(mean < -12.0, "%s: periodic/breath noise held open, mean %.2f dB", name, mean);
}

static void testSustainedVowelsProtected() {
    static const double kA[] = {730, 1090, 2440};
    static const double kI[] = {270, 2290, 3010};
    static const double kU[] = {300, 870, 2240};
    static const double kHum[] = {250, 600, 900};
    checkVowel("/a/ f0=120 30s", vowel48(30, 120, kA, 3), 30);
    checkVowel("/a/ f0=80 10s", vowel48(10, 80, kA, 3), 10);
    checkVowel("/a/ f0=220 10s", vowel48(10, 220, kA, 3), 10);
    checkVowel("/a/ f0=300 5s", vowel48(5, 300, kA, 3), 5);
    checkVowel("/i/ f0=220 5s", vowel48(5, 220, kI, 3), 5);
    checkVowel("/u/ f0=110 5s", vowel48(5, 110, kU, 3), 5);
    checkVowel("hum f0=110 5s", vowel48(5, 110, kHum, 3, -20, 20), 5);
    checkVowel("/a/ f0=120 -40dB 5s", vowel48(5, 120, kA, 3, -40), 5);
    checkVowel("/a/ f0=120 vib80c 5s", vowel48(5, 120, kA, 3, -20, 80), 5);
    // No vibrato at exactly 120 Hz (a mains frequency): natural jitter must
    // keep it out of the mains-lock rejection.
    checkVowel("/a/ f0=120 noVib 5s", vowel48(5, 120, kA, 3, -20, 0.0), 5);
    checkVowel("/a/ f0=100 vib35c 5s", vowel48(5, 100, kA, 3), 5);
}

static void testPeriodicNoiseStillCloses() {
    for (double freq : {220.0, 440.0}) {
        std::vector<float> v(48000 * 5);
        for (size_t i = 0; i < v.size(); ++i)
            v[i] = static_cast<float>(0.1 * std::sin(2 * M_PI * freq * double(i) / 48000.0));
        char name[32];
        std::snprintf(name, sizeof name, "pure sine %.0f", freq);
        const std::vector<float> sig = v;
        // checkCloses copies the name pointer only for the call duration.
        checkCloses(name, sig, 1.0, 4.8);
    }
    // Mains-locked stacks: rejection engages once ~1 s of rock-stable pitch
    // is measured, so judge the steady region after that.
    checkCloses("mains 100 stack", mainsStack48(6, 100), 2.0, 5.8);
    checkCloses("mains 120 stack", mainsStack48(6, 120), 2.0, 5.8);
    checkCloses("fan periodic noise", fan48(5), 1.0, 4.8);
    {
        std::vector<float> v(48000 * 5, 0.f);
        fillNoise(v, 0, v.size(), 0.1f);  // -20 dBFS RMS breath-like noise
        checkCloses("breath noise", v, 1.0, 4.8);
    }
    {
        const auto gated = runGate48Block(std::vector<float>(48000 * 2, 0.f), 480);
        float peak = 0.f;
        for (float x : gated) peak = std::max(peak, std::abs(x));
        CHECK(peak < 1e-4f, "silence must stay silent, peak %.3g", peak);
    }
}

static void testSpeechToBreathCloses() {
    static const double kA[] = {730, 1090, 2440};
    std::vector<float> in = vowel48(2, 120, kA, 3);
    std::vector<float> breath(48000 * 4, 0.f);
    fillNoise(breath, 0, breath.size(), 0.0316f);  // -30 dBFS RMS
    in.insert(in.end(), breath.begin(), breath.end());
    const auto gated = runGate48Block(in, 480);
    double worst = 0, mean = 0;
    windowGains(gated, in, 0.5, 1.9, worst, mean);
    std::printf("speech->breath vowel part worst %6.2f dB mean %6.2f dB\n", worst, mean);
    CHECK(worst > -3.0, "vowel before breath must be protected, worst %.2f dB", worst);
    // 1 s grace after the transition covers the 50 ms analysis window tail,
    // the 150 ms voiced hangover and the gain release; then it must close.
    windowGains(gated, in, 3.0, 5.8, worst, mean);
    std::printf("speech->breath breath part mean %6.2f dB\n", mean);
    CHECK(mean < -12.0, "breath after vowel must close, mean %.2f dB", mean);
}

static void testChunkBoundaries() {
    static const double kA[] = {730, 1090, 2440};
    const auto vowel = vowel48(6, 120, kA, 3);
    for (size_t block : {size_t(48), size_t(480), size_t(1440), size_t(15360)}) {
        const auto gated = runGate48Block(vowel, block);
        double worst = 0, mean = 0;
        windowGains(gated, vowel, 0.5, 5.8, worst, mean);
        std::printf("chunk block=%-6zu vowel worst100ms %6.2f dB mean %6.2f dB\n",
                    block, worst, mean);
        CHECK(worst > -3.0, "block %zu: vowel attenuated, worst %.2f dB", block, worst);
    }
    // Large blocks deliver >512 vad16 samples per call (several Silero
    // chunks per feedVad): speech must survive and the noise tail must
    // still reach the floor, i.e. no chunk probability may be dropped.
    std::vector<float> in(48000 * 3, 0.f);
    const auto sp = speech48(48000);
    std::copy(sp.begin(), sp.end(), in.begin());
    fillNoise(in, 48000, 48000 * 3, 0.0056f);
    const auto gated = runGate48Block(in, 15360);
    double worst = 0, mean = 0;
    windowGains(gated, in, 0.2, 0.9, worst, mean);
    std::printf("chunk block=15360 speech mean %6.2f dB\n", mean);
    CHECK(mean > -1.0, "large-block speech must be preserved, mean %.2f dB", mean);
    windowGains(gated, in, 1.5, 2.9, worst, mean);
    std::printf("chunk block=15360 noise-tail mean %6.2f dB\n", mean);
    CHECK(mean < -10.0, "large-block noise tail must close, mean %.2f dB", mean);
}

static void bench() {
    const auto sig = sigSine(16000 * 10, 220.0, 0.3);
    SileroVad vad;
    float p = 0.f;
    int64_t s = 0;
    const auto t0 = std::chrono::steady_clock::now();
    for (size_t i = 0; i < sig.size(); i += 160) vad.push16k(sig.data() + i, 160, p, s);
    const double sileroSec = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    // 10 s of audio at 48 kHz through the gate:
    std::vector<float> in48(480000);
    for (size_t i = 0; i < in48.size(); ++i)
        in48[i] = static_cast<float>(0.5 * std::sin(2 * M_PI * 220 * double(i) / 48000.0));
    BreathGate gate(48000);
    std::vector<float> vad16(in48.size() / 3);
    for (size_t i = 0, j = 0; i + 2 < in48.size(); i += 3, ++j)
        vad16[j] = (in48[i] + in48[i + 1] + in48[i + 2]) / 3.f;
    const auto t1 = std::chrono::steady_clock::now();
    size_t vpos = 0;
    for (size_t base = 0; base < in48.size(); base += 480) {
        gate.process(in48.data() + base, 480, vad16.data() + vpos, 160, true, 16.f);
        vpos += 160;
    }
    const double gateSec = std::chrono::duration<double>(std::chrono::steady_clock::now() - t1).count();
    std::printf("bench: silero RTF %.4f (%.1f ms per audio-sec), gate total RTF %.4f\n",
                sileroSec / 10.0, sileroSec * 100.0, gateSec / 10.0);
}

int main() {
    testSileroParity();
    testBypassParity();
    testGateAttenuatesSilenceKeepsSpeech();
    testTransitionsSmooth();
    testSustainedVowelsProtected();
    testPeriodicNoiseStillCloses();
    testSpeechToBreathCloses();
    testChunkBoundaries();
    bench();
    if (failures) {
        std::printf("%d FAILURE(S)\n", failures);
        return 1;
    }
    std::printf("all breath-gate tests passed\n");
    return 0;
}
