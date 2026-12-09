#pragma once

#include <array>
#include <cmath>
#include <numeric>
#include <stdexcept>
#include <vector>

class OutputResampler {
    static constexpr int inputRate = 48000;
    static constexpr int taps = 95;
    static constexpr int center = (taps - 1) / 2;
    static constexpr double pi = 3.14159265358979323846;
    using Kernel = std::array<float, taps>;
    int outputUnits;
    int inputUnits;
    int phase = 0;
    int newest = taps - 1;
    Kernel history{};
    std::vector<Kernel> kernels;

public:
    explicit OutputResampler(int rate) {
        if (rate < 8000 || rate > inputRate)
            throw std::invalid_argument("Invalid output sample rate");
        const int divisor = std::gcd(inputRate, rate);
        inputUnits = inputRate / divisor;
        outputUnits = rate / divisor;
        if (inputUnits == outputUnits) return;

        const double cutoff = 0.46 * rate / inputRate;
        kernels.resize(outputUnits);
        for (int p = 0; p < outputUnits; ++p) {
            double sum = 0;
            const double fraction = static_cast<double>(p) / outputUnits;
            for (int i = 0; i < taps; ++i) {
                const double x = i - center - fraction;
                const double sinc = x == 0 ? 2 * cutoff : std::sin(2 * pi * cutoff * x) / (pi * x);
                const double window = 0.42 - 0.5 * std::cos(2 * pi * i / (taps - 1)) +
                    0.08 * std::cos(4 * pi * i / (taps - 1));
                kernels[p][i] = static_cast<float>(sinc * window);
                sum += kernels[p][i];
            }
            for (auto& coefficient : kernels[p]) coefficient /= static_cast<float>(sum);
        }
    }

    void reset() {
        phase = 0;
        newest = taps - 1;
        history.fill(0);
    }

    std::vector<float> process(std::vector<float> input) {
        if (kernels.empty()) return input;
        std::vector<float> output;
        output.reserve(input.size() * outputUnits / inputUnits + 1);
        for (float sample : input) {
            if (++newest == taps) newest = 0;
            history[newest] = sample;
            phase += outputUnits;
            if (phase < inputUnits) continue;
            phase -= inputUnits;
            float filtered = 0;
            const auto& kernel = kernels[phase];
            int i = newest;
            for (float gain : kernel) {
                filtered += history[i] * gain;
                if (--i < 0) i = taps - 1;
            }
            output.push_back(filtered);
        }
        return output;
    }
};
