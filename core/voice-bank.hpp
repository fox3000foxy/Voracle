#pragma once
// Online voice bank: index format and on-disk layout. GUI-independent and
// network-free; the frontend downloads the files and hands them over here.
//
// Every bank voice was exported from one multi-speaker model, so voices
// share phone/pitch/vocoder weights and only add a speaker file. Installed
// voices live in one flat directory the engine can load directly:
//   <root>/index.json, <root>/portraits.bin
//   <root>/models/{phone,pitch,vocoder-shared-v1,speaker-N}.weights
#include <cstdint>
#include <string>
#include <vector>

namespace voracle::core {

struct BankFile {
    std::string name;  // plain file name, never a path
    std::int64_t size = 0;
    std::string sha256;
};

struct BankVoice {
    std::string id;     // "cloud:<name>"
    std::string label;
    bool female = false;
    int speaker = 0;
    int pitch = 0;      // default shift in semitones
    BankFile model, preview;
    std::int64_t portraitOffset = 0, portraitSize = 0;  // JPEG inside portraits.bin
};

struct BankIndex {
    std::vector<BankFile> shared;  // phone, pitch, vocoder-shared-v1
    BankFile portraits;
    std::vector<BankVoice> voices;
};

// Strict: unknown sizes, unsafe names or duplicate ids reject the index.
bool parseBankIndex(const std::string &json, BankIndex &out);
// Lower-case hex digest, empty when the file cannot be read.
std::string sha256File(const std::string &path);

}  // namespace voracle::core
