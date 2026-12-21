// r8brain low-latency exploration vs libsamplerate, streaming in
// 480-sample (10ms @48k) input chunks exactly like the live path.
// Configs: default Resampler24 (lin, tb2, att180), widened transition
// (tb 10/20/30 linear), min-phase (tb 2/10/20), min-phase lower atten.
// Metrics per ratio: getInLenBeforeOutStart latency (ms), first-output
// input position (ms), CPU ms/s streamed, alias/image dB, THD proxy,
// boundary discontinuity (max |2nd diff| at chunk seams vs mid-frame).
#include <samplerate.h>
#include "CDSPResampler.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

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

static std::vector<float> sine(double freq, double sr, std::size_t n, double amp = 0.8) {
    std::vector<float> x(n);
    for (std::size_t i = 0; i < n; ++i) x[i] = float(amp * std::sin(2 * M_PI * freq * double(i) / sr));
    return x;
}

static double goertzel(const std::vector<float> &x, double freq, double sr, std::size_t skip,
                       std::size_t len) {
    if (x.size() < skip + len) return 0;
    const double w = 2 * M_PI * freq / sr;
    const double coeff = 2 * std::cos(w);
    double s0 = 0, s1 = 0, s2 = 0;
    for (std::size_t i = skip; i < skip + len; ++i) {
        s0 = double(x[i]) + coeff * s1 - s2;
        s2 = s1; s1 = s0;
    }
    return std::sqrt(std::max(s1 * s1 + s2 * s2 - coeff * s1 * s2, 0.0)) * 2.0 / double(len);
}

// --- streaming libsamplerate (480-in chunks, complete consumption) ---
static std::vector<float> viaLib(const std::vector<float> &in, double ratio) {
    int err = 0;
    SRC_STATE *st = src_new(SRC_SINC_FASTEST, 1, &err);
    std::vector<float> out;
    out.reserve(std::size_t(in.size() * ratio) + 65536);
    std::array<float, 4096> buf;
    long long firstOutAt = -1;
    for (std::size_t off = 0; off < in.size();) {
        const std::size_t n = std::min<std::size_t>(480, in.size() - off);
        std::size_t used = 0;
        while (used < n) {
            SRC_DATA d{};
            d.data_in = const_cast<float *>(in.data() + off + used);
            d.input_frames = long(n - used);
            d.data_out = buf.data(); d.output_frames = long(buf.size()); d.src_ratio = ratio;
            if (src_process(st, &d) != 0) break;
            if (d.output_frames_gen > 0 && firstOutAt < 0) firstOutAt = static_cast<long long>(off);
            out.insert(out.end(), buf.begin(), buf.begin() + d.output_frames_gen);
            used += std::size_t(d.input_frames_used);
            if (d.input_frames_used == 0 && d.output_frames_gen == 0) break;
        }
        off += n;
    }
    for (int k = 0; k < 64; ++k) {
        SRC_DATA d{};
        d.data_in = in.data(); d.input_frames = 0;
        d.data_out = buf.data(); d.output_frames = long(buf.size()); d.src_ratio = ratio;
        src_process(st, &d);
        if (!d.output_frames_gen) break;
        out.insert(out.end(), buf.begin(), buf.begin() + d.output_frames_gen);
    }
    src_delete(st);
    (void)firstOutAt;
    return out;
}

// --- streaming r8brain with explicit config ---
struct R8Cfg { double transBand; double atten; r8b::EDSPFilterPhaseResponse phase; const char *label; };
static std::vector<float> viaR8(const std::vector<float> &in, int rateIn, int rateOut, const R8Cfg &cfg,
                                int *firstOutInSamples, int *declaredLatency) {
    r8b::CDSPResampler rs(rateIn, rateOut, 480, cfg.transBand, cfg.atten, cfg.phase);
    if (firstOutInSamples) *firstOutInSamples = rs.getInLenBeforeOutStart(0);
    if (declaredLatency) *declaredLatency = rs.getLatency();
    std::vector<float> out;
    out.reserve(std::size_t(double(in.size()) * rateOut / rateIn) + 8192);
    std::vector<double> chunk(480);
    for (std::size_t off = 0; off < in.size(); off += 480) {
        const std::size_t n = std::min<std::size_t>(480, in.size() - off);
        for (std::size_t i = 0; i < n; ++i) chunk[i] = in[off + i];
        double *op = nullptr;
        const int produced = rs.process(chunk.data(), int(n), op);
        for (int i = 0; i < produced; ++i) out.push_back(float(op[i]));
    }
    const int lat = rs.getLatency();
    std::vector<double> zeros(std::size_t(std::max(lat, 1)) + 960, 0.0);
    for (std::size_t off = 0; off < zeros.size(); off += 480) {
        const std::size_t n = std::min<std::size_t>(480, zeros.size() - off);
        double *op = nullptr;
        const int produced = rs.process(zeros.data() + off, int(n), op);
        for (int i = 0; i < produced; ++i) out.push_back(float(op[i]));
    }
    return out;
}

// Boundary discontinuity: second-difference spikes near chunk seams
// (output positions that are multiples of out-per-480-in), vs median.
static double seamSpike(const std::vector<float> &y, double ratio) {
    // Ratio of P95 2nd-difference at chunk seams vs P95 mid-frame, after a
    // 1 s-equivalent skip (filter transient excluded). ~1 = seamless.
    const std::size_t per = std::max<std::size_t>(1, std::size_t(std::round(480.0 * ratio)));
    const std::size_t skip = std::size_t(48000 * ratio);
    std::vector<double> seam, mid;
    for (std::size_t i = std::max<std::size_t>(skip, 2); i + 1 < y.size() && i < skip + 200000; ++i) {
        const double d2 = std::abs(double(y[i + 1]) - 2 * double(y[i]) + double(y[i - 1]));
        if (i % per == 0) seam.push_back(d2);
        else if (i % per == per / 2) mid.push_back(d2);
    }
    auto p95 = [](std::vector<double> v) {
        if (v.empty()) return 0.0;
        std::sort(v.begin(), v.end());
        return v[std::size_t(v.size() * 0.95)];
    };
    return p95(seam) / std::max(p95(mid), 1e-12);
}

struct Case { int in, out; const char *name; };
static const Case cases[] = {
    {48000, 16000, "48k->16k"}, {24000, 48000, "24k->48k"}, {16000, 48000, "16k->48k"},
    {44100, 48000, "44.1k->48k"}, {48000, 44100, "48k->44.1k"}, {48000, 96000, "48k->96k"},
};

int main() {
    const R8Cfg cfgs[] = {
        {2.0, 180.15, r8b::fprLinearPhase, "lin tb2 a180 (default24)"},
        {10.0, 180.15, r8b::fprLinearPhase, "lin tb10 a180"},
        {20.0, 180.15, r8b::fprLinearPhase, "lin tb20 a180"},
        {2.0, 180.15, r8b::fprMinPhase, "min tb2 a180"},
        {10.0, 180.15, r8b::fprMinPhase, "min tb10 a180"},
        {20.0, 180.15, r8b::fprMinPhase, "min tb20 a180"},
        {10.0, 100.0, r8b::fprMinPhase, "min tb10 a100"},
        {20.0, 100.0, r8b::fprMinPhase, "min tb20 a100"},
    };
    std::printf("RSS start=%lld KiB\n", rssKb());
    for (auto &c : cases) {
        const double ratio = double(c.out) / c.in;
        std::printf("\n=== %s (ratio %.4f) ===\n", c.name, ratio);
        // libsamplerate baseline latency via impulse centroid approx:
        // (documented ~0 for FASTEST; measure first-output instead below)
        const auto in997 = sine(997, c.in, 480000);
        const auto in12k = sine(12000, c.in, 48000 * 2);
        auto timed = [&](auto &&fn) {
            double best = 1e30;
            for (int r = 0; r < 3; ++r) {
                const auto t0 = std::chrono::steady_clock::now();
                auto o = fn();
                best = std::min(best, std::chrono::duration<double, std::milli>(
                                          std::chrono::steady_clock::now() - t0)
                                          .count() /
                                          10.0);
                (void)o;
            }
            return best;
        };
        {
            const double cpuLib = timed([&] { return viaLib(in997, ratio); });
            auto o = viaLib(in997, ratio);
            const double aErr = std::abs(goertzel(o, 997, c.out, 4800, 4800) - 0.8);
            auto oa = (c.in == 48000 && c.out == 16000) ? viaLib(in12k, ratio) : viaLib(sine(12000, c.in, 96000), ratio);
            const double aliasFreq = (ratio > 0.5 && ratio < 2.0) ? 20000.0 : std::abs(12000.0 - c.out);
            const double alias = 20 * std::log10(goertzel(oa, aliasFreq, c.out, 4800, 4800) / 0.8 + 1e-12);
            std::printf("libsamplerate        cpu=%6.2fms/s ampErr=%.5f alias12k=%.1fdB seamRatio=%.2f RSS=%lld\n",
                        cpuLib, aErr, alias, seamSpike(oa, ratio), rssKb());
        }
        for (auto &cfg : cfgs) {
            int firstIn = -1, declared = -1;
            const double cpu = timed([&] { return viaR8(in997, c.in, c.out, cfg, nullptr, nullptr); });
            auto o = viaR8(in997, c.in, c.out, cfg, &firstIn, &declared);
            const double aErr = std::abs(goertzel(o, 997, c.out, 4800, 4800) - 0.8);
            auto inA = sine(12000, c.in, 96000);
            auto oa = viaR8(inA, c.in, c.out, cfg, nullptr, nullptr);
            const double aliasFreq = (ratio > 0.5 && ratio < 2.0) ? 20000.0 : std::abs(12000.0 - c.out);
            const double alias = 20 * std::log10(goertzel(oa, aliasFreq, c.out, 4800, 4800) / 0.8 + 1e-12);
            const double latMs = firstIn * 1000.0 / c.in;
            std::printf("%-24s cpu=%6.2fms/s lat=%6.2fms ampErr=%.5f alias12k=%6.1fdB seam=%.2f RSS=%lld\n",
                        cfg.label, cpu, latMs, aErr, alias, seamSpike(oa, ratio), rssKb());
        }
    }
    std::printf("RSS end=%lld KiB\n", rssKb());
    return 0;
}
