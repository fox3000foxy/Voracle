// Streaming validation of the exact live-path usage pattern for a
// candidate r8brain AudioResampler replacement:
//   in: 480-sample float frames (48k), out appended to a vector.
// Checks: first-output frame index, steady-state output count/frame,
// alias suppression, seam continuity, reset() behavior, allocations
// after warm-up (counted via global operator new in this TU? not
// attempted -- RSS delta used instead), CPU for the exact frame loop.
#include "CDSPResampler.h"

#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>
#include <algorithm>

static long long rssKb() {
    std::FILE *f = std::fopen("/proc/self/status", "r");
    if (!f) return -1;
    char line[256];
    long long v = -1;
    while (std::fgets(line, sizeof(line), f))
        if (std::strncmp(line, "VmRSS:", 6) == 0) { v = std::strtoll(line + 6, nullptr, 10); break; }
    std::fclose(f);
    return v;
}

// Candidate wrapper mirroring AudioResampler API (ratio-only ctor is NOT
// enough for r8brain; this prototype takes explicit rates).
struct R8Resampler {
    r8b::CDSPResampler *rs = nullptr;
    std::vector<double> chunk;
    std::vector<double> scratch;
    int rateIn = 0, rateOut = 0;
    R8Resampler(int inR, int outR, double transBand = 20.0, double atten = 100.0)
        : rateIn(inR), rateOut(outR) {
        rs = new r8b::CDSPResampler(inR, outR, 4096, transBand, atten, r8b::fprMinPhase);
        chunk.resize(4096);
    }
    ~R8Resampler() { delete rs; }
    void reset() { rs->clear(); }
    void push(const float *x, std::size_t n, std::vector<float> &out) {
        std::size_t off = 0;
        while (off < n) {
            const std::size_t m = std::min<std::size_t>(4096, n - off);
            for (std::size_t i = 0; i < m; ++i) chunk[i] = x[off + i];
            double *op = nullptr;
            const int produced = rs->process(chunk.data(), int(m), op);
            for (int i = 0; i < produced; ++i) out.push_back(float(op[i]));
            off += m;
        }
    }
    int latencyInSamples() const { return rs->getInLenBeforeOutStart(0); }
};

static double goertzel(const std::vector<float> &x, double freq, double sr, std::size_t skip,
                       std::size_t len) {
    if (x.size() < skip + len) return 0;
    const double coeff = 2 * std::cos(2 * M_PI * freq / sr);
    double s0 = 0, s1 = 0, s2 = 0;
    for (std::size_t i = skip; i < skip + len; ++i) {
        s0 = double(x[i]) + coeff * s1 - s2;
        s2 = s1; s1 = s0;
    }
    return std::sqrt(std::max(s1 * s1 + s2 * s2 - coeff * s1 * s2, 0.0)) * 2.0 / double(len);
}

int main() {
    struct Stage { const char *name; int inR, outR; };
    const Stage stages[] = {
        {"down 48k->16k", 48000, 16000},
        {"up 24k->48k", 24000, 48000},
        {"breathDown 48k->16k", 48000, 16000},
        {"captureRate 44.1k->48k (if used)", 44100, 48000},
        {"playRate 48k->44.1k (if used)", 48000, 44100},
    };
    std::printf("RSS start=%lld KiB\n", rssKb());
    for (auto &st : stages) {
        R8Resampler r(st.inR, st.outR);
        const double ratio = double(st.outR) / st.inR;
        std::vector<float> out;
        std::vector<float> frame(480);
        int firstOutFrame = -1;
        std::size_t minOut = ~std::size_t(0), maxOut = 0;
        const int frames = 1000;  // 1000 * 480 in-samples
        for (int f = 0; f < frames; ++f) {
            const double freq = (st.inR == 48000 ? 12000.0 : 3000.0);
            for (std::size_t i = 0; i < 480; ++i)
                frame[i] = float(0.8 * std::sin(2 * M_PI * freq * double(f * 480 + i) / st.inR));
            const std::size_t before = out.size();
            r.push(frame.data(), 480, out);
            const std::size_t made = out.size() - before;
            if (made > 0 && firstOutFrame < 0) firstOutFrame = f;
            if (f >= 100) { minOut = std::min(minOut, made); maxOut = std::max(maxOut, made); }
        }
        const double expectedPerFrame = 480.0 * ratio;
        const double aliasFreq = (st.outR == 16000) ? 4000.0 : 20000.0;
        const double aliasDb = 20 * std::log10(
            goertzel(out, aliasFreq, st.outR, 4800, 4800) / 0.8 + 1e-12);
        // seam check: P95 2nd-diff at frame seams vs mid-frame
        std::vector<double> seam, mid;
        const std::size_t per = std::max<std::size_t>(1, std::size_t(std::round(expectedPerFrame)));
        for (std::size_t i = 4800; i + 1 < out.size() && i < 4800 + 100000; ++i) {
            const double d2 = std::abs(double(out[i + 1]) - 2 * double(out[i]) + double(out[i - 1]));
            if (i % per == 0) seam.push_back(d2);
            else if (i % per == per / 2) mid.push_back(d2);
        }
        auto p95 = [](std::vector<double> v) {
            if (v.empty()) return 0.0;
            std::sort(v.begin(), v.end());
            return v[std::size_t(v.size() * 0.95)];
        };
        const double seamRatio = p95(seam) / std::max(p95(mid), 1e-12);
        // reset() sanity: after clear, first output must again be delayed
        // by ~latencyInSamples (no stale state smearing).
        r.reset();
        std::vector<float> out2;
        int firstAfterReset = -1;
        for (int f = 0; f < 5; ++f) {
            const std::size_t before = out2.size();
            r.push(frame.data(), 480, out2);
            if (out2.size() > before && firstAfterReset < 0) firstAfterReset = f;
        }
        std::printf("%-30s latency=%4d in-smp (%.2fms) firstOutFrame=%d out/frame[min=%zu max=%zu exp=%.0f] alias=%.1fdB seam=%.2f resetFirst=%d RSS=%lld\n",
                    st.name, r.latencyInSamples(), r.latencyInSamples() * 1000.0 / st.inR,
                    firstOutFrame, minOut, maxOut, expectedPerFrame, aliasDb, seamRatio,
                    firstAfterReset, rssKb());
    }
    // RSS after all instances destroyed (filters cached globally? release check)
    std::printf("RSS end=%lld KiB\n", rssKb());
    return 0;
}
