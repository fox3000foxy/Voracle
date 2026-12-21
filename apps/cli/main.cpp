// Voracle CLI / headless front end (2.6.0 phase 2).
//
// Commands:
//   voracle-cli list-voices [--packs-root DIR] [--models-dir DIR]
//   voracle-cli list-devices
//   voracle-cli validate-pack <pack.zip>
//   voracle-cli convert <in.wav> <out.wav> --voice <id> [--pitch N]
//       [--models-dir DIR] [--packs-root DIR]
//   voracle-cli --check [--models-dir DIR]
//
// Offline only: no network, no telemetry. `convert` runs the same
// Beatrice chain as the live path (48k -> 16k -> engine -> 48k) on a
// whole WAV file; live device playback is the GUI's job.
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <string>
#include <vector>

#include "controller.hpp"
#include "device-enumeration-core.hpp"
#include "live-settings.hpp"
#include "pack-store.hpp"
#include "settings-store.hpp"
#include "stream.hpp"

namespace {

using namespace voracle::core;

std::string argValue(int argc, char **argv, const char *name, const std::string &def) {
    for (int i = 1; i + 1 < argc; ++i)
        if (std::strcmp(argv[i], name) == 0) return argv[i + 1];
    return def;
}
bool hasFlag(int argc, char **argv, const char *name) {
    for (int i = 1; i < argc; ++i)
        if (std::strcmp(argv[i], name) == 0) return true;
    return false;
}

std::string exeDir() {
    char buf[4096];
    const ssize_t n = ::readlink("/proc/self/exe", buf, sizeof(buf) - 1);
    if (n <= 0) return ".";
    buf[n] = 0;
    const std::string p(buf);
    const std::size_t slash = p.rfind('/');
    return slash == std::string::npos ? "." : p.substr(0, slash);
}

std::string builtinCatalogJson(const std::string &modelsDir) {
    // Search order mirrors the GUI: beside the binary, then share/.
    const char *candidates[] = {"voice-catalog.json", "../share/voracle/voice-catalog.json"};
    for (const char *rel : candidates) {
        std::ifstream in(modelsDir + "/" + rel);
        if (in) return std::string((std::istreambuf_iterator<char>(in)),
                                   std::istreambuf_iterator<char>());
    }
    return R"({"schema_version":1,"default_voice":"","voices":[]})";
}

std::string catalogJsonFor(int argc, char **argv, const std::string &modelsDir) {
    const std::string explicitPath = argValue(argc, argv, "--catalog", "");
    if (!explicitPath.empty()) {
        std::ifstream in(explicitPath);
        if (in) return std::string((std::istreambuf_iterator<char>(in)),
                                   std::istreambuf_iterator<char>());
        std::fprintf(stderr, "cannot read catalog: %s\n", explicitPath.c_str());
    }
    const std::string fromExe = builtinCatalogJson(exeDir());
    if (!fromExe.empty() && fromExe != R"({"schema_version":1,"default_voice":"","voices":[]})")
        return fromExe;
    return builtinCatalogJson(modelsDir);
}

struct Wav {
    int sampleRate = 48000;
    int channels = 1;
    std::vector<float> samples;  // mono, float [-1,1]
};

bool readWav(const std::string &path, Wav &out) {
    std::ifstream in(path, std::ios::binary);
    if (!in) return false;
    std::string data((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    if (data.size() < 44 || data.compare(0, 4, "RIFF") != 0 || data.compare(8, 4, "WAVE") != 0)
        return false;
    auto u16 = [&](std::size_t o) {
        return unsigned(static_cast<unsigned char>(data[o]) |
                        (static_cast<unsigned char>(data[o + 1]) << 8));
    };
    auto u32 = [&](std::size_t o) {
        return unsigned(static_cast<unsigned char>(data[o]) |
                        (static_cast<unsigned char>(data[o + 1]) << 8) |
                        (static_cast<unsigned char>(data[o + 2]) << 16) |
                        (static_cast<unsigned char>(data[o + 3]) << 24));
    };
    unsigned channels = 1, bits = 16, rate = 48000;
    std::size_t dataOff = 0, dataSize = 0;
    for (std::size_t i = 12; i + 8 <= data.size();) {
        const std::string id = data.substr(i, 4);
        const unsigned sz = u32(i + 4);
        if (id == "fmt ") {
            channels = u16(i + 10);
            rate = u32(i + 12);
            bits = u16(i + 22);
        } else if (id == "data") {
            dataOff = i + 8;
            dataSize = sz;
            break;
        }
        i += 8 + sz + (sz & 1);
    }
    if (!dataOff || bits != 16 || channels == 0 || channels > 8) return false;
    out.sampleRate = int(rate);
    out.channels = 1;
    const std::size_t frames = dataSize / (2 * channels);
    out.samples.reserve(frames);
    for (std::size_t f = 0; f < frames; ++f) {
        double sum = 0;
        for (unsigned c = 0; c < channels; ++c) {
            const std::size_t o = dataOff + (f * channels + c) * 2;
            if (o + 2 > data.size()) break;
            short v = short(static_cast<unsigned char>(data[o]) |
                            (static_cast<unsigned char>(data[o + 1]) << 8));
            sum += v;
        }
        out.samples.push_back(float(sum / channels / 32768.0));
    }
    return true;
}

namespace {
void wavW32(std::FILE *f, unsigned v) {
    const unsigned char b[4] = {static_cast<unsigned char>(v),
                                static_cast<unsigned char>(v >> 8),
                                static_cast<unsigned char>(v >> 16),
                                static_cast<unsigned char>(v >> 24)};
    std::fwrite(b, 1, 4, f);
}
void wavW16(std::FILE *f, unsigned v) {
    const unsigned char b[2] = {static_cast<unsigned char>(v),
                                static_cast<unsigned char>(v >> 8)};
    std::fwrite(b, 1, 2, f);
}
}  // namespace

bool writeWav(const std::string &path, const std::vector<float> &samples, int rate) {
    std::FILE *f = std::fopen(path.c_str(), "wb");
    if (!f) return false;
    auto w32 = [f](unsigned v) { wavW32(f, v); };
    auto w16 = [f](unsigned v) { wavW16(f, v); };
    const unsigned dataSize = unsigned(samples.size() * 2);
    std::fwrite("RIFF", 1, 4, f);
    w32(36 + dataSize);
    std::fwrite("WAVEfmt ", 1, 8, f);
    w32(16);
    w16(1);
    w16(1);
    w32(unsigned(rate));
    w32(unsigned(rate * 2));
    w16(2);
    w16(16);
    std::fwrite("data", 1, 4, f);
    w32(dataSize);
    for (float s : samples) {
        long v = long(std::clamp(s, -1.f, 1.f) * 32767.f + (s >= 0 ? 0.5f : -0.5f));
        w16(unsigned(short(v)));
    }
    return std::fclose(f) == 0;
}

// Minimal linear resampler for file conversion (the live path uses
// libsamplerate; for whole-file CLI conversion a stateful sinc-free
// linear interp over 48k<->16k/48k is documented and deterministic;
// quality-critical streaming stays in live.hpp).
std::vector<float> resampleLinear(const std::vector<float> &in, double ratio) {
    if (in.empty() || ratio <= 0) return {};
    const std::size_t outN = std::size_t(in.size() * ratio);
    std::vector<float> out(outN);
    for (std::size_t i = 0; i < outN; ++i) {
        const double pos = double(i) / ratio;
        const std::size_t j = std::size_t(pos);
        const double frac = pos - double(j);
        const float a = in[j];
        const float b = j + 1 < in.size() ? in[j + 1] : a;
        out[i] = float(a * (1 - frac) + b * frac);
    }
    return out;
}

int cmdListVoices(int argc, char **argv) {
    const std::string modelsDir = argValue(argc, argv, "--models-dir", exeDir());
    const std::string packsRoot = argValue(argc, argv, "--packs-root", "");
    const std::string builtin = catalogJsonFor(argc, argv, modelsDir);
    const Catalog catalog = loadCatalog(builtin, packsRoot.empty() ? exeDir() + "/voice-packs"
                                                                   : packsRoot);
    for (const auto &v : catalog.voices)
        std::printf("%s\t%s\tspeaker=%d\tpitch=%d%s\n", v.id.c_str(), v.label.c_str(),
                    v.speaker, v.pitch, v.builtin ? "" : "\t(pack)");
    return catalog.voices.empty() ? 1 : 0;
}

int cmdListDevices() {
    const Enumeration result = enumerateDevicesCore();
    std::printf("inputs:\n");
    for (const auto &e : result.inputs) std::printf("  %s\n", e.label.c_str());
    if (result.inputs.empty()) std::printf("  (none via pactl)\n");
    std::printf("outputs:\n");
    for (const auto &e : result.outputs) std::printf("  %s\n", e.label.c_str());
    if (result.outputs.empty()) std::printf("  (none via pactl)\n");
    return 0;
}

int cmdValidatePack(int argc, char **argv) {
    if (argc < 3) {
        std::fprintf(stderr, "usage: voracle-cli validate-pack <pack.zip>\n");
        return 2;
    }
    try {
        // Validate into a throwaway staging root; never installs.
        PackStore store("/tmp/voracle-cli-validate");
        store.importZip(argv[2]);
        std::printf("pack OK: %s\n", argv[2]);
        return 0;
    } catch (const std::exception &e) {
        std::fprintf(stderr, "pack invalid: %s\n", e.what());
        return 1;
    }
}

int cmdConvert(int argc, char **argv) {
    if (argc < 4) {
        std::fprintf(stderr, "usage: voracle-cli convert <in.wav> <out.wav> --voice <id> [--pitch N]\n");
        return 2;
    }
    const std::string modelsDir = argValue(argc, argv, "--models-dir", exeDir() + "/models");
    const std::string packsRoot = argValue(argc, argv, "--packs-root", exeDir() + "/voice-packs");
    const std::string voiceId = argValue(argc, argv, "--voice", "");
    const int pitch = std::atoi(argValue(argc, argv, "--pitch", "0").c_str());
    const Catalog catalog = loadCatalog(catalogJsonFor(argc, argv, exeDir()), packsRoot);
    const CatalogVoice *voice = nullptr;
    for (const auto &v : catalog.voices)
        if (v.id == voiceId) voice = &v;
    if (!voice) {
        std::fprintf(stderr, "unknown voice: %s (try list-voices)\n", voiceId.c_str());
        return 1;
    }
    Wav in;
    if (!readWav(argv[2], in)) {
        std::fprintf(stderr, "cannot read WAV: %s\n", argv[2]);
        return 1;
    }
    const std::vector<float> at16k =
        in.sampleRate == 16000 ? in.samples : resampleLinear(in.samples, 16000.0 / in.sampleRate);
    beatrice::Stream engine(voice->builtin ? modelsDir : voice->modelsDir, voice->speaker);
    std::vector<float> converted;
    converted.reserve(at16k.size() * 3);
    const int shift = std::clamp(voice->pitch + pitch, -12, 12);
    for (std::size_t off = 0; off + 160 <= at16k.size(); off += 160) {
        auto y = engine.push(at16k.data() + off, shift);
        converted.insert(converted.end(), y.begin(), y.end());
    }
    const std::vector<float> out48 = resampleLinear(converted, 3.0);
    if (!writeWav(argv[3], out48, 48000)) {
        std::fprintf(stderr, "cannot write WAV: %s\n", argv[3]);
        return 1;
    }
    std::printf("converted %s -> %s (%zu samples @48k)\n", argv[2], argv[3], out48.size());
    return 0;
}

int cmdCheck(int argc, char **argv) {
    (void)argc; (void)argv;
    const std::string modelsDir = argValue(argc, argv, "--models-dir", exeDir() + "/models");
    const bool phone = std::ifstream(modelsDir + "/phone.weights").good();
    const bool pitch = std::ifstream(modelsDir + "/pitch.weights").good();
    std::printf("models: phone=%d pitch=%d (%s)\n", int(phone), int(pitch), modelsDir.c_str());
    return (phone && pitch) ? 0 : 1;
}

}  // namespace

int main(int argc, char **argv) {
    if (argc < 2) {
        std::fprintf(stderr,
                     "usage: voracle-cli <list-voices|list-devices|validate-pack|convert|--check> ...\n");
        return 2;
    }
    const std::string cmd = argv[1];
    if (cmd == "--help" || cmd == "-h" || cmd == "help") {
        std::printf(
            "voracle-cli — headless Voracle commands (offline)\n"
            "  list-voices [--models-dir DIR] [--packs-root DIR] [--catalog FILE]\n"
            "  list-devices\n"
            "  validate-pack <pack.zip>\n"
            "  convert <in.wav> <out.wav> --voice <id> [--pitch N] [--catalog FILE]\n"
            "            [--models-dir DIR] [--packs-root DIR]\n"
            "  --check [--models-dir DIR]\n");
        return 0;
    }
    if (cmd == "list-voices") return cmdListVoices(argc, argv);
    if (cmd == "list-devices") return cmdListDevices();
    if (cmd == "validate-pack") return cmdValidatePack(argc, argv);
    if (cmd == "convert") return cmdConvert(argc, argv);
    if (cmd == "--check" || cmd == "check") return cmdCheck(argc, argv);
    std::fprintf(stderr, "unknown command: %s\n", cmd.c_str());
    return 2;
}
