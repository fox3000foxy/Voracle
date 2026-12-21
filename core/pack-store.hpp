#pragma once
// GUI-independent voice-pack validation and storage (2.6.0 phase 2).
//
// A pack is a ZIP with pack.json + voice-catalog.json at the root and the
// native Beatrice weights under models/. Validation rules are identical
// to the Qt store they were extracted from (apps/desktop/voice-packs.cpp):
// exact model set/sizes, contiguous speaker indices, integer pitch in
// -12..12, unique voice ids, PNG-header-checked icons (<=1 MiB, <=512px),
// 2 GiB total cap, no ZIP64/encryption/symlinks/unsafe paths. Imports are
// staged into <root>/.tmp-<id>-<rand>/ and renamed into place only when
// fully valid, so a failed import never leaves a broken pack behind.
// Storage layout is unchanged (<root>/<pack_id>/ with pack.json,
// voice-catalog.json, models/<weights>+manifest.json, optional icons),
// so packs installed by any frontend (or the Android store) load in all.
//
// Error messages are thrown as English source strings; pass a translator
// (the Qt store passes QCoreApplication::translate) to localize them.
#include <cstdint>
#include <functional>
#include <map>
#include <string>
#include <vector>

namespace voracle::core {

struct PackVoice {
    std::string id;      // un-namespaced inside a pack; short id if built-in
    std::string label;
    int speaker = 0;
    int pitch = 0;
};

struct PackInfo {
    std::string packId;
    std::string name;
    std::string version;
    std::vector<PackVoice> voices;  // un-namespaced (ids as in pack catalog)
    std::string directory;          // <root>/<pack_id>
    std::string modelsDir;          // <directory>/models
    std::string iconPath;           // <directory>/icon.png when present
    std::map<std::string, std::string> voiceIconPaths;  // voice id -> icons/<id>.png
};

struct CatalogVoice {
    std::string id;           // built-in: short id; pack: "<pack_id>:<voice_id>"
    std::string label;
    int speaker = 0;
    int pitch = 0;
    std::string packId;       // empty for built-in voices
    std::string modelsDir;    // per-voice model directory (pack voices only)
    std::string iconPath;     // icons/<voice_id>.png when the pack ships one
    bool builtin = true;
};

struct Catalog {
    std::vector<CatalogVoice> voices;  // built-in first, then pack voices
    std::vector<PackInfo> packs;
    CatalogVoice defaultVoice;
};

class PackStore {
public:
    using Translator = std::function<std::string(const char *)>;
    static constexpr std::int64_t kMaxTotalUncompressed = 2LL * 1024 * 1024 * 1024;
    static constexpr int kMaxEntries = 4096;
    static constexpr std::int64_t kMaxMetadataBytes = 16LL * 1024 * 1024;
    static constexpr std::int64_t kMaxIconBytes = 1024LL * 1024;
    static constexpr int kMaxIconDimension = 512;

    explicit PackStore(std::string rootDir, Translator translator = nullptr)
        : root_(std::move(rootDir)), translator_(std::move(translator)) {}

    // Tolerant scan: broken/incomplete packs are skipped, staging
    // leftovers (.tmp-*/.old-*) are cleaned up.
    std::vector<PackInfo> scan() const;
    // Validate and install a pack ZIP. Throws std::runtime_error with a
    // user-presentable message on any problem; the previous install is
    // left untouched unless the new pack is fully valid and not older.
    PackInfo importZip(const std::string &zipPath);
    // Removes an imported pack directory. Built-in voices live outside
    // this root, so they can never be deleted through here.
    bool remove(const std::string &packId);
    // Load one installed pack directory (throws on any problem).
    PackInfo load(const std::string &directory) const;

private:
    std::string root_;
    Translator translator_;
};

// Default persistent location for imported packs (per-user; never next
// to the executable when a data home exists).
std::string defaultPacksRootFor(const std::string &dataHome, const std::string &fallbackDir);

// Merge the built-in catalog (JSON text) with installed packs.
Catalog loadCatalog(const std::string &builtinJson, const std::string &packsRoot,
                    PackStore::Translator translator = nullptr);

}  // namespace voracle::core
