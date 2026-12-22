#pragma once
#include "model_common.hpp"
#ifndef POCKETFFT_CACHE_SIZE
#define POCKETFFT_CACHE_SIZE 4
#endif
#include "pocketfft_hdronly.h"
#include <complex>
#include <random>
struct VN {
    V w, b;
    bool identity;
    VN(std::istream &f, bool id) : w(read(f, 256)), b(read(f, 256)), identity(id) {}
    void inplace(V &x) {
        if (identity)
            return;
        float m = std::accumulate(x.begin(), x.end(), 0.f) / 256, s = 0;
        for (float v : x)
            s += (v - m) * (v - m);
        s = 1 / std::sqrt(s / 256 + 1e-5f);
        for (int i = 0; i < 256; i++)
            x[i] = (x[i] - m) * s * w[i] + b[i];
    }
};
inline float silu(float x) { return x / (1 + expf(-x)); }
inline beatrice::Causal vc(std::istream &f, int k, int g, int d) {
    auto w = read(f, 256 * (256 / g) * k);
    auto b = read(f, 256);
    return {256, 256, k, 1, g, d, std::move(w), std::move(b)};
}
struct Cross {
    VN n;
    Linear q, o;
    V kv, a = V(128), y = V(128), s = V(384), normalized = V(256);
    Cross(std::istream &f) : n(f, false), q(f, 256, 128), o(f, 128, 256), kv(read(f, 384 * 256)) {
        // Repack static KV from [t][head*32] to [head][t][32] once at load:
        // each head then streams one contiguous block per frame. The
        // per-dot accumulation order is unchanged.
        V packed(384 * 256);
        for (int t = 0; t < 384; ++t)
            for (int part = 0; part < 2; ++part)
                for (int h = 0; h < 4; ++h)
                    std::copy_n(kv.data() + t * 256 + part * 128 + h * 32, 32,
                                packed.data() + (part * 4 + h) * 384 * 32 + t * 32);
        kv.swap(packed);
    }
    V outScratch;
    void runInto(const V &x, V &out) {
        normalized = x;
        n.inplace(normalized);
        q.runInto(normalized, a);
        std::fill(y.begin(), y.end(), 0.f);
        for (int h = 0; h < 4; h++) {
            const float *kh = kv.data() + h * 384 * 32;
            const float *vh = kv.data() + (4 + h) * 384 * 32;
            const float *qh = a.data() + h * 32;
            float mx = -INFINITY;
            for (int t = 0; t < 384; t++) {
                const float *kt = kh + t * 32;
                float z = 0;
                for (int j = 0; j < 32; j++)
                    z += qh[j] * kt[j];
                s[t] = z / std::sqrt(32.f);
                mx = std::max(mx, s[t]);
            }
            float sum = 0;
            for (auto &z : s) {
                z = expf(z - mx);
                sum += z;
            }
            float *dst = y.data() + h * 32;
            for (int t = 0; t < 384; t++) {
                const float weight = s[t] / sum;
                const float *values = vh + t * 32;
                for (int j = 0; j < 32; j++)
                    dst[j] += weight * values[j];
            }
        }
        o.runInto(y, out);
    }
    V run(const V &x) {
        runInto(x, outScratch);
        return outScratch;
    }
};
#include <memory>
struct VB {
    std::unique_ptr<Cross> cross;
    beatrice::Causal dw;
    VN norm;
    Linear p1, p2;
    V gamma, sc;
    V a, y, b, crossOut;
    VB(std::istream &f, bool c, bool ws)
        : cross(c ? new Cross(f) : nullptr), dw(vc(f, 33, 256, 0)), norm(f, ws), p1(f, 256, 512),
          p2(f, 512, 256), gamma(read(f, 256)), sc(read(f, 2)) {}
    void run(V &x) {
        if (cross) {
            cross->runInto(x, crossOut);
            for (int i = 0; i < 256; i++)
                x[i] += crossOut[i];
        }
        a = x;
        y.resize(256);
        for (auto &v : a)
            v *= sc[0];
        dw.push(a.data(), y.data());
        norm.inplace(y);
        p1.runInto(y, b);
        for (auto &v : b)
            v = gelu(v);
        p2.runInto(b, a);
        for (int i = 0; i < 256; i++)
            x[i] += a[i] * gamma[i] * sc[1];
    }
};
struct Stack {
    beatrice::Causal embed;
    VN n;
    std::vector<VB> blocks;
    std::unique_ptr<VN> fin;
    Stack(std::istream &f, int count, bool cross)
        : embed(vc(f, cross ? 7 : 3, 1, cross ? 2 : 0)), n(f, !cross) {
        for (int i = 0; i < count; i++)
            blocks.emplace_back(f, cross, !cross);
        fin.reset(new VN(f, !cross));
    }
    bool run(const V &x, V &y) {
        y.resize(256);
        if (!embed.push(x.data(), y.data()))
            return false;
        n.inplace(y);
        for (auto &b : blocks)
            b.run(y);
        fin->inplace(y);
        return true;
    }
};
struct Voc {
    Linear phone, pfeat;
    V pitch, speaker;
    Stack pre, ir;
    Linear ih;
    Stack ap;
    Linear ah;
    Stack post;
    Linear ph;
    V window, scale;
    V condX, condY, preZ, genY;
    Voc(std::istream &f)
        : phone(f, 128, 256), pfeat(f, 4, 256), pitch(read(f, 448 * 256)), speaker(read(f, 256)),
          pre(f, 4, true), ir(f, 2, false), ih(f, 256, 512), ap(f, 1, false), ah(f, 256, 240),
          post(f, 1, false), ph(f, 256, 512), window(read(f, 512)), scale(read(f, 3)) {}
    V condition(V p, int bin, const V &features) {
        float s = 0;
        for (float a : p)
            s += a * a;
        s = 1 / std::sqrt(s / 128 + 1.1920929e-7f);
        for (auto &a : p)
            a *= s;
        phone.runInto(p, condX);
        pfeat.runInto(features, condY);
        for (int i = 0; i < 256; i++)
            condX[i] = silu(condX[i] + condY[i] + pitch[bin * 256 + i] + speaker[i]);
        return condX;
    }
    bool run(const V &x, V &a, V &b, V &c) {
        if (!pre.run(x, preZ))
            return false;
        auto gen = [&](Stack &s, Linear &l, float scale, V &out) {
            s.run(preZ, genY);
            for (auto &v : genY)
                v = silu(v);
            l.runInto(genY, out);
            for (auto &v : out)
                v *= scale;
        };
        gen(ir, ih, scale[0], a);
        gen(ap, ah, scale[1], b);
        gen(post, ph, scale[2], c);
        return true;
    }
};
