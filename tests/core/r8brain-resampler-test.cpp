// Equivalence test for the r8brain AudioResampler wrapper
// (core/audio-queue.hpp, VORACLE_R8BRAIN_FIXED build) at the
// tuned live-path configurations, so a future filter/version change fails
// loudly instead of silently degrading audio:
//   * first output within the first frame (latency <= 144 in-samples @48k
//     for 48->16k, i.e. no multi-frame startup stall);
//   * steady-state production exactly 160 out / 480 in for 48->16k;
//   * alias suppression at 4 kHz below -110 dB for a 12 kHz input tone;
//   * sample continuity across frame seams (no clicks);
//   * reset() returns to first-frame behavior (no stale smearing).
#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#endif
#include "audio-queue.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <iostream>
#include <vector>

static constexpr double kPi = 3.14159265358979323846;

static int failures = 0;
static void check(bool cond, const char *what) {
    if (!cond) {
        std::cerr << "FAIL: " << what << "\n";
        ++failures;
    } else {
        std::cout << "ok: " << what << "\n";
    }
}

static double goertzelDb(const std::vector<float> &x, double freq, double sr, std::size_t skip,
                         std::size_t len) {
    if (x.size() < skip + len) return 0;
    const double coeff = 2 * std::cos(2 * kPi * freq / sr);
    double s0 = 0, s1 = 0, s2 = 0;
    for (std::size_t i = skip; i < skip + len; ++i) {
        s0 = double(x[i]) + coeff * s1 - s2;
        s2 = s1; s1 = s0;
    }
    const double amp = std::sqrt(std::max(s1 * s1 + s2 * s2 - coeff * s1 * s2, 0.0)) * 2.0 /
                       double(len);
    return 20 * std::log10(amp / 0.8 + 1e-12);
}

static std::vector<float> tone(double freq, double sr, std::size_t n) {
    std::vector<float> x(n);
    for (std::size_t i = 0; i < n; ++i) x[i] = float(0.8 * std::sin(2 * kPi * freq * double(i) / sr));
    return x;
}

int main() {
#if defined(VORACLE_R8BRAIN_FIXED)
    // 48k -> 16k down stage (the CPU-critical one).
    {
        auto rs = AudioResampler::down48to16();
        const int lat = rs.latencySamples();
        check(lat >= 0 && lat <= 200, "r8 down: latency <= 200 in-samples (~4ms)");
        const auto in = tone(12000, 48000, 48000 * 2);
        std::vector<float> out;
        int firstFrame = -1;
        std::size_t steadyMade = 0;
        for (std::size_t off = 0; off < in.size(); off += 480) {
            const std::size_t before = out.size();
            rs.push(in.data() + off, 480, out);
            if (out.size() > before && firstFrame < 0) firstFrame = int(off / 480);
            if (off / 480 == 100) steadyMade = out.size() - before;
        }
        check(firstFrame == 0, "r8 down: first output in frame 0");
        // Frame 0 is filter priming (112 of 160 output samples); steady
        // state must be exactly 160 out per 480 in.
        check(steadyMade == 160, "r8 down: steady state 160 out / 480 in");
        const double aliasDb = goertzelDb(out, 4000, 16000, 4800, 4800);
        check(aliasDb < -110.0, "r8 down: 12kHz alias at 4kHz below -110 dB");
        // continuity: no clicks (2nd-diff spikes) in steady state
        double worst = 0;
        for (std::size_t i = 4800; i + 1 < out.size() && i < 4800 + 16000; ++i)
            worst = std::max(worst, std::abs(double(out[i + 1]) - 2 * double(out[i]) + double(out[i - 1])));
        check(worst < 0.05, "r8 down: no seam clicks in steady state");
        // reset() must restore priming behavior (112 out on frame 0 for
        // this configuration), not steady-state 160.
        rs.reset();
        std::vector<float> out2;
        rs.push(in.data(), 480, out2);
        check(out2.size() == 112, "r8 down: reset() restores priming production (112)");
    }
    // 24k -> 48k up stage.
    {
        auto rs = AudioResampler::up24to48();
        check(rs.latencySamples() <= 200, "r8 up: latency <= 200 in-samples");
        const auto in = tone(3000, 24000, 24000 * 2);
        std::vector<float> out;
        rs.push(in.data(), 480, out);
        // Frame 0 is priming (779 of 960 output samples).
        check(out.size() == 779, "r8 up: frame 0 priming produces 779 out");
        for (std::size_t off = 480; off < in.size(); off += 480) rs.push(in.data() + off, 480, out);
        const double imgDb = goertzelDb(out, 21000, 48000, 4800, 4800);
        check(imgDb < -110.0, "r8 up: 3kHz image at 21kHz below -110 dB");
    }
#else
    std::printf("skip: built without VORACLE_R8BRAIN_FIXED (libsamplerate path)\n");
#endif
    std::printf("%s\n", failures ? "FAILURES" : "ALL OK");
    return failures != 0;
}
