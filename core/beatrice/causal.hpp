#pragma once
#include <vector>
#include <stdexcept>
#include <algorithm>
namespace beatrice {
class Causal {
    int in, out, k, d, g, span, delay, pos = 0, skip;
    std::vector<float> w, b, h;

  public:
    Causal(int i, int o, int kernel, int dilation, int groups, int lookahead,
           std::vector<float> weights, std::vector<float> bias)
        : in(i), out(o), k(kernel), d(dilation), g(groups), span((k - 1) * d), delay(lookahead),
          skip(delay), w(std::move(weights)), b(std::move(bias)), h(i * 2 * (span + 1), 0) {
        if (i <= 0 || o <= 0 || g <= 0 || k <= 0 || d <= 0 || i % g || o % g || delay < 0 ||
            2 * delay > span || w.size() != size_t(o * (i / g) * k) || b.size() != size_t(o))
            throw std::invalid_argument("shape");
    }
    void reset() {
        std::fill(h.begin(), h.end(), 0);
        pos = 0;
        skip = delay;
    }
    bool push(const float *x, float *y) {
        const int n = span + 1;
        for (int c = 0; c < in; ++c) {
            h[c * 2 * n + pos] = x[c];
            h[c * 2 * n + pos + n] = x[c];
        }
        bool ready = skip == 0;
        const int inputs_per_group = in / g, outputs_per_group = out / g;
        if (ready)
            for (int group = 0; group < g; ++group)
                for (int o = group * outputs_per_group; o < (group + 1) * outputs_per_group; ++o) {
                    float v = b[o];
                    const int base = group * inputs_per_group;
                    for (int c = 0; c < inputs_per_group; ++c) {
                        const float *a = w.data() + (o * inputs_per_group + c) * k;
                        const float *x = h.data() + (base + c) * 2 * n + pos + 1;
                        for (int j = 0; j < k; ++j)
                            v += a[j] * x[j * d];
                    }
                    y[o] = v;
                }
        else
            --skip;
        if (++pos == n) pos = 0;
        return ready;
    }
};
} // namespace beatrice
