#pragma once
// Runtime voice packs for the Qt desktop build.
//
// Qt-facing surface over the GUI-independent store in core/pack-store.hpp
// (2.6.0 phase 2): all validation/storage logic lives there so the Qt
// frontend, the FLTK frontend, the CLI and headless runs share identical
// rules. This header keeps the historical QString/QList types; conversion
// happens once at the edge. Rules recap: a pack is a ZIP with pack.json +
// voice-catalog.json at the root and the native Beatrice weights under
// models/, strictly validated (exact model set/sizes, contiguous speaker
// indices, integer pitch in -12..12, unique voice IDs) and stored under
// <AppData>/voice-packs/<pack_id>/. Built-in voices are never deletable.
#include <QByteArray>
#include <QJsonObject>
#include <QList>
#include <QMap>
#include <QRegularExpression>
#include <QSet>
#include "pack-ids.hpp"
#include "pack-store.hpp"

namespace voracle::packs {

// Identifier shape rules live GUI-independently in core/pack-ids.hpp.
inline constexpr const char *kOfficialPackId = ::voracle::core::kOfficialPackId;

// Optional pack/voice icons: PNG only, size- and dimension-capped.
inline constexpr qint64 kMaxIconBytes = ::voracle::core::PackStore::kMaxIconBytes;
inline constexpr int kMaxIconDimension = ::voracle::core::PackStore::kMaxIconDimension;

struct Voice {
    QString id;           // built-in: short id; pack: "<pack_id>:<voice_id>"
    QString label;
    int speaker = 0;
    int pitch = 0;
    QString packId;       // empty for built-in voices
    QString modelsDir;    // per-voice model directory (pack voices only)
    QString iconPath;     // icons/<voice_id>.png when the pack ships one
    bool builtin = true;
};

struct PackInfo {
    QString packId;
    QString name;
    QString version;
    QList<Voice> voices;     // un-namespaced (ids as in the pack catalog)
    QString directory;       // <root>/<pack_id>
    QString modelsDir;       // <directory>/models
    QString iconPath;        // <directory>/icon.png when the pack ships one
    QMap<QString, QString> voiceIconPaths;  // un-namespaced voice id -> icons/<id>.png
};

// Qt wrappers delegating to the GUI-independent rules in core/pack-ids.hpp.
inline bool isValidIdShape(const QString &id, const QRegularExpression &re, bool allowUpper) {
    const std::string shape = id.toStdString();
    const bool coreOk = allowUpper ? ::voracle::core::isValidVoiceIdShape(shape)
                                   : ::voracle::core::isValidPackIdShape(shape);
    return coreOk && re.match(id).hasMatch();
}

inline bool isValidPackId(const QString &id) {
    return ::voracle::core::isValidPackId(id.toStdString());
}

inline bool isValidVoiceId(const QString &id) {
    return ::voracle::core::isValidVoiceId(id.toStdString());
}

inline QString namespacedId(const QString &packId, const QString &voiceId) {
    return QString::fromStdString(
        ::voracle::core::namespacedId(packId.toStdString(), voiceId.toStdString()));
}

class VoicePackStore {
public:
    static constexpr qint64 kMaxTotalUncompressed =
        ::voracle::core::PackStore::kMaxTotalUncompressed;
    static constexpr int kMaxEntries = ::voracle::core::PackStore::kMaxEntries;
    static constexpr qint64 kMaxMetadataBytes =
        ::voracle::core::PackStore::kMaxMetadataBytes;
    explicit VoicePackStore(QString rootDir) : root_(std::move(rootDir)) {}
    // Tolerant scan: broken/incomplete packs are skipped, staging
    // leftovers (.tmp-*) are cleaned up.
    QList<PackInfo> scan() const;
    // Validate and install a pack ZIP. Throws std::runtime_error with a
    // user-presentable message on any problem; the previous install (if
    // any) is left untouched unless the new pack is fully valid and its
    // version is not older than the installed one.
    PackInfo importZip(const QString &zipPath);
    // Removes an imported pack directory. Built-in voices live outside this
    // root, so they can never be deleted through here.
    bool remove(const QString &packId);

private:
    QString root_;
};

// Default persistent location for imported packs.
QString defaultPacksRoot();

struct Catalog {
    QList<Voice> voices;       // built-in first, then pack voices
    QList<PackInfo> packs;
    Voice defaultVoice;
};

// Merge the built-in catalog (resource) with installed packs. Pack voice
// IDs are "<pack_id>:<voice_id>"; every pack voice carries its own
// modelsDir so the engine loads that voice from its own directory.
Catalog loadCatalog(const QJsonObject &builtin, const QString &packsRoot);

}  // namespace voracle::packs
