#pragma once
#include "model_common.hpp"
struct N {
    int n;
    V w, b;
    N(std::istream &f, int n) : n(n), w(read(f, n)), b(read(f, n)) {}
    void inplace(V &x) {
        float m = std::accumulate(x.begin(), x.end(), 0.f) / n, s = 0;
        for (float v : x)
            s += (v - m) * (v - m);
        s = 1 / std::sqrt(s / n + 1e-5f);
        for (int i = 0; i < n; i++)
            x[i] = (x[i] - m) * s * w[i] + b[i];
    }
};
inline beatrice::Causal pc(std::istream &f, int k, int g, int d) {
    auto w = read(f, 192 * (192 / g) * k);
    auto b = read(f, 192);
    return {192, 192, k, 1, g, d, std::move(w), std::move(b)};
}
struct PB {
    beatrice::Causal dw;
    N norm;
    Linear p1, p2;
    V gamma, scale, sc;
    V a, y, b;
    PB(std::istream &f)
        : dw(pc(f, 33, 192, 0)), norm(f, 192), p1(f, 192, 384), p2(f, 384, 192),
          gamma(read(f, 192)), scale(read(f, 1)), sc(read(f, 2)) {}
    void run(V &x) {
        a = x;
        y.resize(192);
        for (auto &v : a)
            v *= sc[0];
        dw.push(a.data(), y.data());
        norm.inplace(y);
        p1.runInto(y, b);
        for (auto &v : b)
            v = gelu(v);
        p2.runInto(b, a);
        for (int i = 0; i < 192; i++)
            x[i] += a[i] * gamma[i] * scale[0] * sc[1];
    }
};

struct PitchEngine {
    Linear a0, a1, b0, b1;
    beatrice::Causal emb;
    N en;
    std::vector<PB> blocks;
    N fin;
    Linear head;
    V cs, sn, pr, pi, energyCos = V(560);
    V x = V(192), y = V(192), a = V(192), b = V(256), tmpA, tmpB;
    static std::vector<PB> load(std::istream &f) {
        std::vector<PB> b;
        for (int i = 0; i < 9; i++)
            b.emplace_back(f);
        return b;
    }
    PitchEngine(std::istream &f)
        : a0(f, 192, 192), a1(f, 192, 192), b0(f, 256, 192), b1(f, 192, 192), emb(pc(f, 3, 1, 1)),
          en(f, 192), blocks(load(f)), fin(f, 192), head(f, 192, 448), cs(64 * 560), sn(cs.size()),
          pr(64), pi(64) {
        for (int k = 0; k < 64; k++)
            for (int j = 0; j < 560; j++) {
                double p = 6.283185307179586 * k * j / 560;
                cs[k * 560 + j] = cos(p);
                sn[k * 560 + j] = -sin(p);
            }
        for (int j = 0; j < 560; ++j)
            energyCos[j] = cosf(3.14159265359f * (j - 279.5f) / 560);
    }
    bool run(const float *w, V &logits) {
        std::fill(x.begin(), x.end(), 0.f);
        if (w) {
            b.resize(256);
            for (int k = 0; k < 64; k++) {
                float r = 0, i = 0;
                for (int j = 0; j < 560; j++) {
                    r += w[j] * cs[k * 560 + j];
                    i += w[j] * sn[k * 560 + j];
                }
                a[k] = log10f(sqrtf(r * r + i * i) + 1e-5f);
                float dr = r * pr[k] + i * pi[k], di = i * pr[k] - r * pi[k],
                      d = sqrtf(dr * dr + di * di) + 1e-5f;
                a[k + 64] = dr / d;
                a[k + 128] = di / d;
                pr[k] = r;
                pi[k] = i;
            }
            for (int k = 0; k < 256; k++) {
                float s = 0;
                for (int j = 0; j < 304; j++) {
                    float d = w[256 + j] - w[255 - k + j];
                    s += d * d;
                }
                b[k] = sqrtf(s * 2 / 304);
            }
            a0.runInto(a, tmpA);
            b0.runInto(b, tmpB);
            for (auto &v : tmpA)
                v = gelu(v);
            for (auto &v : tmpB)
                v = gelu(v);
            a1.runInto(tmpA, a);
            b1.runInto(tmpB, b);
            for (int j = 0; j < 192; j++)
                x[j] = gelu(a[j] + b[j]);
        }
        if (!emb.push(x.data(), y.data()))
            return false;
        x = y;
        en.inplace(x);
        for (auto &b : blocks)
            b.run(x);
        fin.inplace(x);
        head.runInto(x, logits);
        return true;
    }
};
