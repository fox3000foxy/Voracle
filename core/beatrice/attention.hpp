#pragma once
#include <vector>
#include <cmath>
#include <algorithm>
#include <stdexcept>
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
        std::copy_n(k, width, l.k.data() + l.next * width);
        std::copy_n(v, width, l.v.data() + l.next * width);
        l.next = (l.next + 1) % capacity;
        l.count = std::min(l.count + 1, capacity);
        for (int h = 0; h < heads; ++h) {
            float maxscore = -INFINITY;
            for (int t = 0; t < l.count; ++t) {
                float s = 0;
                for (int j = 0; j < dim; ++j)
                    s += q[h * dim + j] * l.k[t * width + h * dim + j];
                scores[t] = s / std::sqrt(float(dim));
                maxscore = std::max(maxscore, scores[t]);
            }
            float sum = 0;
            for (int t = 0; t < l.count; ++t) {
                scores[t] = std::exp(scores[t] - maxscore);
                sum += scores[t];
            }
            std::fill_n(y + h * dim, dim, 0.f);
            for (int t = 0; t < l.count; ++t) {
                float a = scores[t] / sum;
                const float *v = l.v.data() + t * width + h * dim;
                for (int j = 0; j < dim; ++j)
                    y[h * dim + j] += a * v[j];
            }
        }
    }
};
} // namespace beatrice
