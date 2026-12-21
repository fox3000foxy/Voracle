// Real-library resampler bench: libsamplerate (SRC_SINC_FASTEST, current)
// vs SpeexDSP resampler (quality 10) vs r8brain CDSPResampler24 (actual
// upstream sources, compiled in). Identical inputs/metrics as the first
// evaluation: passband amplitude error, alias/image suppression, CPU.
#include <samplerate.h>
#include <speex/speex_resampler.h>
#include "CDSPResampler.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

static double goertzel(const std::vector<float> &x, double freq, double sr, std::size_t skip) {
    if (x.size() <= skip + 4800) return 0;
    const double w = 2 * M_PI * freq / sr;
    const double cw = std::cos(w), coeff = 2 * cw;
    double s0 = 0, s1 = 0, s2 = 0;
    for (std::size_t i = skip; i < skip + 4800; ++i) {
        const double v = x[i];
        s0 = v + coeff * s1 - s2;
        s2 = s1; s1 = s0;
    }
    const double power = s1 * s1 + s2 * s2 - coeff * s1 * s2;
    return std::sqrt(std::max(power, 0.0)) * 2.0 / 4800.0;
}

static std::vector<float> sine(double freq, double sr, std::size_t n, double amp = 0.8) {
    std::vector<float> x(n);
    for (std::size_t i = 0; i < n; ++i) x[i] = float(amp * std::sin(2 * M_PI * freq * double(i) / sr));
    return x;
}

static std::vector<float> viaLib(const std::vector<float> &in, double ratio, int conv) {
    int err = 0;
    SRC_STATE *st = src_new(conv, 1, &err);
    std::vector<float> out;
    out.reserve(std::size_t(in.size() * ratio) + 65536);
    std::array<float, 4096> buf;
    for (std::size_t off = 0; off < in.size();) {
        const std::size_t n = std::min<std::size_t>(480, in.size() - off);
        std::size_t used = 0;
        while (used < n) {
            SRC_DATA d{};
            d.data_in = const_cast<float *>(in.data() + off + used);
            d.input_frames = long(n - used);
            d.data_out = buf.data();
            d.output_frames = long(buf.size());
            d.src_ratio = ratio;
            if (src_process(st, &d) != 0) break;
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
        if (d.output_frames_gen == 0) break;
        out.insert(out.end(), buf.begin(), buf.begin() + d.output_frames_gen);
    }
    src_delete(st);
    return out;
}

static std::vector<float> viaSpeex(const std::vector<float> &in, int rateIn, int rateOut) {
    int err = 0;
    SpeexResamplerState *st = speex_resampler_init(1, spx_uint32_t(rateIn), spx_uint32_t(rateOut), 10, &err);
    std::vector<float> out;
    out.reserve(std::size_t(double(in.size()) * rateOut / rateIn) + 4096);
    std::array<float, 16384> buf;
    for (std::size_t off = 0; off < in.size();) {
        const std::size_t n = std::min<std::size_t>(480, in.size() - off);
        spx_uint32_t inLen = spx_uint32_t(n), outLen = spx_uint32_t(buf.size());
        speex_resampler_process_float(st, 0, in.data() + off, &inLen, buf.data(), &outLen);
        out.insert(out.end(), buf.begin(), buf.begin() + outLen);
        off += n;
        if (inLen == 0) break;
    }
    speex_resampler_destroy(st);
    return out;
}

static std::vector<float> viaR8(const std::vector<float> &in, int rateIn, int rateOut) {
    // r8brain works in double; feed whole signal in 480-sample chunks
    // through CDSPResampler24 (latency compensated by skipping getLatency
    // samples at quality-measurement time via the same 4800 skip).
    r8b::CDSPResampler24 rs(rateIn, rateOut, 480);
    std::vector<float> out;
    out.reserve(std::size_t(double(in.size()) * rateOut / rateIn) + 4096);
    std::vector<double> chunk(480);
    for (std::size_t off = 0; off < in.size(); off += 480) {
        const std::size_t n = std::min<std::size_t>(480, in.size() - off);
        for (std::size_t i = 0; i < n; ++i) chunk[i] = in[off + i];
        double *op = nullptr;
        const int produced = rs.process(chunk.data(), int(n), op);
        for (int i = 0; i < produced; ++i) out.push_back(float(op[i]));
    }
    // flush with zeros (2x latency worth)
    const int lat = rs.getLatency();
    std::vector<double> zeros(std::size_t(lat) + 480, 0.0);
    for (std::size_t off = 0; off < zeros.size(); off += 480) {
        const std::size_t n = std::min<std::size_t>(480, zeros.size() - off);
        double *op = nullptr;
        const int produced = rs.process(zeros.data() + off, int(n), op);
        for (int i = 0; i < produced; ++i) out.push_back(float(op[i]));
    }
    return out;
}

struct Case { const char *name; int rateIn, rateOut; };
static const Case cases[] = {
    {"48k->16k (1/3)", 48000, 16000},
    {"16k->48k (x3)", 16000, 48000},
    {"24k->48k (x2)", 24000, 48000},
    {"44.1k->48k", 44100, 48000},
    {"48k->44.1k", 48000, 44100},
};

int main() {
    std::printf("libsamplerate=%s speex(10) r8brain24\n", src_get_version());
    std::printf("=== passband amplitude error @997Hz (skip 4800) ===\n");
    for (auto &c : cases) {
        const auto in = sine(997, c.rateIn, 48000);
        const double ratio = double(c.rateOut) / c.rateIn;
        auto lib = viaLib(in, ratio, SRC_SINC_FASTEST);
        auto spx = viaSpeex(in, c.rateIn, c.rateOut);
        auto r8 = viaR8(in, c.rateIn, c.rateOut);
        auto err = [](const std::vector<float> &o, double sr) {
            return std::abs(goertzel(o, 997, sr, 4800) - 0.8);
        };
        std::printf("%-18s lib=%.5f speex=%.5f r8=%.5f  (lens %zu/%zu/%zu)\n",
                    c.name, err(lib, c.rateOut), err(spx, c.rateOut), err(r8, c.rateOut),
                    lib.size(), spx.size(), r8.size());
    }
    std::printf("=== alias 20k@48k ->16k (4kHz image, dB rel 0.8) ===\n");
    {
        const auto in = sine(20000, 48000, 48000);
        auto lib = viaLib(in, 1.0 / 3, SRC_SINC_FASTEST);
        auto spx = viaSpeex(in, 48000, 16000);
        auto r8 = viaR8(in, 48000, 16000);
        auto db = [](double a) { return 20 * std::log10(a / 0.8 + 1e-12); };
        std::printf("lib=%.2f speex=%.2f r8=%.2f\n", db(goertzel(lib, 4000, 16000, 4800)),
                    db(goertzel(spx, 4000, 16000, 4800)), db(goertzel(r8, 4000, 16000, 4800)));
        const auto in12 = sine(12000, 48000, 48000);
        auto lib12 = viaLib(in12, 1.0 / 3, SRC_SINC_FASTEST);
        auto spx12 = viaSpeex(in12, 48000, 16000);
        auto r812 = viaR8(in12, 48000, 16000);
        std::printf("12k->4k: lib=%.2f speex=%.2f r8=%.2f\n", db(goertzel(lib12, 4000, 16000, 4800)),
                    db(goertzel(spx12, 4000, 16000, 4800)), db(goertzel(r812, 4000, 16000, 4800)));
    }
    std::printf("=== image 3k@16k ->48k (13kHz image, dB rel 0.8) ===\n");
    {
        const auto in = sine(3000, 16000, 16000);
        auto lib = viaLib(in, 3.0, SRC_SINC_FASTEST);
        auto spx = viaSpeex(in, 16000, 48000);
        auto r8 = viaR8(in, 16000, 48000);
        auto db = [](double a) { return 20 * std::log10(a / 0.8 + 1e-12); };
        std::printf("lib=%.2f speex=%.2f r8=%.2f\n", db(goertzel(lib, 13000, 48000, 4800)),
                    db(goertzel(spx, 13000, 48000, 4800)), db(goertzel(r8, 13000, 48000, 4800)));
    }
    std::printf("=== CPU: 10s audio, ms per 1s audio (min of 3) ===\n");
    for (auto &c : cases) {
        const auto in = sine(997, c.rateIn, std::size_t(c.rateIn) * 10);
        const double ratio = double(c.rateOut) / c.rateIn;
        double bLib = 1e30, bSpx = 1e30, bR8 = 1e30;
        for (int rep = 0; rep < 3; ++rep) {
            auto t0 = std::chrono::steady_clock::now();
            auto o1 = viaLib(in, ratio, SRC_SINC_FASTEST);
            bLib = std::min(bLib, std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count() / 10.0);
            t0 = std::chrono::steady_clock::now();
            auto o2 = viaSpeex(in, c.rateIn, c.rateOut);
            bSpx = std::min(bSpx, std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count() / 10.0);
            t0 = std::chrono::steady_clock::now();
            auto o3 = viaR8(in, c.rateIn, c.rateOut);
            bR8 = std::min(bR8, std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count() / 10.0);
            if (o1.empty() || o2.empty() || o3.empty()) std::printf("EMPTY OUTPUT\n");
        }
        std::printf("%-18s lib=%.2f speex=%.2f r8=%.2f ms/s\n", c.name, bLib, bSpx, bR8);
    }
    return 0;
}
