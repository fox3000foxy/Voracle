#pragma once
#include "model_common.hpp"
struct Conv {
    int i, o, k, stride;
    V w;
    Conv(std::istream &f, int i, int o, int k, int s)
        : i(i), o(o), k(k), stride(s), w(read(f, i * o * k)) {}
    void runInto(const V &x, V &y) {
        int n = x.size() / i, t = (n - k) / stride + 1;
        y.resize(o * t);
        for (int a = 0; a < o; a++)
            for (int j = 0; j < t; j++) {
                float s = 0;
                for (int c = 0; c < i; c++)
                    for (int z = 0; z < k; z++)
                        s += w[(a * i + c) * k + z] * x[c * n + j * stride + z];
                y[a * t + j] = gelu(s);
            }
    }
};
inline beatrice::Causal causal(std::istream &f, int k, int g) {
    auto w = read(f, 128 * (128 / g) * k);
    auto b = read(f, 128);
    return {128, 128, k, 1, g, 0, std::move(w), std::move(b)};
}
struct Block {
    Norm an;
    Linear qkv, out;
    beatrice::Attention att;
    beatrice::Causal dw;
    Norm norm;
    Linear p1, p2;
    V gamma;
    V q, a, b;
    Block(std::istream &f)
        : an(f), qkv(f, 128, 384), out(f, 128, 128), att(4, 32, 384), dw(causal(f, 17, 128)),
          norm(f), p1(f, 128, 384), p2(f, 384, 128), gamma(read(f, 128)) {}
    void run(V &x) {
        a = x;
        an.inplace(a);
        qkv.runInto(a, q);
        a.resize(128);
        att.push(q.data(), q.data() + 128, q.data() + 256, a.data());
        out.runInto(a, b);
        for (int i = 0; i < 128; i++)
            x[i] += b[i];
        dw.push(x.data(), a.data());
        norm.inplace(a);
        p1.runInto(a, b);
        for (auto &v : b)
            v = gelu(v);
        p2.runInto(b, a);
        for (int i = 0; i < 128; i++)
            x[i] += a[i] * gamma[i];
    }
};
