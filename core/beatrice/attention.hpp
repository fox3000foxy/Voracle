#pragma once
#include <vector>
#include <cmath>
#include <algorithm>
#include <stdexcept>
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
// Bit-exact elementwise kernel: dst[j] += a * src[j], j in [0,n).
// Each output element is an independent multiply-add, so vectorizing
// over j preserves the per-element accumulation order (t stays the
// sequential outer loop at call sites) -- unlike the reduction loops,
// whose vectorization would change summation order. The scalar tail
// covers n % width. Dispatch mirrors Linear below.
inline void axpyRow(const float *src, float a, float *dst, int n) {
#if defined(__AVX2__) || defined(_M_AVX2)
    const __m256 av = _mm256_set1_ps(a);
    int j = 0;
    for (; j + 8 <= n; j += 8) {
        __m256 d = _mm256_loadu_ps(dst + j);
        d = _mm256_fmadd_ps(av, _mm256_loadu_ps(src + j), d);
        _mm256_storeu_ps(dst + j, d);
    }
    for (; j < n; ++j) dst[j] += a * src[j];
#elif (defined(__aarch64__) && defined(__ARM_NEON)) || defined(_M_ARM64)
    const float32x4_t av = vdupq_n_f32(a);
    int j = 0;
    for (; j + 4 <= n; j += 4) {
        float32x4_t d = vld1q_f32(dst + j);
        d = vfmaq_f32(d, av, vld1q_f32(src + j));
        vst1q_f32(dst + j, d);
    }
    for (; j < n; ++j) dst[j] += a * src[j];
#elif defined(__SSE2__) || defined(_M_X64)
    const __m128 av = _mm_set1_ps(a);
    int j = 0;
    for (; j + 4 <= n; j += 4) {
        __m128 d = _mm_loadu_ps(dst + j);
        d = _mm_add_ps(d, _mm_mul_ps(av, _mm_loadu_ps(src + j)));
        _mm_storeu_ps(dst + j, d);
    }
    for (; j < n; ++j) dst[j] += a * src[j];
#else
    for (int j = 0; j < n; ++j) dst[j] += a * src[j];
#endif
}


namespace beatrice {
class Attention {
    int heads, dim, capacity, phase = 0;
    struct Lane {
        int count = 0, next = 0;
        std::vector<float> k, v;
    };
    std::vector<Lane> lanes;
    std::vector<float> scores;

  public:
    Attention(int h, int d, int cap) : heads(h), dim(d), capacity(cap), lanes(4), scores(cap) {
        if (h <= 0 || d <= 0 || cap <= 0)
            throw std::invalid_argument("attention shape");
        for (auto &l : lanes) {
            l.k.resize(cap * h * d);
            l.v.resize(cap * h * d);
        }
    }
    void reset() {
        phase = 0;
        for (auto &l : lanes) {
            l.count = 0;
            l.next = 0;
        }
    }
    void push(const float *q, const float *k, const float *v, float *y) {
        auto &l = lanes[phase];
        phase = (phase + 1) % 4;
        int width = heads * dim;
        const int slot = l.next;
        for (int h = 0; h < heads; ++h) {
            std::copy_n(k + h * dim, dim, l.k.data() + h * capacity * dim + slot * dim);
            std::copy_n(v + h * dim, dim, l.v.data() + h * capacity * dim + slot * dim);
        }
        l.next = (l.next + 1) % capacity;
        l.count = std::min(l.count + 1, capacity);
        for (int h = 0; h < heads; ++h) {
            const float *qh = q + h * dim;
            const float *kh = l.k.data() + h * capacity * dim;
            float maxscore = -INFINITY;
            for (int t = 0; t < l.count; ++t) {
                const float *kt = kh + t * dim;
                float s = 0;
                for (int j = 0; j < dim; ++j)
                    s += qh[j] * kt[j];
                scores[t] = s / std::sqrt(float(dim));
                maxscore = std::max(maxscore, scores[t]);
            }
            float sum = 0;
            for (int t = 0; t < l.count; ++t) {
                scores[t] = std::exp(scores[t] - maxscore);
                sum += scores[t];
            }
            float *yh = y + h * dim;
            std::fill_n(yh, dim, 0.f);
            const float *vh = l.v.data() + h * capacity * dim;
            for (int t = 0; t < l.count; ++t)
                axpyRow(vh + t * dim, scores[t] / sum, yh, dim);
        }
    }
};
} // namespace beatrice
