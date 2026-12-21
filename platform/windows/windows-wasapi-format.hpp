#pragma once
// Pure WAVEFORMATEX / WAVE_FORMAT_EXTENSIBLE interpretation and sample
// conversion helpers for the native WASAPI streams (windows-wasapi.hpp).
//
// The code in this header has no Win32/COM dependency at all (only <cstdint>
// and friends), so it compiles and is unit-tested on every platform
// (tests/desktop/windows-wasapi-test.cpp). The WASAPI backend feeds it the fields
// of the endpoint mix format returned by IAudioClient::GetMixFormat and asks
// it to decode capture packets to mono float and to encode mono float render
// frames back into the endpoint's sample format. Nothing here ever invents a
// format: any shape it does not fully understand is reported Unsupported and
// the caller fails the stream instead of guessing.
//
// Supported mixes (shared mode always returns the endpoint mix format):
//   * WAVE_FORMAT_PCM (1) and WAVE_FORMAT_IEEE_FLOAT (3) plain formats;
//   * WAVE_FORMAT_EXTENSIBLE (0xFFFE) with subformat PCM or IEEE float
//     (KSDATAFORMAT_SUBTYPE_PCM / _IEEE_FLOAT: the first uint16 of the GUID).
// PCM containers of 1/2/3/4 bytes per sample carrying up to 8/16/24/32 valid
// bits (24-in-32 left-justified included); float32 only. Channel count and
// sample rate come from the mix format; channels are mixed by averaging
// (capture) or replicated (render), matching the previous Qt path's mono
// downmix. Valid-bits scaling follows the usual left-justified convention:
// the stored integer is sign-extended from its container, shifted down by
// (containerBits - validBits), and divided by 2^(validBits-1).
#include <cstdint>
#include <cstring>
#include <cmath>

namespace voracle::wasapi {

inline constexpr std::uint16_t kWaveFormatPcm = 0x0001;
inline constexpr std::uint16_t kWaveFormatFloat = 0x0003;
inline constexpr std::uint16_t kWaveFormatExtensible = 0xFFFE;

enum class SampleKind {
    Unsupported,
    UInt8,
    Int16,
    Int24,
    Int32,
    Float32,
};

struct DecodedFormat {
    SampleKind kind = SampleKind::Unsupported;
    std::uint16_t channels = 0;
    std::uint32_t sampleRate = 0;
    std::uint16_t bitsPerSample = 0;    // container bits
    std::uint16_t validBitsPerSample = 0;
    std::uint16_t blockAlign = 0;       // bytes per frame
    std::uint32_t channelMask = 0;      // extensible only; 0 otherwise
    bool extensible = false;

    bool supported() const { return kind != SampleKind::Unsupported; }
    std::uint16_t bytesPerSample() const {
        return channels ? static_cast<std::uint16_t>(blockAlign / channels) : 0;
    }
    std::int64_t bytesPerSecond() const {
        return static_cast<std::int64_t>(sampleRate) * blockAlign;
    }
};

// First uint16 (little-endian) of a KSDATAFORMAT subformat GUID: 1 for PCM,
// 3 for IEEE float. Returns 0 for a null pointer.
inline std::uint16_t subFormatTag(const std::uint8_t *guidBytes) {
    if (!guidBytes) return 0;
    std::uint16_t tag = 0;
    std::memcpy(&tag, guidBytes, sizeof(tag));
    return tag;
}

// Interpret one mix format. `extBody` points at the cbSize extension bytes
// that follow WAVEFORMATEX (nullptr when cbSize == 0); for extensible
// formats it must hold at least the 22-byte WAVEFORMATEXTENSIBLE tail
// (Samples.wValidBitsPerSample, dwChannelMask, SubFormat GUID), laid out at
// body offsets 0, 2 and 6 respectively. Returns Unsupported on anything
// ambiguous -- never a best guess.
inline DecodedFormat decodeMixFormat(std::uint16_t formatTag, std::uint16_t channels,
                                     std::uint32_t sampleRate, std::uint16_t blockAlign,
                                     std::uint16_t bitsPerSample, std::uint16_t cbSize,
                                     const std::uint8_t *extBody) {
    DecodedFormat out;
    if (channels == 0 || sampleRate == 0) return out;

    std::uint16_t subtype = formatTag;
    std::uint16_t validBits = bitsPerSample;
    std::uint32_t mask = 0;
    bool extensible = false;
    if (formatTag == kWaveFormatExtensible) {
        extensible = true;
        // WAVEFORMATEXTENSIBLE tail is 22 bytes beyond WAVEFORMATEX.
        if (!extBody || cbSize < 22) return out;
        std::memcpy(&validBits, extBody + 0, sizeof(validBits));
        std::memcpy(&mask, extBody + 2, sizeof(mask));
        subtype = subFormatTag(extBody + 6);
        if (subtype != kWaveFormatPcm && subtype != kWaveFormatFloat) return out;
        if (validBits == 0) validBits = bitsPerSample;
    } else if (formatTag != kWaveFormatPcm && formatTag != kWaveFormatFloat) {
        return out;
    }
    if (validBits == 0 || validBits > bitsPerSample) return out;

    // Container size per sample: from blockAlign when it is consistent,
    // otherwise derived from bitsPerSample.
    const std::uint16_t derivedAlign =
        static_cast<std::uint16_t>(channels * ((bitsPerSample + 7) / 8));
    std::uint16_t align = blockAlign;
    if (align == 0) {
        align = derivedAlign;
    } else if (align % channels != 0) {
        return out;
    }
    const std::uint16_t containerBytes = static_cast<std::uint16_t>(align / channels);
    if (containerBytes == 0) return out;
    const std::uint16_t containerBits = static_cast<std::uint16_t>(containerBytes * 8);
    if (validBits > containerBits) return out;

    SampleKind kind = SampleKind::Unsupported;
    if (subtype == kWaveFormatFloat) {
        if (bitsPerSample != 32 || validBits != 32 || containerBytes != 4) return out;
        kind = SampleKind::Float32;
    } else if (containerBytes == 1) {
        if (validBits > 8) return out;
        kind = SampleKind::UInt8;
    } else if (containerBytes == 2) {
        if (validBits > 16) return out;
        kind = SampleKind::Int16;
    } else if (containerBytes == 3) {
        if (validBits > 24) return out;
        kind = SampleKind::Int24;
    } else if (containerBytes == 4) {
        if (validBits > 32) return out;
        kind = SampleKind::Int32;
    } else {
        return out;
    }

    out.kind = kind;
    out.channels = channels;
    out.sampleRate = sampleRate;
    out.bitsPerSample = bitsPerSample;
    out.validBitsPerSample = validBits;
    out.blockAlign = align;
    out.channelMask = mask;
    out.extensible = extensible;
    return out;
}

// Whole frames in a capture packet byte count (GetNextPacketSize reports
// bytes). A trailing partial frame is dropped, never read out of bounds.
inline std::uint32_t framesFromPacketBytes(std::uint32_t bytes, std::uint16_t blockAlign) {
    return blockAlign ? bytes / blockAlign : 0;
}

namespace detail {

inline std::int32_t readLeSigned(const std::uint8_t *p, std::uint16_t bytes) {
    std::uint32_t v = 0;
    // All supported targets are little-endian; the 2/4-byte paths are
    // plain loads, the generic loop covers 1/3-byte containers.
    if (bytes == 2) {
        std::memcpy(&v, p, 2);
    } else if (bytes == 4) {
        std::memcpy(&v, p, 4);
    } else {
        for (std::uint16_t i = 0; i < bytes; ++i)
            v |= std::uint32_t(p[i]) << (8 * i);
    }
    const unsigned shift = 32u - unsigned(bytes) * 8u;
    // Sign-extend with an arithmetic (signed) shift: casting to int32_t
    // first is essential -- a logical shift on the unsigned value would
    // zero-fill and turn every negative sample positive.
    return std::int32_t(v << shift) >> shift;
}

inline void writeLeUnsigned(std::uint8_t *p, std::uint16_t bytes, std::uint32_t v) {
    if (bytes == 2) {
        const std::uint16_t u = std::uint16_t(v);
        std::memcpy(p, &u, 2);
        return;
    }
    if (bytes == 4) {
        std::memcpy(p, &v, 4);
        return;
    }
    for (std::uint16_t i = 0; i < bytes; ++i)
        p[i] = std::uint8_t((v >> (8 * i)) & 0xFFu);
}

// Stored integer -> float in [-1, 1): drop container padding bits, then
// scale by 2^(validBits-1). validBits == 32 handled in double to avoid UB.
inline float signedToFloat(std::int32_t raw, std::uint16_t containerBits, std::uint16_t validBits) {
    double v = static_cast<double>(raw);
    const unsigned drop = unsigned(containerBits - validBits);
    if (drop) v = double(std::int64_t(raw) >> drop);
    // Exact power of two: ldexp reproduces the old multiply loop bit for bit.
    const double f = v / std::ldexp(1.0, int(validBits) - 1);
    if (f > 1.0) return 1.f;
    if (f < -1.0) return -1.f;
    return float(f);
}

inline std::int32_t floatToSigned(float value, std::uint16_t containerBits,
                                  std::uint16_t validBits) {
    double q = double(value);
    if (q > 1.0) q = 1.0;
    if (q < -1.0) q = -1.0;
    if (!(q == q)) q = 0.0;  // NaN guard
    const double scale = std::ldexp(1.0, int(validBits) - 1);  // exact, as before
    // Use (2^(validBits-1) - 1) headroom so +1.0 never overflows the container,
    // matching the Qt encoder's 32767-style scaling for 16-bit.
    const double full = scale - 1.0;
    std::int64_t s = std::int64_t(q * full + (q >= 0 ? 0.5 : -0.5));
    const unsigned lift = unsigned(containerBits - validBits);
    if (lift) s <<= lift;
    // Truncate to the container width (two's complement).
    const std::uint32_t mask = containerBits >= 32 ? 0xFFFFFFFFu
                                                   : ((1u << containerBits) - 1u);
    return std::int32_t(std::uint32_t(s) & mask);
}

}  // namespace detail

namespace detail {

// One sample with the container geometry resolved once by the caller.
inline float decodeSampleHoisted(const DecodedFormat &fmt, std::uint16_t bytesPerSample,
                                 std::uint16_t containerBits, const std::uint8_t *p) {
    switch (fmt.kind) {
    case SampleKind::Float32: {
        float v = 0.f;
        std::memcpy(&v, p, sizeof(v));
        if (!(v == v)) return 0.f;
        if (v > 1.f) return 1.f;
        if (v < -1.f) return -1.f;
        return v;
    }
    case SampleKind::UInt8: {
        // 8-bit PCM is unsigned, biased at 128 (container 1 byte, <=8 valid).
        const double v = (double(p[0]) - 128.0) / 128.0;
        return v < -1.0 ? -1.f : (v > 1.0 ? 1.f : float(v));
    }
    case SampleKind::Int16:
    case SampleKind::Int24:
    case SampleKind::Int32: {
        const std::int32_t raw = readLeSigned(p, bytesPerSample);
        return signedToFloat(raw, containerBits, fmt.validBitsPerSample);
    }
    case SampleKind::Unsupported:
        return 0.f;
    }
    return 0.f;
}

}  // namespace detail

// One sample at `p` (containerBytes each) -> float in [-1, 1]. NaN float
// samples become 0; out-of-range floats are clamped.
inline float decodeSample(const DecodedFormat &fmt, const std::uint8_t *p) {
    const std::uint16_t bps = fmt.bytesPerSample();
    return detail::decodeSampleHoisted(fmt, bps, std::uint16_t(bps * 8), p);
}

// Decode `frameCount` interleaved frames to mono floats (channel average).
// `frames` must hold frameCount * blockAlign bytes.
inline void decodeMono(const DecodedFormat &fmt, const std::uint8_t *frames,
                       std::size_t frameCount, float *outMono) {
    if (!fmt.supported() || !frames || !outMono) return;
    const std::uint16_t stride = fmt.blockAlign;
    const std::uint16_t bps = fmt.bytesPerSample();
    const std::uint16_t cbits = std::uint16_t(bps * 8);
    const float inv = 1.f / float(fmt.channels);
    for (std::size_t i = 0; i < frameCount; ++i) {
        const std::uint8_t *frame = frames + i * stride;
        float sum = 0.f;
        for (std::uint16_t c = 0; c < fmt.channels; ++c)
            sum += detail::decodeSampleHoisted(fmt, bps, cbits, frame + c * bps);
        outMono[i] = sum * inv;
    }
}

// Encode mono floats into interleaved frames (replicated to every channel),
// clamped to [-1, 1]. `outFrames` must hold frameCount * blockAlign bytes.
inline void encodeMono(const DecodedFormat &fmt, const float *inMono, std::size_t frameCount,
                       std::uint8_t *outFrames) {
    if (!fmt.supported() || !inMono || !outFrames) return;
    const std::uint16_t stride = fmt.blockAlign;
    const std::uint16_t containerBytes = fmt.bytesPerSample();
    const std::uint16_t containerBits = containerBytes * 8;
    for (std::size_t i = 0; i < frameCount; ++i) {
        float v = inMono[i];
        if (!(v == v)) v = 0.f;
        if (v > 1.f) v = 1.f;
        if (v < -1.f) v = -1.f;
        std::uint8_t *frame = outFrames + i * stride;
        // The encoded sample is channel-independent (mono replicated):
        // compute it once per frame instead of once per channel.
        std::int32_t encodedInt = 0;
        std::uint8_t encodedByte = 0;
        if (fmt.kind == SampleKind::Int16 || fmt.kind == SampleKind::Int24 ||
            fmt.kind == SampleKind::Int32) {
            encodedInt = detail::floatToSigned(v, containerBits, fmt.validBitsPerSample);
        } else if (fmt.kind == SampleKind::UInt8) {
            // -1 -> 0, 0 -> 128 (silence), +1 -> 255.
            long b = long((double(v) + 1.0) * 127.5 + (v >= 0 ? 0.5 : -0.5));
            if (b < 0) b = 0;
            if (b > 255) b = 255;
            encodedByte = std::uint8_t(b);
        }
        for (std::uint16_t c = 0; c < fmt.channels; ++c) {
            std::uint8_t *p = frame + c * containerBytes;
            switch (fmt.kind) {
            case SampleKind::Float32:
                std::memcpy(p, &v, sizeof(v));
                break;
            case SampleKind::UInt8:
                p[0] = encodedByte;
                break;
            case SampleKind::Int16:
            case SampleKind::Int24:
            case SampleKind::Int32:
                detail::writeLeUnsigned(p, containerBytes, std::uint32_t(encodedInt));
                break;
            case SampleKind::Unsupported:
                break;
            }
        }
    }
}

}  // namespace voracle::wasapi
