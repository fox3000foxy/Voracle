#pragma once
// Runtime voice packs for the Qt desktop build.
//
// A pack is a ZIP with pack.json + voice-catalog.json at the root and the
// native Beatrice weights under models/. Imports are strictly validated
// (exact model set/sizes, contiguous speaker indices, integer pitch in
// -12..12, unique voice IDs) and stored persistently under
// <AppData>/voice-packs/<pack_id>/, one directory per pack, so every voice
// runs from its own model directory. Built-in voices are never deletable;
// only imported packs can be removed.
//
// A pack may also carry an optional icon.png (pack icon) and one optional
// icons/<voice_id>.png per voice. Icons are PNG only, at most
// kMaxIconBytes bytes and kMaxIconDimension px per side; the actual PNG
// header dimensions are checked before any decoding. Iconless packs
// remain valid and render with a generic fallback.
//
// The ZIP reader is self-contained (central directory + zlib inflate) so
// entry names, sizes, CRCs and symlink flags are all verified before any
// file is written outside the staging directory.
#include <QBuffer>
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMap>
#include <QRegularExpression>
#include <QSet>
#include <QStandardPaths>
#include <QUuid>
#include <array>
#include <cmath>
#include <cstring>
#include <stdexcept>
#include <zlib.h>

namespace voracle::packs {

// The official Flamingo voices ship built in (see docs/voice-packs.md).
// A runtime pack with this id would only duplicate them, so it is refused
// at import, scan and delete time; the canonical runtime ZIP is converted
// from the pinned official pack with tools/official-flamingo-pack.py.
inline constexpr const char *kOfficialPackId = "official-flamingo";

// Optional pack/voice icons: PNG only, size- and dimension-capped.
inline constexpr qint64 kMaxIconBytes = 1024LL * 1024;
inline constexpr int kMaxIconDimension = 512;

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
    QString defaultVoiceId;  // un-namespaced voice id inside the pack
    QList<Voice> voices;     // un-namespaced (ids as in the pack catalog)
    QString directory;       // <root>/<pack_id>
    QString modelsDir;       // <directory>/models
    QString iconPath;        // <directory>/icon.png when the pack ships one
    QMap<QString, QString> voiceIconPaths;  // un-namespaced voice id -> icons/<id>.png
};

inline bool isValidPackId(const QString &id) {
    static const QRegularExpression re(QStringLiteral(R"(^[a-z0-9][a-z0-9._-]*$)"));
    if (id.size() < 1 || id.size() > 64 || !re.match(id).hasMatch()) return false;
    QChar last = id.back();
    if (!((last >= 'a' && last <= 'z') || (last >= '0' && last <= '9'))) return false;
    if (id.contains(QStringLiteral(".."))) return false;
    static const QSet<QString> reserved = [] {
        QSet<QString> s{QStringLiteral("con"), QStringLiteral("prn"), QStringLiteral("aux"), QStringLiteral("nul")};
        for (int i = 1; i <= 9; ++i) {
            s.insert(QStringLiteral("com%1").arg(i));
            s.insert(QStringLiteral("lpt%1").arg(i));
        }
        return s;
    }();
    return !reserved.contains(id.split(QLatin1Char('.')).first());
}

inline bool isValidVoiceId(const QString &id) {
    static const QRegularExpression re(QStringLiteral(R"(^[A-Za-z0-9][A-Za-z0-9._-]*$)"));
    if (id.size() < 1 || id.size() > 64 || !re.match(id).hasMatch()) return false;
    QChar last = id.back();
    if (!((last >= 'a' && last <= 'z') || (last >= 'A' && last <= 'Z') || (last >= '0' && last <= '9'))) return false;
    return !id.contains(QStringLiteral(".."));
}

inline QString namespacedId(const QString &packId, const QString &voiceId) {
    return packId + QLatin1Char(':') + voiceId;
}

namespace detail {

inline bool jsonInt(const QJsonValue &v, int &out) {
    if (!v.isDouble()) return false;
    double d = v.toDouble();
    if (!std::isfinite(d) || d != std::trunc(d) || d < -2147483648.0 || d > 2147483647.0) return false;
    out = static_cast<int>(d);
    return true;
}

// Error messages are user-presentable (shown in dialogs), so they go
// through the "VoicePackStore" translation context like UI strings.
inline std::string translated(const char *message) {
    return QCoreApplication::translate("VoicePackStore", message).toStdString();
}
inline void require(bool condition, const char *message) {
    if (!condition) throw std::runtime_error(translated(message));
}

inline QString cleanText(const QJsonValue &v, const char *message, int maxLength) {
    QString s = v.toString();
    if (!v.isString() || s.trimmed().isEmpty() || s.size() > maxLength) throw std::runtime_error(translated(message));
    for (QChar c : s)
        if (c.unicode() < 32) throw std::runtime_error(translated(message));
    return s;
}

struct PackMeta { QString packId, name, version; };

inline PackMeta parsePackJson(const QByteArray &bytes) {
    QJsonParseError err{};
    auto doc = QJsonDocument::fromJson(bytes, &err);
    require(!doc.isNull() && doc.isObject(), "Invalid pack.json");
    QJsonObject obj = doc.object();
    int schema = 0;
    require(jsonInt(obj.value(QStringLiteral("schema_version")), schema) && schema == 1, "Invalid pack schema");
    PackMeta meta;
    meta.packId = obj.value(QStringLiteral("pack_id")).toString();
    require(isValidPackId(meta.packId), "Invalid pack ID");
    meta.name = cleanText(obj.value(QStringLiteral("pack_name")), "Invalid pack name", 128);
    static const QRegularExpression ver(QStringLiteral(R"(^[0-9]+\.[0-9]+\.[0-9]+$)"));
    meta.version = obj.value(QStringLiteral("version")).toString();
    require(ver.match(meta.version).hasMatch(), "Invalid version");
    return meta;
}

// Returns default voice id (un-namespaced) and fills voices (un-namespaced).
inline QString parseCatalog(const QByteArray &bytes, QList<Voice> &voices) {
    QJsonParseError err{};
    auto doc = QJsonDocument::fromJson(bytes, &err);
    require(!doc.isNull() && doc.isObject(), "Invalid voice-catalog.json");
    QJsonObject obj = doc.object();
    int schema = 0;
    require(jsonInt(obj.value(QStringLiteral("schema_version")), schema) && schema == 1, "Invalid voice catalog");
    QJsonArray array = obj.value(QStringLiteral("voices")).toArray();
    require(!array.isEmpty(), "Invalid voice catalog");
    voices.clear();
    QSet<QString> ids;
    QList<int> speakers;
    for (const QJsonValue &entry : array) {
        require(entry.isObject(), "Invalid voice catalog");
        QJsonObject v = entry.toObject();
        Voice voice;
        voice.id = v.value(QStringLiteral("id")).toString();
        require(isValidVoiceId(voice.id), "Invalid voice ID");
        require(!ids.contains(voice.id), "Duplicate voice ID");
        ids.insert(voice.id);
        voice.label = cleanText(v.value(QStringLiteral("label")), "Invalid voice label", 256);
        require(jsonInt(v.value(QStringLiteral("speaker")), voice.speaker), "Invalid speaker index");
        require(jsonInt(v.value(QStringLiteral("pitch")), voice.pitch), "Invalid pitch");
        require(voice.pitch >= -12 && voice.pitch <= 12, "Invalid pitch");
        speakers.append(voice.speaker);
        voices.append(voice);
    }
    QSet<int> expected;
    for (int i = 0; i < (int)voices.size(); ++i) expected.insert(i);
    require(QSet<int>(speakers.begin(), speakers.end()) == expected, "Speaker indices must be contiguous");
    QString def = obj.value(QStringLiteral("default_voice")).toString();
    require(ids.contains(def), "Invalid default voice");
    return def;
}

// Exact native layout sizes for the Beatrice native weights.
inline QMap<QString, qint64> expectedModels(const QSet<QString> &files, int voiceCount) {
    QMap<QString, qint64> sizes{{QStringLiteral("phone.weights"), 14541440},
                                 {QStringLiteral("pitch.weights"), 7019116}};
    if (files.contains(QStringLiteral("vocoder-shared-v1.weights"))) {
        sizes.insert(QStringLiteral("vocoder-shared-v1.weights"), 17465356);
        for (int i = 0; i < voiceCount; ++i)
            sizes.insert(QStringLiteral("speaker-%1.weights").arg(i), 1573888);
    } else {
        for (int i = 0; i < voiceCount; ++i)
            sizes.insert(QStringLiteral("vocoder-%1.weights").arg(i), 17465356);
    }
    const QList<QString> keys = sizes.keys();
    require(files == QSet<QString>(keys.begin(), keys.end()),
            "Unexpected or missing model files");
    return sizes;
}

inline int compareVersions(const QString &a, const QString &b) {
    auto pa = a.split(QLatin1Char('.'));
    auto pb = b.split(QLatin1Char('.'));
    for (int i = 0; i < 3; ++i) {
        int va = pa.value(i).toInt(), vb = pb.value(i).toInt();
        if (va != vb) return va < vb ? -1 : 1;
    }
    return 0;
}

inline bool isSafeEntryName(const QString &name) {
    if (name.isEmpty() || name.startsWith(QLatin1Char('/'))) return false;
    if (name.contains(QLatin1Char('\\')) || name.contains(QLatin1Char(':'))) return false;
    for (QChar c : name)
        if (c.unicode() < 32) return false;
    return !name.split(QLatin1Char('/')).contains(QStringLiteral(".."));
}

// Validates a PNG icon from its header bytes only: signature, IHDR chunk
// and pixel dimensions (1..kMaxIconDimension per side). Rejecting oversized
// images here keeps any real decoder away from untrusted data.
inline void validatePngIcon(const QByteArray &bytes, const char *label) {
    require(bytes.size() >= 24 && bytes.size() <= qsizetype(kMaxIconBytes), label);
    const uchar *b = reinterpret_cast<const uchar *>(bytes.constData());
    static const uchar kSignature[8] = {0x89, 0x50, 0x4E, 0x47, 0x0D, 0x0A, 0x1A, 0x0A};
    require(std::memcmp(b, kSignature, 8) == 0, label);
    require(std::memcmp(b + 12, "IHDR", 4) == 0, label);
    auto be32 = [](const uchar *p) {
        return (quint32(p[0]) << 24) | (quint32(p[1]) << 16) | (quint32(p[2]) << 8) | quint32(p[3]);
    };
    quint32 width = be32(b + 16), height = be32(b + 20);
    require(width >= 1 && width <= quint32(kMaxIconDimension) &&
                height >= 1 && height <= quint32(kMaxIconDimension),
            label);
}

inline bool isJunkEntry(const QString &name) {
    return name.startsWith(QStringLiteral("__MACOSX/")) ||
           name == QStringLiteral(".DS_Store") || name.endsWith(QStringLiteral("/.DS_Store"));
}

// ---------------- ZIP reading ----------------

struct ZipEntry {
    QString name;
    quint16 method = 0;
    quint32 crc = 0;
    quint64 compressedSize = 0;
    quint64 size = 0;
    quint64 localOffset = 0;
    bool directory = false;
};

inline quint16 le16(const uchar *p) { return quint16(p[0] | (p[1] << 8)); }
inline quint32 le32(const uchar *p) {
    return quint32(p[0]) | (quint32(p[1]) << 8) | (quint32(p[2]) << 16) | (quint32(p[3]) << 24);
}

inline QList<ZipEntry> parseZip(const uchar *data, qsizetype total) {
    require(total >= 22, "Invalid ZIP file");
    // Locate the End Of Central Directory record by scanning backwards.
    qsizetype eocd = -1;
    qsizetype scanStart = qMax<qsizetype>(0, total - (65536 + 22));
    for (qsizetype i = total - 22; i >= scanStart; --i) {
        if (le32(data + i) == 0x06054b50u) { eocd = i; break; }
    }
    require(eocd >= 0, "Invalid ZIP file");
    quint16 count = le16(data + eocd + 10);
    quint32 cdSize = le32(data + eocd + 12);
    quint32 cdOffset = le32(data + eocd + 16);
    require(count != 0xFFFF && cdSize != 0xFFFFFFFFu && cdOffset != 0xFFFFFFFFu, "ZIP64 packs are not supported");
    require(cdOffset + cdSize <= quint64(total), "Invalid ZIP file");

    QList<ZipEntry> entries;
    const uchar *p = data + cdOffset;
    const uchar *cdEnd = p + cdSize;
    for (quint32 i = 0; i < count; ++i) {
        require(p + 46 <= cdEnd && le32(p) == 0x02014b50u, "Invalid ZIP file");
        quint16 flags = le16(p + 8);
        require(!(flags & 0x1), "Encrypted ZIP entries are not supported");
        quint32 externalAttrs = le32(p + 38);
        require(((externalAttrs >> 16) & 0xF000) != 0xA000, "ZIP symlink forbidden");
        ZipEntry e;
        e.method = le16(p + 10);
        e.crc = le32(p + 16);
        e.compressedSize = le32(p + 20);
        e.size = le32(p + 24);
        quint16 nameLen = le16(p + 28);
        quint16 extraLen = le16(p + 30);
        quint16 commentLen = le16(p + 32);
        e.localOffset = le32(p + 42);
        require(p + 46 + nameLen + extraLen + commentLen <= cdEnd, "Invalid ZIP file");
        e.name = QString::fromUtf8(reinterpret_cast<const char *>(p + 46), nameLen);
        e.directory = e.name.endsWith(QLatin1Char('/'));
        entries.append(e);
        p += 46 + nameLen + extraLen + commentLen;
    }
    return entries;
}

inline void extractEntry(const uchar *data, qsizetype total, const ZipEntry &e, QIODevice &out) {
    require(e.localOffset + 30 <= quint64(total) && le32(data + e.localOffset) == 0x04034b50u,
            "Invalid ZIP file");
    const uchar *lp = data + e.localOffset;
    quint16 nameLen = le16(lp + 26);
    quint16 extraLen = le16(lp + 28);
    quint64 dataOffset = e.localOffset + 30 + nameLen + extraLen;
    require(dataOffset + e.compressedSize <= quint64(total), "Invalid ZIP file");
    const uchar *src = data + dataOffset;

    uLong crc = crc32(0L, Z_NULL, 0);
    quint64 written = 0;
    auto sink = [&](const uchar *chunk, qsizetype n) {
        require(n == 0 || out.write(reinterpret_cast<const char *>(chunk), n) == n, "Cannot write pack file");
        crc = crc32(crc, chunk, static_cast<uInt>(n));
        written += quint64(n);
    };
    if (e.method == 0) {
        require(e.compressedSize == e.size, "Invalid ZIP file");
        sink(src, qsizetype(e.compressedSize));
    } else if (e.method == 8) {
        z_stream zs{};
        zs.next_in = const_cast<Bytef *>(src);
        zs.avail_in = static_cast<uInt>(e.compressedSize);
        require(inflateInit2(&zs, -MAX_WBITS) == Z_OK, "Invalid ZIP file");
        std::array<uchar, 64 * 1024> buf{};
        int ret = Z_OK;
        while (ret == Z_OK) {
            zs.next_out = buf.data();
            zs.avail_out = static_cast<uInt>(buf.size());
            ret = inflate(&zs, Z_NO_FLUSH);
            qsizetype produced = qsizetype(buf.size()) - zs.avail_out;
            if (produced > 0) sink(buf.data(), produced);
            require(written <= e.size, "Invalid ZIP entry size");
            if (ret == Z_STREAM_END) break;
            require(ret == Z_OK || ret == Z_BUF_ERROR, "Invalid ZIP file");
            if (ret == Z_BUF_ERROR) break;
        }
        inflateEnd(&zs);
        require(ret == Z_STREAM_END, "Invalid ZIP file");
    } else {
        require(false, "Unsupported ZIP compression");
    }
    require(written == e.size, "Invalid ZIP entry size");
    require(quint32(crc) == e.crc, "ZIP entry CRC mismatch");
}

// Read a small metadata file from an installed pack directory.
inline QByteArray readInstalled(const QString &path, const char *label) {
    QFile f(path);
    require(f.exists(), label);
    require(f.size() <= 16 * 1024 * 1024, label);
    require(f.open(QIODevice::ReadOnly), label);
    return f.readAll();
}

}  // namespace detail

class VoicePackStore {
public:
    static constexpr qint64 kMaxTotalUncompressed = 2LL * 1024 * 1024 * 1024;
    static constexpr int kMaxEntries = 4096;
    static constexpr qint64 kMaxMetadataBytes = 16LL * 1024 * 1024;

    explicit VoicePackStore(QString rootDir) : root_(std::move(rootDir)) {}

    const QString &rootDir() const { return root_; }

    // Tolerant scan: broken/incomplete packs are skipped, staging leftovers
    // (.tmp-*) are cleaned up.
    QList<PackInfo> scan() const {
        QDir root(root_);
        root.mkpath(QStringLiteral("."));
        const auto children = root.entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name);
        for (const QFileInfo &child : children) {
            if (child.fileName().startsWith(QStringLiteral(".tmp-")) ||
                child.fileName().startsWith(QStringLiteral(".old-")))
                QDir(child.filePath()).removeRecursively();
        }
        QList<PackInfo> packs;
        for (const QFileInfo &child : children) {
            if (!isValidPackId(child.fileName())) continue;
            try {
                packs.append(load(child.filePath()));
            } catch (const std::exception &) {
                // Never let a damaged pack break the app.
            }
        }
        return packs;
    }

    // Validate and install a pack ZIP. Throws std::runtime_error with a
    // user-presentable message on any problem; the previous install (if
    // any) is left untouched unless the new pack is fully valid and its
    // version is not older than the installed one.
    PackInfo importZip(const QString &zipPath) {
        QFile zipFile(zipPath);
        detail::require(zipFile.exists(), "Missing ZIP file");
        detail::require(zipFile.open(QIODevice::ReadOnly), "Cannot read ZIP file");
        qsizetype total = zipFile.size();
        uchar *mapped = zipFile.map(0, total);
        detail::require(mapped != nullptr, "Cannot read ZIP file");

        QList<detail::ZipEntry> raw = detail::parseZip(mapped, total);
        detail::require(raw.size() <= kMaxEntries, "Too many ZIP entries");

        QMap<QString, detail::ZipEntry> entries;
        QSet<QString> seen;
        qint64 totalUncompressed = 0;
        for (const auto &entry : raw) {
            QString name = entry.name;
            if (entry.directory) {
                QString dir = name;
                while (dir.endsWith(QLatin1Char('/'))) dir.chop(1);
                while (dir.startsWith(QStringLiteral("./"))) dir.remove(0, 2);
                detail::require(dir.isEmpty() || dir == QStringLiteral(".") || dir == QStringLiteral("models") ||
                                    dir == QStringLiteral("icons"),
                                "Unexpected directory in ZIP");
                continue;
            }
            while (name.startsWith(QStringLiteral("./"))) name.remove(0, 2);
            detail::require(detail::isSafeEntryName(name), "Unsafe ZIP path");
            detail::require(!seen.contains(name), "Duplicate ZIP entry");
            seen.insert(name);
            totalUncompressed += qint64(entry.size);
            detail::require(totalUncompressed <= kMaxTotalUncompressed, "Pack exceeds 2 GiB");
            if (detail::isJunkEntry(name)) continue;
            detail::ZipEntry normalized = entry;
            normalized.name = name;
            entries.insert(name, normalized);
        }

        auto findBytes = [&](const QString &name, const char *label) -> QByteArray {
            auto it = entries.constFind(name);
            detail::require(it != entries.constEnd(), label);
            detail::require(it->size <= quint64(kMaxMetadataBytes), label);
            QBuffer buffer;
            detail::require(buffer.open(QIODevice::WriteOnly), "Cannot stage pack");
            detail::extractEntry(mapped, total, it.value(), buffer);
            return buffer.data();
        };

        QByteArray packBytes = findBytes(QStringLiteral("pack.json"), "Missing pack.json (files must be at ZIP root)");
        detail::PackMeta meta = detail::parsePackJson(packBytes);
        detail::require(meta.packId != QLatin1String(kOfficialPackId),
                        "Official Flamingo voices are already built in; this pack was not imported");
        QByteArray catalogBytes = findBytes(QStringLiteral("voice-catalog.json"), "Missing voice-catalog.json (files must be at ZIP root)");
        QList<Voice> voices;
        detail::parseCatalog(catalogBytes, voices);

        QSet<QString> catalogVoiceIds;
        for (const Voice &voice : voices) catalogVoiceIds.insert(voice.id);
        for (const QString &name : entries.keys()) {
            if (name == QStringLiteral("pack.json") || name == QStringLiteral("voice-catalog.json") ||
                name == QStringLiteral("icon.png"))
                continue;
            if (name.startsWith(QStringLiteral("icons/"))) {
                QString iconName = name.mid(6);
                detail::require(!iconName.contains(QLatin1Char('/')) &&
                                    iconName.endsWith(QStringLiteral(".png")) &&
                                    catalogVoiceIds.contains(iconName.chopped(4)),
                                "Unexpected entry in ZIP");
                continue;
            }
            detail::require(name.startsWith(QStringLiteral("models/")), "Unexpected entry in ZIP");
        }

        // Optional icons: size-capped and PNG-header-checked before install.
        QByteArray iconBytes;
        bool hasIcon = entries.contains(QStringLiteral("icon.png"));
        if (hasIcon) {
            const auto &entry = entries.value(QStringLiteral("icon.png"));
            detail::require(entry.size <= quint64(kMaxIconBytes), "PNG icon too large");
            QBuffer buffer;
            detail::require(buffer.open(QIODevice::WriteOnly), "Cannot stage pack");
            detail::extractEntry(mapped, total, entry, buffer);
            iconBytes = buffer.data();
            detail::validatePngIcon(iconBytes, "Invalid PNG icon: icon.png");
        }
        QMap<QString, QByteArray> voiceIconBytes;
        for (const Voice &voice : voices) {
            QString entryName = QStringLiteral("icons/%1.png").arg(voice.id);
            auto it = entries.constFind(entryName);
            if (it == entries.constEnd()) continue;
            detail::require(it->size <= quint64(kMaxIconBytes), "PNG icon too large");
            QBuffer buffer;
            detail::require(buffer.open(QIODevice::WriteOnly), "Cannot stage pack");
            detail::extractEntry(mapped, total, it.value(), buffer);
            QByteArray bytes = buffer.data();
            detail::validatePngIcon(bytes, "Invalid PNG icon");
            voiceIconBytes.insert(voice.id, bytes);
        }
        QSet<QString> modelNames;
        for (const QString &name : entries.keys())
            if (name.startsWith(QStringLiteral("models/"))) modelNames.insert(name.mid(7));
        for (const QString &name : modelNames)
            detail::require(!name.contains(QLatin1Char('/')), "Unexpected entry in ZIP");
        QMap<QString, qint64> expected = detail::expectedModels(modelNames, voices.size());
        for (auto it = expected.constBegin(); it != expected.constEnd(); ++it) {
            const auto &entry = entries.value(QStringLiteral("models/") + it.key());
            detail::require(entry.size == quint64(it.value()), "Invalid model file size");
        }

        QDir root(root_);
        root.mkpath(QStringLiteral("."));
        QString destination = root.filePath(meta.packId);
        if (QFileInfo::exists(destination)) {
            bool existingValid = false;
            QString existingVersion;
            try {
                PackInfo existing = load(destination);
                existingValid = true;
                existingVersion = existing.version;
            } catch (...) {
                // Corrupt existing install: replacement is allowed.
            }
            if (existingValid)
                detail::require(detail::compareVersions(meta.version, existingVersion) >= 0,
                                "Older version than installed pack");
        }

        QString staging = root.filePath(QStringLiteral(".tmp-%1-%2").arg(meta.packId, uniqueSuffix()));
        bool staged = false;
        try {
            QDir stagingDir(staging);
            detail::require(stagingDir.mkpath(QStringLiteral("models")), "Cannot create staging directory");
            staged = true;
            for (auto it = expected.constBegin(); it != expected.constEnd(); ++it) {
                QFile out(stagingDir.filePath(QStringLiteral("models/") + it.key()));
                detail::require(out.open(QIODevice::WriteOnly), "Cannot write pack file");
                detail::extractEntry(mapped, total,
                                     entries.value(QStringLiteral("models/") + it.key()), out);
            }
            writeFile(stagingDir.filePath(QStringLiteral("pack.json")), packBytes);
            writeFile(stagingDir.filePath(QStringLiteral("voice-catalog.json")), catalogBytes);
            if (hasIcon) writeFile(stagingDir.filePath(QStringLiteral("icon.png")), iconBytes);
            if (!voiceIconBytes.isEmpty()) {
                detail::require(stagingDir.mkpath(QStringLiteral("icons")), "Cannot create staging icons directory");
                for (auto it = voiceIconBytes.constBegin(); it != voiceIconBytes.constEnd(); ++it)
                    writeFile(stagingDir.filePath(QStringLiteral("icons/%1.png").arg(it.key())), it.value());
            }
            writePackManifest(stagingDir.filePath(QStringLiteral("models")));

            QString previous;
            if (QFileInfo::exists(destination)) {
                previous = root.filePath(QStringLiteral(".old-%1-%2").arg(meta.packId, uniqueSuffix()));
                detail::require(root.rename(QFileInfo(destination).fileName(), QFileInfo(previous).fileName()),
                                "Cannot replace pack");
                try {
                    detail::require(root.rename(QFileInfo(staging).fileName(), QFileInfo(destination).fileName()),
                                    "Cannot install pack");
                } catch (...) {
                    root.rename(QFileInfo(previous).fileName(), QFileInfo(destination).fileName());
                    throw;
                }
                QDir(previous).removeRecursively();
                staged = false;
            } else {
                detail::require(root.rename(QFileInfo(staging).fileName(), QFileInfo(destination).fileName()),
                                "Cannot install pack");
                staged = false;
            }
        } catch (...) {
            if (staged) QDir(staging).removeRecursively();
            throw;
        }
        return load(destination);
    }

    // Removes an imported pack directory. Built-in voices live outside this
    // root, so they can never be deleted through here.
    bool remove(const QString &packId) {
        if (!isValidPackId(packId) || packId == QLatin1String(kOfficialPackId)) return false;
        QDir root(root_);
        QString canonicalRoot = root.canonicalPath();
        QString target = root.filePath(packId);
        if (QFileInfo(target).canonicalPath() != canonicalRoot) return false;
        if (!QFileInfo::exists(target)) return false;
        return QDir(target).removeRecursively();
    }

private:
    static void writeFile(const QString &path, const QByteArray &bytes) {
        QFile f(path);
        detail::require(f.open(QIODevice::WriteOnly), "Cannot write pack file");
        detail::require(f.write(bytes) == bytes.size(), "Cannot write pack file");
    }

    static QString uniqueSuffix() {
        return QUuid::createUuid().toString(QUuid::WithoutBraces).left(8);
    }

    static void writePackManifest(const QString &modelsDir) {
        QJsonObject hashes;
        QDir models(modelsDir);
        for (const QFileInfo &info : models.entryInfoList({QStringLiteral("*.weights")}, QDir::Files)) {
            QFile f(info.filePath());
            detail::require(f.open(QIODevice::ReadOnly), "Cannot read model file");
            QCryptographicHash hash(QCryptographicHash::Sha256);
            detail::require(hash.addData(&f), "Cannot read model file");
            hashes.insert(info.fileName(), QString::fromLatin1(hash.result().toHex()));
        }
        writeFile(models.filePath(QStringLiteral("manifest.json")),
                  QJsonDocument(hashes).toJson(QJsonDocument::Compact));
    }

    PackInfo load(const QString &directory) const {
        detail::PackMeta meta = detail::parsePackJson(
            detail::readInstalled(directory + QStringLiteral("/pack.json"), "Missing pack.json"));
        detail::require(meta.packId != QLatin1String(kOfficialPackId),
                        "Official pack is built in, not a runtime pack");
        detail::require(meta.packId == QFileInfo(directory).fileName(), "Pack directory mismatch");
        QList<Voice> voices;
        QString defaultVoice = detail::parseCatalog(
            detail::readInstalled(directory + QStringLiteral("/voice-catalog.json"), "Missing voice-catalog.json"),
            voices);
        QDir modelsDir(directory + QStringLiteral("/models"));
        QSet<QString> files;
        QMap<QString, qint64> actual;
        for (const QFileInfo &info : modelsDir.entryInfoList(QDir::Files)) {
            if (info.fileName() == QStringLiteral("manifest.json")) continue;
            files.insert(info.fileName());
            actual.insert(info.fileName(), info.size());
        }
        QMap<QString, qint64> expected = detail::expectedModels(files, voices.size());
        for (auto it = expected.constBegin(); it != expected.constEnd(); ++it)
            detail::require(actual.value(it.key()) == it.value(), "Invalid model file size");

        // Optional icons: validated when present, absent entirely is fine.
        QString packIconPath;
        QFileInfo iconInfo(directory + QStringLiteral("/icon.png"));
        if (iconInfo.exists()) {
            detail::require(iconInfo.isFile() && iconInfo.size() <= kMaxIconBytes,
                            "PNG icon too large: icon.png");
            QFile iconFile(iconInfo.filePath());
            detail::require(iconFile.open(QIODevice::ReadOnly), "Invalid PNG icon: icon.png");
            detail::validatePngIcon(iconFile.readAll(), "Invalid PNG icon: icon.png");
            packIconPath = iconInfo.filePath();
        }
        QMap<QString, QString> voiceIconPaths;
        QDir iconsDir(directory + QStringLiteral("/icons"));
        if (iconsDir.exists()) {
            QSet<QString> voiceIds;
            for (const Voice &voice : voices) voiceIds.insert(voice.id);
            for (const QFileInfo &info : iconsDir.entryInfoList(QDir::Files | QDir::NoDotAndDotDot)) {
                detail::require(info.isFile() && info.fileName().endsWith(QStringLiteral(".png")),
                                "Unexpected icon entry");
                QString voiceId = info.fileName().chopped(4);
                detail::require(voiceIds.contains(voiceId), "Icon for unknown voice");
                detail::require(info.size() <= kMaxIconBytes, "PNG icon too large");
                QFile iconFile(info.filePath());
                detail::require(iconFile.open(QIODevice::ReadOnly), "Invalid PNG icon");
                detail::validatePngIcon(iconFile.readAll(), "Invalid PNG icon");
                voiceIconPaths.insert(voiceId, info.filePath());
            }
        }

        PackInfo pack;
        pack.packId = meta.packId;
        pack.name = meta.name;
        pack.version = meta.version;
        pack.defaultVoiceId = defaultVoice;
        pack.voices = voices;
        pack.directory = directory;
        pack.modelsDir = modelsDir.path();
        pack.iconPath = packIconPath;
        pack.voiceIconPaths = voiceIconPaths;
        return pack;
    }

    QString root_;
};

// Default persistent location for imported packs.
inline QString defaultPacksRoot() {
    QString appData = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
    if (!appData.isEmpty()) return appData + QStringLiteral("/voice-packs");
    return QDir(QCoreApplication::applicationDirPath()).filePath(QStringLiteral("voice-packs"));
}

struct Catalog {
    QList<Voice> voices;       // built-in first, then pack voices
    QList<PackInfo> packs;
    Voice defaultVoice;
};

// Merge the built-in catalog (resource) with installed packs. Pack voice
// IDs are "<pack_id>:<voice_id>"; every pack voice carries its own
// modelsDir so the engine loads that voice from its own directory.
inline Catalog loadCatalog(const QJsonObject &builtin, const QString &packsRoot) {
    Catalog catalog;
    QList<Voice> builtinVoices;
    QJsonArray array = builtin.value(QStringLiteral("voices")).toArray();
    for (const QJsonValue &entry : array) {
        QJsonObject v = entry.toObject();
        Voice voice;
        voice.id = v.value(QStringLiteral("id")).toString();
        voice.label = v.value(QStringLiteral("label")).toString();
        voice.speaker = v.value(QStringLiteral("speaker")).toInt();
        voice.pitch = v.value(QStringLiteral("pitch")).toInt();
        voice.builtin = true;
        builtinVoices.append(voice);
    }

    VoicePackStore store(packsRoot);
    catalog.packs = store.scan();
    QList<Voice> packVoices;
    for (const PackInfo &pack : catalog.packs) {
        for (Voice voice : pack.voices) {
            voice.iconPath = pack.voiceIconPaths.value(voice.id);
            voice.id = namespacedId(pack.packId, voice.id);
            voice.packId = pack.packId;
            voice.modelsDir = pack.modelsDir;
            voice.builtin = false;
            packVoices.append(voice);
        }
    }
    catalog.voices = builtinVoices + packVoices;

    QString defaultId = builtin.value(QStringLiteral("default_voice")).toString();
    catalog.defaultVoice = builtinVoices.isEmpty() ? Voice() : builtinVoices.first();
    for (const Voice &voice : builtinVoices) {
        if (voice.id == defaultId) {
            catalog.defaultVoice = voice;
            break;
        }
    }
    return catalog;
}

}  // namespace voracle::packs
