#pragma once
#include <array>
#include "attention.hpp"
#include "causal.hpp"
#include <fstream>
#include <iostream>
#include <chrono>
#include <numeric>
#if defined(__AVX2__) || defined(_M_AVX2)
#include <immintrin.h>
#elif (defined(__aarch64__) && defined(__ARM_NEON)) || defined(_M_ARM64)
#if defined(_MSC_VER) && defined(_M_ARM64)
#include <arm64_neon.h>
#else
#include <arm_neon.h>
#endif
#elif defined(__SSE2__) || defined(_M_X64)
#include <emmintrin.h>
#endif
using V = std::vector<float>;
inline V read(std::istream &f, int n) {
    V v(n);
    if (!f.read((char *)v.data(), n * 4))
        throw std::runtime_error("weights");
    return v;
}
inline float gelu(float x) {
    return .5f * x * (1 + std::tanh(.7978845608f * (x + .044715f * x * x * x)));
}
struct Linear {
    int i, o;
    V w, b;
    Linear(std::istream &f, int i, int o) : i(i), o(o), w(read(f, i * o)), b(read(f, o)) {}
    void runInto(const float *v, V &y) {
        y.resize(o);
        for (int j = 0; j < o; j++) {
            const float *a = w.data() + j * i;
            float s = 0;
            int k = 0;
#if defined(__AVX2__) || defined(_M_AVX2)
            __m256 u = _mm256_setzero_ps(), z = u;
            for (; k + 16 <= i; k += 16) {
                u = _mm256_fmadd_ps(_mm256_loadu_ps(a + k), _mm256_loadu_ps(v + k), u);
                z = _mm256_fmadd_ps(_mm256_loadu_ps(a + k + 8), _mm256_loadu_ps(v + k + 8), z);
            }
            alignas(32) float sums[8];
            _mm256_store_ps(sums, _mm256_add_ps(u, z));
            for (float t : sums)
                s += t;
#elif (defined(__aarch64__) && defined(__ARM_NEON)) || defined(_M_ARM64)
            float32x4_t u = vdupq_n_f32(0), z = u, q = u, r = u;
            for (; k + 16 <= i; k += 16) {
                u = vfmaq_f32(u, vld1q_f32(a+k), vld1q_f32(v+k));
                z = vfmaq_f32(z, vld1q_f32(a+k+4), vld1q_f32(v+k+4));
                q = vfmaq_f32(q, vld1q_f32(a+k+8), vld1q_f32(v+k+8));
                r = vfmaq_f32(r, vld1q_f32(a+k+12), vld1q_f32(v+k+12));
            }
            s = vaddvq_f32(vaddq_f32(vaddq_f32(u,z),vaddq_f32(q,r)));
#elif defined(__SSE2__) || defined(_M_X64)
            __m128 u = _mm_setzero_ps(), z = u, q = u, r = u;
            for (; k + 16 <= i; k += 16) {
                u = _mm_add_ps(u, _mm_mul_ps(_mm_loadu_ps(a+k), _mm_loadu_ps(v+k)));
                z = _mm_add_ps(z, _mm_mul_ps(_mm_loadu_ps(a+k+4), _mm_loadu_ps(v+k+4)));
                q = _mm_add_ps(q, _mm_mul_ps(_mm_loadu_ps(a+k+8), _mm_loadu_ps(v+k+8)));
                r = _mm_add_ps(r, _mm_mul_ps(_mm_loadu_ps(a+k+12), _mm_loadu_ps(v+k+12)));
            }
            alignas(16) float sums[4];
            _mm_store_ps(sums, _mm_add_ps(_mm_add_ps(u,z),_mm_add_ps(q,r)));
            for (float t : sums) s += t;
#endif
            for (; k < i; k++)
                s += a[k] * v[k];
            y[j] = s + b[j];
        }
    }
    void runInto(const V &x, V &y) { runInto(x.data(), y); }
    V run(const V &x) {
        V y;
        runInto(x, y);
        return y;
    }
};
struct Norm {
    V w, b;
    Norm(std::istream &f) : w(read(f, 128)), b(read(f, 128)) {}
    void inplace(V &x) {
        float m = std::accumulate(x.begin(), x.end(), 0.f) / 128, s = 0;
        for (float v : x)
            s += (v - m) * (v - m);
        s = 1 / std::sqrt(s / 128 + 1e-5f);
        for (int i = 0; i < 128; i++)
            x[i] = (x[i] - m) * s * w[i] + b[i];
    }
};
