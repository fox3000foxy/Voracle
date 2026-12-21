#pragma once
#include "model_common.hpp"
#include <thread>
struct PF {
    int bin;
    V feat;
};
inline PF sample(V y) {
    float mx = *std::max_element(y.begin(), y.end()), sum = 0;
    for (auto &a : y) {
        a = expf(a - mx);
        sum += a;
    }
    for (auto &a : y)
        a /= sum;
    float uv = y[0];
    y[0] = -100;
    std::array<float, 445> band;
    for (int i = 0; i < 445; i++)
        band[i] = y[i] + y[i + 1] + y[i + 2] + y[i + 3];
    int b = std::max_element(band.begin(), band.end()) - band.begin();
    int bin = std::max_element(y.begin() + b, y.begin() + b + 4) - y.begin();
    return {bin,
            {uv, b > 96 ? band[b - 96] / (band[b] + 1e-6f) : 0,
             b <= 348 ? band[b + 96] / (band[b] + 1e-6f) : 0}};
}
