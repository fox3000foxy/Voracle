// Headless tests for the native WASAPI format/packet/backlog layer
// (windows-wasapi-format.hpp). No audio hardware and no COM: mix formats
// are synthetic byte fields and packet arithmetic is driven directly, on
// every platform, so the Windows shared-mode conversion logic is verified
// on the Linux CI too.
//
// Covered: WAVE_FORMAT_PCM/IEEE_FLOAT and WAVE_FORMAT_EXTENSIBLE mix
// decoding (including 24-in-32), rejection of undecodable mixes (never a
// guessed format), packet byte<->frame arithmetic (partial trailing frame
// dropped), mono decode (channel average, silence = zeros is the caller's
// packet flag; here decoding of actual zero buffers), mono encode
// (replication, clamping, NaN -> 0, unsigned-8 bias), decode/encode
// round-trips, and the backlog policy driven at WASAPI byte rates.
// Usage: windows-wasapi-test
#include "windows-wasapi-format.hpp"
#include "audio-backlog.hpp"

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <vector>

static int failures = 0;
#define CHECK(cond, ...)                                       \
    do {                                                       \
        if (!(cond)) {                                         \
            ++failures;                                        \
            std::printf("FAIL %s:%d: ", __FILE__, __LINE__);   \
            std::printf(__VA_ARGS__);                          \
            std::printf("\n");                                 \
        }                                                      \
    } while (0)

using namespace voracle::wasapi;

static bool near(float a, float b, float eps = 1e-6f) { return std::fabs(a - b) <= eps; }

// Builds the WAVEFORMATEXTENSIBLE tail (Samples, mask, SubFormat GUID first
// two bytes; the rest of the GUID is the fixed KSDATAFORMAT suffix).
static void extBody(std::uint8_t *buf, std::uint16_t validBits, std::uint32_t mask,
                    std::uint16_t subtypeTag) {
    std::uint8_t guid[16] = {0};
    // KSDATAFORMAT_SUBTYPE_PCM / _IEEE_FLOAT: tag in the first uint16, then
    // the standard {0000-0010-80 00 00 aa 00 38 9b 71} suffix.
    const std::uint8_t suffix[14] = {0x00, 0x00, 0x10, 0x80, 0x00, 0x00, 0xaa,
                                   0x00, 0x38, 0x9b, 0x71, 0x00, 0x00, 0x00};
    std::memcpy(guid, &subtypeTag, 2);
    std::memcpy(guid + 2, suffix, 14);
    std::memcpy(buf + 0, &validBits, 2);
    std::memcpy(buf + 2, &mask, 4);
    std::memcpy(buf + 6, guid, 16);
}

static DecodedFormat extFmt(std::uint16_t channels, std::uint32_t rate, std::uint16_t containerBits,
                            std::uint16_t validBits, std::uint32_t mask, std::uint16_t subtype) {
    std::uint8_t body[22];
    extBody(body, validBits, mask, subtype);
    const std::uint16_t align = std::uint16_t(channels * (containerBits / 8));
    return decodeMixFormat(kWaveFormatExtensible, channels, rate, align, containerBits, 22, body);
}

static void testPlainFormats() {
    const auto pcm16 = decodeMixFormat(kWaveFormatPcm, 2, 48000, 4, 16, 0, nullptr);
    CHECK(pcm16.supported() && pcm16.kind == SampleKind::Int16 && pcm16.channels == 2 &&
              pcm16.sampleRate == 48000 && pcm16.bytesPerSample() == 2 &&
              pcm16.bytesPerSecond() == 192000,
          "plain PCM16 stereo 48k decodes");
    const auto flt = decodeMixFormat(kWaveFormatFloat, 1, 44100, 4, 32, 0, nullptr);
    CHECK(flt.supported() && flt.kind == SampleKind::Float32 && flt.channels == 1,
          "plain IEEE float mono 44.1k decodes");
    const auto pcm8 = decodeMixFormat(kWaveFormatPcm, 1, 8000, 1, 8, 0, nullptr);
    CHECK(pcm8.supported() && pcm8.kind == SampleKind::UInt8, "plain 8-bit PCM decodes");
    // Unknown tag / zero channels / zero rate: unsupported, never guessed.
    CHECK(!decodeMixFormat(0x0055, 2, 48000, 4, 16, 0, nullptr).supported(),
          "unknown format tag (MP3) rejected");
    CHECK(!decodeMixFormat(kWaveFormatPcm, 0, 48000, 4, 16, 0, nullptr).supported(),
          "zero channels rejected");
    CHECK(!decodeMixFormat(kWaveFormatPcm, 2, 0, 4, 16, 0, nullptr).supported(),
          "zero sample rate rejected");
    CHECK(!decodeMixFormat(kWaveFormatFloat, 2, 48000, 6, 24, 0, nullptr).supported(),
          "24-bit float container rejected (float is 32-bit only)");
    CHECK(!decodeMixFormat(kWaveFormatPcm, 2, 48000, 5, 16, 0, nullptr).supported(),
          "blockAlign not a channel multiple rejected");
}

static void testExtensibleFormats() {
    const auto pcm24in32 = extFmt(2, 48000, 32, 24, 0x3, kWaveFormatPcm);
    CHECK(pcm24in32.supported() && pcm24in32.kind == SampleKind::Int32 &&
              pcm24in32.validBitsPerSample == 24 && pcm24in32.bitsPerSample == 32 &&
              pcm24in32.channelMask == 0x3 && pcm24in32.extensible,
          "extensible 24-in-32 PCM decodes (mask preserved)");
    const auto efloat = extFmt(8, 96000, 32, 32, 0x63F, kWaveFormatFloat);
    CHECK(efloat.supported() && efloat.kind == SampleKind::Float32 && efloat.channels == 8 &&
              efloat.sampleRate == 96000,
          "extensible float32 7.1 decodes");
    const auto pcm16 = extFmt(1, 44100, 16, 16, 0x4, kWaveFormatPcm);
    CHECK(pcm16.supported() && pcm16.kind == SampleKind::Int16 && pcm16.channelMask == 0x4,
          "extensible PCM16 mono (mic mask) decodes");
    // Valid bits 0 means "same as container".
    const auto pcm16v0 = extFmt(2, 48000, 16, 0, 0x3, kWaveFormatPcm);
    CHECK(pcm16v0.supported() && pcm16v0.validBitsPerSample == 16,
          "extensible valid-bits 0 -> container bits");
    // Rejections: truncated tail, unknown subtype, valid > container.
    std::uint8_t body[22];
    extBody(body, 16, 0x3, kWaveFormatPcm);
    CHECK(!decodeMixFormat(kWaveFormatExtensible, 2, 48000, 4, 16, 10, body).supported(),
          "short extensible tail rejected");
    CHECK(!decodeMixFormat(kWaveFormatExtensible, 2, 48000, 4, 16, 22, nullptr).supported(),
          "missing extensible tail rejected");
    const auto badSub = extFmt(2, 48000, 16, 16, 0x3, 0x0055);
    CHECK(!badSub.supported(), "extensible MP3 subtype rejected");
    const auto badValid = extFmt(2, 48000, 16, 24, 0x3, kWaveFormatPcm);
    CHECK(!badValid.supported(), "valid bits > container bits rejected");
    const auto badFloat32 = extFmt(2, 48000, 32, 24, 0x3, kWaveFormatFloat);
    CHECK(!badFloat32.supported(), "extensible float with 24 valid bits rejected");
}

static void testPacketArithmetic() {
    CHECK(framesFromPacketBytes(0, 4) == 0, "empty packet = 0 frames");
    CHECK(framesFromPacketBytes(1920, 4) == 480, "1920B @4B/frame = 480 frames (10ms @48k)");
    CHECK(framesFromPacketBytes(1921, 4) == 480, "trailing partial frame dropped, not read");
    CHECK(framesFromPacketBytes(100, 0) == 0, "zero blockAlign guarded");
    CHECK(framesFromPacketBytes(3, 6) == 0, "sub-frame packet = 0 frames");
}

static void encodeLe(std::uint8_t *p, std::uint16_t bytes, std::uint32_t v) {
    for (std::uint16_t i = 0; i < bytes; ++i) p[i] = std::uint8_t((v >> (8 * i)) & 0xFFu);
}

static void testDecodeMono() {
    // Stereo int16: L=+full, R=-full -> average 0. L=half, R=half -> 0.5-scale.
    {
        const auto fmt = decodeMixFormat(kWaveFormatPcm, 2, 48000, 4, 16, 0, nullptr);
        std::uint8_t buf[8];
        encodeLe(buf + 0, 2, std::uint32_t(std::int16_t(32767)));
        encodeLe(buf + 2, 2, std::uint32_t(std::int16_t(-32768)));
        encodeLe(buf + 4, 2, std::uint32_t(std::int16_t(16384)));
        encodeLe(buf + 6, 2, std::uint32_t(std::int16_t(16384)));
        float out[2] = {-9.f, -9.f};
        decodeMono(fmt, buf, 2, out);
        CHECK(near(out[0], 0.f, 2e-5f), "stereo +/-full averages to ~0 (got %f)", out[0]);
        CHECK(near(out[1], 0.5f, 2e-5f), "stereo half+half = ~0.5 (got %f)", out[1]);
    }
    // 24-in-32: value left-justified; +0.5 -> raw = 0.5 * 2^23 << 8.
    {
        const auto fmt = extFmt(1, 48000, 32, 24, 0x4, kWaveFormatPcm);
        std::uint8_t buf[4];
        const std::int32_t raw = std::int32_t(0.5 * 8388608.0) << 8;
        encodeLe(buf, 4, std::uint32_t(raw));
        float out = -9.f;
        decodeMono(fmt, buf, 1, &out);
        CHECK(near(out, 0.5f, 1e-6f), "24-in-32 +0.5 decodes to 0.5 (got %f)", out);
        encodeLe(buf, 4, std::uint32_t(std::int32_t(-8388608) << 8));
        decodeMono(fmt, buf, 1, &out);
        CHECK(near(out, -1.f, 1e-6f), "24-in-32 -full decodes to -1 (got %f)", out);
    }
    // Packed 24-bit (3-byte container, 24 valid).
    {
        const auto fmt = decodeMixFormat(kWaveFormatPcm, 1, 48000, 3, 24, 0, nullptr);
        std::uint8_t buf[3];
        encodeLe(buf, 3, std::uint32_t(std::int32_t(4194304)));  // +0.5 * 2^23
        float out = -9.f;
        decodeMono(fmt, buf, 1, &out);
        CHECK(near(out, 0.5f, 1e-6f), "packed 24-bit +0.5 decodes (got %f)", out);
        encodeLe(buf, 3, std::uint32_t(std::int32_t(-8388608)));
        decodeMono(fmt, buf, 1, &out);
        CHECK(near(out, -1.f, 1e-6f), "packed 24-bit -full decodes (got %f)", out);
    }
    // Unsigned 8-bit: 128 = silence, 255 = +~1, 0 = -1.
    {
        const auto fmt = decodeMixFormat(kWaveFormatPcm, 1, 48000, 1, 8, 0, nullptr);
        const std::uint8_t buf[3] = {128, 255, 0};
        float out[3] = {-9.f, -9.f, -9.f};
        decodeMono(fmt, buf, 3, out);
        CHECK(near(out[0], 0.f), "u8 128 = silence");
        CHECK(near(out[1], 127.f / 128.f), "u8 255 = +127/128 (got %f)", out[1]);
        CHECK(near(out[2], -1.f), "u8 0 = -1");
    }
    // Float: NaN -> 0, out-of-range clamped.
    {
        const auto fmt = decodeMixFormat(kWaveFormatFloat, 1, 48000, 4, 32, 0, nullptr);
        float in[3] = {0.25f, std::nan(""), 2.5f};
        std::uint8_t buf[12];
        std::memcpy(buf, in, sizeof(buf));
        float out[3] = {-9.f, -9.f, -9.f};
        decodeMono(fmt, buf, 3, out);
        CHECK(near(out[0], 0.25f) && near(out[1], 0.f) && near(out[2], 1.f),
              "float decode: passthrough, NaN->0, clamp (got %f %f %f)", out[0], out[1], out[2]);
    }
}

static void testEncodeMono() {
    // Int16 stereo replication + clamping + NaN.
    {
        const auto fmt = decodeMixFormat(kWaveFormatPcm, 2, 48000, 4, 16, 0, nullptr);
        const float in[3] = {0.5f, 2.f, std::nan("")};
        std::uint8_t buf[12];
        encodeMono(fmt, in, 3, buf);
        auto rd = [&](int off) {
            std::uint16_t v = 0;
            std::memcpy(&v, buf + off, 2);
            return std::int16_t(v);
        };
        CHECK(rd(0) == rd(2) && rd(0) > 16000 && rd(0) < 16600,
              "int16 +0.5 replicated to both channels (~16384, got %d)", rd(0));
        CHECK(rd(4) == 32767, "int16 +2 clamps to +full (got %d)", rd(4));
        CHECK(rd(8) == 0, "int16 NaN encodes as 0 (got %d)", rd(8));
    }
    // Unsigned 8-bit bias: silence 128.
    {
        const auto fmt = decodeMixFormat(kWaveFormatPcm, 1, 48000, 1, 8, 0, nullptr);
        const float in[3] = {0.f, 1.f, -1.f};
        std::uint8_t buf[3];
        encodeMono(fmt, in, 3, buf);
        CHECK(buf[0] == 128 && buf[1] == 255 && buf[2] == 0,
              "u8 encode: 0->128 (silence), +1->255, -1->0 (got %d %d %d)", buf[0], buf[1], buf[2]);
    }
    // Float passthrough, clamped.
    {
        const auto fmt = decodeMixFormat(kWaveFormatFloat, 2, 48000, 8, 32, 0, nullptr);
        const float in[2] = {-0.75f, 1.5f};
        std::uint8_t buf[16];
        encodeMono(fmt, in, 2, buf);
        float out[4];
        std::memcpy(out, buf, sizeof(out));
        CHECK(near(out[0], -0.75f) && near(out[1], -0.75f) && near(out[2], 1.f) && near(out[3], 1.f),
              "float encode: replicated + clamped");
    }
    // 24-in-32 encode: +0.5 lands at raw (0.5*(2^23-1))<<8.
    {
        const auto fmt = extFmt(1, 48000, 32, 24, 0x4, kWaveFormatPcm);
        const float in[1] = {0.5f};
        std::uint8_t buf[4];
        encodeMono(fmt, in, 1, buf);
        float out = -9.f;
        decodeMono(fmt, buf, 1, &out);
        CHECK(near(out, 0.5f, 1e-4f), "24-in-32 round-trip +0.5 (got %f)", out);
    }
}

static void testRoundTrip() {
    // decode(encode(x)) ~= x for representative mixes (within 1 LSB-ish).
    struct Case {
        DecodedFormat fmt;
        const char *name;
    };
    const Case cases[] = {
        {decodeMixFormat(kWaveFormatPcm, 2, 48000, 4, 16, 0, nullptr), "pcm16 stereo"},
        {decodeMixFormat(kWaveFormatFloat, 1, 48000, 4, 32, 0, nullptr), "float mono"},
        {extFmt(2, 48000, 32, 24, 0x3, kWaveFormatPcm), "ext 24-in-32 stereo"},
        {decodeMixFormat(kWaveFormatPcm, 1, 44100, 3, 24, 0, nullptr), "pcm24 packed mono"},
    };
    const float probe[4] = {-0.9f, -0.1f, 0.33f, 0.99f};
    for (const auto &c : cases) {
        std::vector<std::uint8_t> buf(4 * c.fmt.blockAlign);
        encodeMono(c.fmt, probe, 4, buf.data());
        float out[4] = {-9.f, -9.f, -9.f, -9.f};
        decodeMono(c.fmt, buf.data(), 4, out);
        for (int i = 0; i < 4; ++i)
            CHECK(near(out[i], probe[i], 2e-4f),
                  "%s round-trip [%d] %f -> %f", c.name, i, probe[i], out[i]);
    }
    // Silence round-trips to silence in every container (render priming).
    const float zero[1] = {0.f};
    for (const auto &c : cases) {
        std::vector<std::uint8_t> buf(c.fmt.blockAlign, 0xAA);
        encodeMono(c.fmt, zero, 1, buf.data());
        float out = -9.f;
        decodeMono(c.fmt, buf.data(), 1, &out);
        CHECK(near(out, 0.f) || (c.fmt.kind == SampleKind::UInt8),
              "%s silence encodes/decodes to 0 (got %f)", c.name, out);
    }
}

static void testSilentPacketSemantics() {
    // The stream layer materialises AUDCLNT_BUFFERFLAGS_SILENT packets as
    // zeros without touching the device buffer. The pure consequence: a
    // zero-filled packet decodes to mono zeros in every mix, so silent
    // packets entering the live loop are indistinguishable from digital
    // silence (which they are).
    const DecodedFormat fmts[] = {
        decodeMixFormat(kWaveFormatPcm, 2, 48000, 4, 16, 0, nullptr),
        decodeMixFormat(kWaveFormatFloat, 2, 48000, 8, 32, 0, nullptr),
        extFmt(2, 48000, 32, 24, 0x3, kWaveFormatPcm),
    };
    for (const auto &fmt : fmts) {
        std::vector<std::uint8_t> zeros(480 * fmt.blockAlign, 0);
        std::vector<float> out(480, -9.f);
        decodeMono(fmt, zeros.data(), 480, out.data());
        bool allZero = true;
        for (float v : out) allZero = allZero && v == 0.f;
        CHECK(allZero, "zero packet decodes to all-zero mono");
    }
}

static void testBacklogAtWasapiRates() {
    // The live loop feeds queuedFrames()*blockAlign as readyBytes; verify
    // the policy fires at real WASAPI byte rates (stereo float 48k).
    using voracle::backlog::BacklogPolicy;
    const auto fmt = decodeMixFormat(kWaveFormatFloat, 2, 48000, 8, 32, 0, nullptr);
    const std::int64_t bps = fmt.bytesPerSecond();  // 48000 * 8 = 384000
    CHECK(bps == 384000, "stereo float 48k = 384000 B/s");
    BacklogPolicy p;
    // 151 ms queued = 115968 bytes.
    const std::int64_t bytes151 = bps * 151 / 1000;
    CHECK(framesFromPacketBytes(std::uint32_t(bytes151), fmt.blockAlign) * fmt.blockAlign ==
              bytes151,
          "151ms packet byte count is frame-aligned");
    CHECK(p.excessive(bytes151, bps, 0), "151ms WASAPI backlog fires resync");
    // Output occupancy: buffer of 350ms, padding 350ms -> full.
    const std::int64_t bufBytes = bps * 350 / 1000;
    CHECK(voracle::backlog::outputBacklogMs(0, bufBytes, bps) == 350,
          "full render buffer reports 350ms occupancy");
    CHECK(voracle::backlog::outputBacklogMs(bufBytes, bufBytes, bps) == 0,
          "empty render buffer reports 0ms");
}

int main() {
    testPlainFormats();
    testExtensibleFormats();
    testPacketArithmetic();
    testDecodeMono();
    testEncodeMono();
    testRoundTrip();
    testSilentPacketSemantics();
    testBacklogAtWasapiRates();
    if (failures) {
        std::printf("%d FAILURE(S)\n", failures);
        return 1;
    }
    std::printf("all windows-wasapi-format tests passed\n");
    return 0;
}
