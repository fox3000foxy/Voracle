// Qt-facing delegation layer over core/pack-store (see voice-packs.hpp).
// All validation/storage logic lives in core::PackStore; this file only
// converts QString/QList/QJsonObject at the edge and localizes errors.
#include <QCoreApplication>
#include <QJsonDocument>
#include <QStandardPaths>
#include <QDir>

#include "voice-packs.hpp"

namespace voracle::packs {

namespace {

::voracle::core::PackStore::Translator qtTranslator() {
    return [](const char *message) {
        return QCoreApplication::translate("VoicePackStore", message).toStdString();
    };
}

::voracle::core::PackStore makeStore(const QString &rootDir) {
    return ::voracle::core::PackStore(rootDir.toStdString(), qtTranslator());
}

Voice toQtVoice(const ::voracle::core::PackVoice &v) {
    Voice out;
    out.id = QString::fromStdString(v.id);
    out.label = QString::fromUtf8(v.label.c_str());
    out.speaker = v.speaker;
    out.pitch = v.pitch;
    return out;
}

PackInfo toQtPack(const ::voracle::core::PackInfo &p) {
    PackInfo out;
    out.packId = QString::fromStdString(p.packId);
    out.name = QString::fromUtf8(p.name.c_str());
    out.version = QString::fromStdString(p.version);
    for (const auto &v : p.voices) out.voices.append(toQtVoice(v));
    out.directory = QString::fromStdString(p.directory);
    out.modelsDir = QString::fromStdString(p.modelsDir);
    out.iconPath = QString::fromStdString(p.iconPath);
    for (const auto &kv : p.voiceIconPaths)
        out.voiceIconPaths.insert(QString::fromStdString(kv.first),
                                  QString::fromStdString(kv.second));
    return out;
}

Voice toQtCatalogVoice(const ::voracle::core::CatalogVoice &v) {
    Voice out;
    out.id = QString::fromUtf8(v.id.c_str());
    out.label = QString::fromUtf8(v.label.c_str());
    out.speaker = v.speaker;
    out.pitch = v.pitch;
    out.packId = QString::fromStdString(v.packId);
    out.modelsDir = QString::fromStdString(v.modelsDir);
    out.iconPath = QString::fromStdString(v.iconPath);
    out.builtin = v.builtin;
    return out;
}

}  // namespace

QList<PackInfo> VoicePackStore::scan() const {
    QList<PackInfo> out;
    for (const auto &p : makeStore(root_).scan()) out.append(toQtPack(p));
    return out;
}

PackInfo VoicePackStore::importZip(const QString &zipPath) {
    return toQtPack(makeStore(root_).importZip(zipPath.toStdString()));
}

bool VoicePackStore::remove(const QString &packId) {
    return makeStore(root_).remove(packId.toStdString());
}

QString defaultPacksRoot() {
    const QString appData = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
    if (!appData.isEmpty()) return appData + QStringLiteral("/voice-packs");
    return QDir(QCoreApplication::applicationDirPath()).filePath(QStringLiteral("voice-packs"));
}

Catalog loadCatalog(const QJsonObject &builtin, const QString &packsRoot) {
    const std::string builtinJson =
        QString::fromUtf8(QJsonDocument(builtin).toJson(QJsonDocument::Compact)).toStdString();
    const auto core = ::voracle::core::loadCatalog(builtinJson, packsRoot.toStdString(),
                                                   qtTranslator());
    Catalog catalog;
    for (const auto &p : core.packs) catalog.packs.append(toQtPack(p));
    for (const auto &v : core.voices) catalog.voices.append(toQtCatalogVoice(v));
    catalog.defaultVoice = toQtCatalogVoice(core.defaultVoice);
    // Icon-less pack voices still fall back to the pack icon in the UI
    // (main.cpp resolves pack icon paths separately); catalog voices keep
    // their per-voice iconPath exactly as the historical store set it.
    return catalog;
}

}  // namespace voracle::packs
