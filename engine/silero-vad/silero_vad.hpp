#pragma once
// Streaming Silero VAD v5.1.2 inference (16 kHz branch), reimplemented in
// plain C++ from the pinned ONNX graph. No ONNX Runtime dependency: the
// weights in silero_weights.cpp are extracted from the verified model file
// (see generate_weights.py; MIT, Copyright (c) 2020-present Silero Team).
//
// Protocol matches the official utils_vad.py OnnxWrapper: each step consumes
// 512 new samples @16 kHz prepended with the previous chunk's last 64 samples
// as context, carries LSTM state [h, c] of 128 floats, and is a single
// thread-unsafe stream: one instance per audio stream, no internal locking.
#include <cstddef>
#include <cstdint>

class SileroVad {
public:
    // Samples per inference chunk @16 kHz (32 ms). push16k reports only the
    // last chunk completed in a call, so streaming callers that need every
    // chunk probability should feed slices well under this size (the breath
    // gate feeds 160-sample slices).
    static constexpr int kChunkSamples = 512;
    SileroVad();
    void reset();
    // Feeds 16 kHz mono samples. Returns true (and sets probOut and
    // chunkStartOut, the 16 kHz sample index where the completed chunk
    // started) for each completed 512-sample chunk. Calls usually feed one
    // 10 ms frame (160 samples), so most calls return false.
    bool push16k(const float* samples, size_t n, float& probOut, int64_t& chunkStartOut);
    // Total 16 kHz samples fed since reset.
    int64_t samplesFed() const { return total_; }

private:
    float step(const float* input576);
    float context_[64];
    float h_[128];
    float c_[128];
    float chunk_[512];
    size_t fill_ = 0;
    int64_t total_ = 0;
    // Scratch buffers for the encoder convolutions (single-threaded stream).
    float mag_[129 * 4];
    float bufA_[128 * 4];
    float bufB_[128 * 4];
};
