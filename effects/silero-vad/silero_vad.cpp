#include "silero_vad.hpp"

#include "silero_weights.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace {

float sigmoid(float x) { return 1.f / (1.f + std::exp(-x)); }

// 1-D convolution (kernel 3, zero padding 1) + bias + ReLU.
// in: [cin, len], w: [cout, cin, 3], out: [cout, outLen].
void convRelu3(const float* in, int cin, int len, const float* w, const float* b,
               int cout, int stride, float* out, int& outLen) {
    outLen = (len + 2 - 3) / stride + 1;
    for (int o = 0; o < cout; ++o) {
        for (int t = 0; t < outLen; ++t) {
            float acc = b[o];
            const int base = t * stride - 1;
            for (int i = 0; i < cin; ++i) {
                const float* wrow = w + (o * cin + i) * 3;
                const float* irow = in + i * len;
                // Interior taps have all three neighbours in range; only
                // the first output can touch idx<0 and the last idx>=len.
                // Same accumulation order as the bounds-checked version.
                if (base >= 0 && base + 2 < len) {
                    acc += wrow[0] * irow[base];
                    acc += wrow[1] * irow[base + 1];
                    acc += wrow[2] * irow[base + 2];
                } else {
                    for (int k = 0; k < 3; ++k) {
                        const int idx = base + k;
                        if (idx >= 0 && idx < len) acc += wrow[k] * irow[idx];
                    }
                }
            }
            out[o * outLen + t] = acc > 0.f ? acc : 0.f;
        }
    }
}

}  // namespace

SileroVad::SileroVad() { reset(); }

void SileroVad::reset() {
    std::memset(context_, 0, sizeof(context_));
    std::memset(h_, 0, sizeof(h_));
    std::memset(c_, 0, sizeof(c_));
    fill_ = 0;
    total_ = 0;
}

bool SileroVad::push16k(const float* samples, size_t n, float& probOut, int64_t& chunkStartOut) {
    // At most one chunk can complete per call for the frame sizes used by
    // callers (<= 512 samples); loop anyway for generality, reporting the
    // last completed chunk.
    bool done = false;
    while (n > 0) {
        const size_t take = std::min(n, 512 - fill_);
        std::memcpy(chunk_ + fill_, samples, take * sizeof(float));
        samples += take;
        n -= take;
        fill_ += take;
        total_ += static_cast<int64_t>(take);
        if (fill_ == 512) {
            float input[576];
            std::memcpy(input, context_, sizeof(context_));
            std::memcpy(input + 64, chunk_, sizeof(chunk_));
            probOut = step(input);
            chunkStartOut = total_ - 512;
            std::memcpy(context_, input + 512, sizeof(context_));
            fill_ = 0;
            done = true;
        }
    }
    return done;
}

float SileroVad::step(const float* input576) {
    const float* W = sileroWeights();
    // STFT: reflect-pad right by 64 (ONNX Pad mode=reflect), then correlate
    // with the (258, 1, 256) basis at stride 128 -> 4 frames, magnitude over
    // the real rows (0..128) and imaginary rows (129..257).
    float ext[640];
    std::memcpy(ext, input576, 576 * sizeof(float));
    for (int i = 0; i < 64; ++i) ext[576 + i] = input576[574 - i];
    const float* basis = W + kBasisOff;
    for (int t = 0; t < 4; ++t) {
        const float* seg = ext + t * 128;
        for (int f = 0; f < 129; ++f) {
            float re = 0.f, im = 0.f;
            const float* browRe = basis + f * 256;
            const float* browIm = basis + (129 + f) * 256;
            for (int k = 0; k < 256; ++k) {
                const float x = seg[k];
                re += browRe[k] * x;
                im += browIm[k] * x;
            }
            mag_[f * 4 + t] = std::sqrt(re * re + im * im);
        }
    }
    // Encoder: four kernel-3 convolutions with ReLU (strides 1, 2, 2, 1).
    int len = 0, lenNext = 0;
    convRelu3(mag_, 129, 4, W + kEnc0WOff, W + kEnc0BOff, 128, 1, bufA_, len);
    convRelu3(bufA_, 128, len, W + kEnc1WOff, W + kEnc1BOff, 64, 2, bufB_, lenNext);
    len = lenNext;
    convRelu3(bufB_, 64, len, W + kEnc2WOff, W + kEnc2BOff, 64, 2, bufA_, lenNext);
    len = lenNext;
    convRelu3(bufA_, 64, len, W + kEnc3WOff, W + kEnc3BOff, 128, 1, bufB_, lenNext);
    const float* encOut = bufB_;  // [128, 1]
    // LSTM, single step. Gate order in the packed weights: i, f, g, o.
    const float* wih = W + kLstmWihOff;
    const float* bih = W + kLstmBihOff;
    const float* whh = W + kLstmWhhOff;
    const float* bhh = W + kLstmBhhOff;
    float gates[512];
    for (int i = 0; i < 512; ++i) {
        float acc = bih[i] + bhh[i];
        const float* rih = wih + i * 128;
        const float* rhh = whh + i * 128;
        for (int j = 0; j < 128; ++j) {
            acc += rih[j] * encOut[j];
            acc += rhh[j] * h_[j];
        }
        gates[i] = acc;
    }
    for (int j = 0; j < 128; ++j) {
        const float fi = sigmoid(gates[j]);
        const float ff = sigmoid(gates[128 + j]);
        const float fg = std::tanh(gates[256 + j]);
        const float fo = sigmoid(gates[384 + j]);
        c_[j] = ff * c_[j] + fi * fg;
        h_[j] = fo * std::tanh(c_[j]);
    }
    // Decoder: ReLU + 1x1 convolution + sigmoid.
    float logit = W[kDecBOff];
    const float* decW = W + kDecWOff;
    for (int j = 0; j < 128; ++j) logit += decW[j] * (h_[j] > 0.f ? h_[j] : 0.f);
    return sigmoid(logit);
}
