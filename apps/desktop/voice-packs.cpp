// Implementation of the runtime voice-pack store declared in voice-packs.hpp.
// Compiled once and linked into the desktop app and voice-packs-test.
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

#include "voice-packs.hpp"

namespace voracle::packs {

namespace detail {

struct PackMeta { QString packId, name, version; };

struct ZipEntry {
    QString name;
    quint16 method = 0;
    quint32 crc = 0;
    quint64 compressedSize = 0;
    quint64 size = 0;
    quint64 localOffset = 0;
    bool directory = false;
};

bool jsonInt(const QJsonValue &v, int &out) {
    if (!v.isDouble()) return false;
    double d = v.toDouble();
    if (!std::isfinite(d) || d != std::trunc(d) || d < -2147483648.0 || d > 2147483647.0) return false;
    out = static_cast<int>(d);
    return true;
}

std::string translated(const char *message) {
    return QCoreApplication::translate("VoicePackStore", message).toStdString();
}

void require(bool condition, const char *message) {
    if (!condition) throw std::runtime_error(translated(message));
}

QString cleanText(const QJsonValue &v, const char *message, int maxLength) {
    QString s = v.toString();
    if (!v.isString() || s.trimmed().isEmpty() || s.size() > maxLength) throw std::runtime_error(translated(message));
    for (QChar c : s)
        if (c.unicode() < 32) throw std::runtime_error(translated(message));
    return s;
}

PackMeta parsePackJson(const QByteArray &bytes) {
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

QString parseCatalog(const QByteArray &bytes, QList<Voice> &voices) {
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

QMap<QString, qint64> expectedModels(const QSet<QString> &files, int voiceCount) {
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

int compareVersions(const QString &a, const QString &b) {
    auto pa = a.split(QLatin1Char('.'));
    auto pb = b.split(QLatin1Char('.'));
    for (int i = 0; i < 3; ++i) {
        int va = pa.value(i).toInt(), vb = pb.value(i).toInt();
        if (va != vb) return va < vb ? -1 : 1;
    }
    return 0;
}

bool isSafeEntryName(const QString &name) {
    if (name.isEmpty() || name.startsWith(QLatin1Char('/'))) return false;
    if (name.contains(QLatin1Char('\\')) || name.contains(QLatin1Char(':'))) return false;
    for (QChar c : name)
        if (c.unicode() < 32) return false;
    return !name.split(QLatin1Char('/')).contains(QStringLiteral(".."));
}

void validatePngIcon(const QByteArray &bytes, const char *label) {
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

QString stripDotSlash(QString name) {
    while (name.startsWith(QStringLiteral("./"))) name.remove(0, 2);
    return name;
}

bool isJunkEntry(const QString &name) {
    return name.startsWith(QStringLiteral("__MACOSX/")) ||
           name == QStringLiteral(".DS_Store") || name.endsWith(QStringLiteral("/.DS_Store"));
}

quint16 le16(const uchar *p) { return quint16(p[0] | (p[1] << 8)); }
quint32 le32(const uchar *p) {
    return quint32(p[0]) | (quint32(p[1]) << 8) | (quint32(p[2]) << 16) | (quint32(p[3]) << 24);
}

QList<ZipEntry> parseZip(const uchar *data, qsizetype total) {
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

// Streams the inflated entry to `out` in 64 KiB chunks (the mapped ZIP is
// the only large buffer). When `hash` is given, the same chunks feed it, so
// callers can hash a model without holding it in memory.
void extractEntry(const uchar *data, qsizetype total, const ZipEntry &e, QIODevice &out,
                  QCryptographicHash *hash = nullptr) {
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
        if (hash) hash->addData(QByteArray(reinterpret_cast<const char *>(chunk), n));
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

QByteArray readPackIcon(const uchar *data, qsizetype total,
                               const QMap<QString, ZipEntry> &entries, const QString &entryName,
                               const char *label) {
    require(entries.value(entryName).size <= quint64(kMaxIconBytes), "PNG icon too large");
    QBuffer buffer;
    require(buffer.open(QIODevice::WriteOnly), "Cannot stage pack");
    extractEntry(data, total, entries.value(entryName), buffer);
    QByteArray bytes = buffer.data();
    validatePngIcon(bytes, label);
    return bytes;
}

QString validateInstalledIcon(const QString &path, const char *tooLarge, const char *invalid) {
    QFileInfo info(path);
    require(info.isFile() && info.size() <= kMaxIconBytes, tooLarge);
    QFile f(info.filePath());
    require(f.open(QIODevice::ReadOnly), invalid);
    validatePngIcon(f.readAll(), invalid);
    return info.filePath();
}

QByteArray readInstalled(const QString &path, const char *label) {
    QFile f(path);
    require(f.exists(), label);
    require(f.size() <= VoicePackStore::kMaxMetadataBytes, label);
    require(f.open(QIODevice::ReadOnly), label);
    return f.readAll();
}

}  // namespace detail

QList<PackInfo> VoicePackStore::scan() const {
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

PackInfo VoicePackStore::importZip(const QString &zipPath) {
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
            dir = detail::stripDotSlash(dir);
            detail::require(dir.isEmpty() || dir == QStringLiteral(".") || dir == QStringLiteral("models") ||
                                dir == QStringLiteral("icons"),
                            "Unexpected directory in ZIP");
            continue;
        }
        name = detail::stripDotSlash(name);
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
    if (hasIcon)
        iconBytes = detail::readPackIcon(mapped, total, entries, QStringLiteral("icon.png"),
                                         "Invalid PNG icon: icon.png");
    QMap<QString, QByteArray> voiceIconBytes;
    for (const Voice &voice : voices) {
        QString entryName = QStringLiteral("icons/%1.png").arg(voice.id);
        if (!entries.contains(entryName)) continue;
        voiceIconBytes.insert(
            voice.id, detail::readPackIcon(mapped, total, entries, entryName, "Invalid PNG icon"));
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
        // Stream each model straight to its staging file and hash the same
        // chunks for the manifest: no whole-model buffer, no second read.
        QJsonObject hashes;
        for (auto it = expected.constBegin(); it != expected.constEnd(); ++it) {
            QFile out(stagingDir.filePath(QStringLiteral("models/") + it.key()));
            detail::require(out.open(QIODevice::WriteOnly), "Cannot write pack file");
            QCryptographicHash hash(QCryptographicHash::Sha256);
            detail::extractEntry(mapped, total,
                                 entries.value(QStringLiteral("models/") + it.key()), out, &hash);
            hashes.insert(it.key(), QString::fromLatin1(hash.result().toHex()));
        }
        writeFile(stagingDir.filePath(QStringLiteral("pack.json")), packBytes);
        writeFile(stagingDir.filePath(QStringLiteral("voice-catalog.json")), catalogBytes);
        if (hasIcon) writeFile(stagingDir.filePath(QStringLiteral("icon.png")), iconBytes);
        if (!voiceIconBytes.isEmpty()) {
            detail::require(stagingDir.mkpath(QStringLiteral("icons")), "Cannot create staging icons directory");
            for (auto it = voiceIconBytes.constBegin(); it != voiceIconBytes.constEnd(); ++it)
                writeFile(stagingDir.filePath(QStringLiteral("icons/%1.png").arg(it.key())), it.value());
        }
        writeFile(stagingDir.filePath(QStringLiteral("models/manifest.json")),
                  QJsonDocument(hashes).toJson(QJsonDocument::Compact));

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

bool VoicePackStore::remove(const QString &packId) {
    if (!isValidPackId(packId) || packId == QLatin1String(kOfficialPackId)) return false;
    QDir root(root_);
    QString canonicalRoot = root.canonicalPath();
    QString target = root.filePath(packId);
    if (QFileInfo(target).canonicalPath() != canonicalRoot) return false;
    if (!QFileInfo::exists(target)) return false;
    return QDir(target).removeRecursively();
}

void VoicePackStore::writeFile(const QString &path, const QByteArray &bytes) {
    QFile f(path);
    detail::require(f.open(QIODevice::WriteOnly), "Cannot write pack file");
    detail::require(f.write(bytes) == bytes.size(), "Cannot write pack file");
}

QString VoicePackStore::uniqueSuffix() {
    return QUuid::createUuid().toString(QUuid::WithoutBraces).left(8);
}

PackInfo VoicePackStore::load(const QString &directory) const {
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
    if (QFileInfo::exists(directory + QStringLiteral("/icon.png")))
        packIconPath = detail::validateInstalledIcon(directory + QStringLiteral("/icon.png"),
                                                     "PNG icon too large: icon.png",
                                                     "Invalid PNG icon: icon.png");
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
            voiceIconPaths.insert(voiceId,
                                  detail::validateInstalledIcon(info.filePath(), "PNG icon too large",
                                                                "Invalid PNG icon"));
        }
    }

    PackInfo pack;
    pack.packId = meta.packId;
    pack.name = meta.name;
    pack.version = meta.version;
    pack.voices = voices;
    pack.directory = directory;
    pack.modelsDir = modelsDir.path();
    pack.iconPath = packIconPath;
    pack.voiceIconPaths = voiceIconPaths;
    return pack;
}

QString defaultPacksRoot() {
QString appData = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
if (!appData.isEmpty()) return appData + QStringLiteral("/voice-packs");
return QDir(QCoreApplication::applicationDirPath()).filePath(QStringLiteral("voice-packs"));
}

Catalog loadCatalog(const QJsonObject &builtin, const QString &packsRoot) {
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
