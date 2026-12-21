#pragma once
#include "model_common.hpp"
#include "vocoder.hpp"
struct FFT {
    int n;
    V time;
    std::vector<std::complex<float>> freq;
    FFT(int n) : n(n), time(n), freq(n / 2 + 1) {}
    void forward(const V &x) {
        std::fill(time.begin(), time.end(), 0);
        std::copy(x.begin(), x.end(), time.begin());
        pocketfft::r2c<float>({size_t(n)}, {sizeof(float)}, {sizeof(std::complex<float>)},
                              size_t(0), true, time.data(), freq.data(), 1.f, 1);
    }
    void inverse() {
        pocketfft::c2r<float>({size_t(n)}, {sizeof(std::complex<float>)}, {sizeof(float)},
                              size_t(0), false, freq.data(), time.data(), 1.f / n, 1);
    }
};
struct Synth {
    FFT ir{512}, noisefft{480}, filter{768};
    V periodic = V(752), ap = V(480), post = V(768), noise = V(240), window, exc = V(480),
      x = V(240), filterInput = V(512), hann = V(480), out;
    std::vector<std::complex<float>> h = std::vector<std::complex<float>>(385);
    double phase = .25;
    std::mt19937 rng{42};
    std::uniform_real_distribution<float> rand{-.5f, .5f};
    Synth(V w) : window(std::move(w)) {
        for (int k = 0; k < 480; ++k)
            hann[k] = .5f - .5f * cosf(6.28318530718f * k / 480);
        for (auto &a : noise)
            a = rand(rng);
    }
    V run(const V &a, const V &b, const V &c, float f0, float next) {
        for (int j = 0; j < 240; j++) {
            double inc = (j == 239 ? next : f0) / 24000., p = phase + inc;
            if (p >= 1) {
                float frac = (1 - phase) / inc;
                for (int k = 0; k <= 256; k++) {
                    float ang = (k == 0 || k == 256 ? 0 : a[256 + k]) +
                                (k % 2 ? 3.14159265359f : 0) - 6.28318530718f * k * frac / 512;
                    ir.freq[k] = std::polar(expf(a[k]), ang);
                }
                ir.inverse();
                for (int k = 0; k < 512; k++)
                    periodic[j + k] += ir.time[k] * window[k];
            }
            phase = p - floor(p);
        }
        std::copy(noise.begin(), noise.end(), exc.begin());
        for (auto &v : noise)
            v = rand(rng);
        std::copy(noise.begin(), noise.end(), exc.begin() + 240);
        noisefft.forward(exc);
        noisefft.freq[0] = 0;
        for (int k = 1; k <= 240; k++)
            noisefft.freq[k] *= b[k - 1];
        noisefft.inverse();
        for (int k = 0; k < 480; k++)
            ap[k] += noisefft.time[k] * hann[k];
        filterInput = c;
        filterInput[0] += 1;
        filter.forward(filterInput);
        h = filter.freq;
        for (int k = 0; k < 240; k++)
            x[k] = periodic[k] + ap[k];
        filter.forward(x);
        for (int k = 0; k <= 384; k++)
            filter.freq[k] *= h[k];
        filter.inverse();
        for (int k = 0; k < 768; k++)
            post[k] += filter.time[k];
        out.assign(post.begin(), post.begin() + 240);
        for (auto *v : {&periodic, &ap, &post}) {
            std::move(v->begin() + 240, v->end(), v->begin());
            std::fill(v->end() - 240, v->end(), 0);
        }
        return out;
    }
};
