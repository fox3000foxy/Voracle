// Headless tests for the runtime voice-pack store (desktop).
// Usage: voice-packs-test <fixture-dir> <work-dir>
// Fixtures are ZIPs with the runtime pack layout/sizes (see docs/voice-packs.md).
#include "voice-packs.hpp"
#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <iostream>

using namespace voracle::packs;

static int failures = 0;
static void check(bool cond, const char *what) {
    if (!cond) {
        std::cerr << "FAIL: " << what << "\n";
        ++failures;
    } else {
        std::cout << "ok: " << what << "\n";
    }
}

template <typename F>
static void expectReject(F &&f, const char *what) {
    try {
        f();
        check(false, what);
    } catch (const std::exception &e) {
        std::cout << "ok (rejected: " << e.what() << "): " << what << "\n";
    }
}

int main(int argc, char **argv) {
    QCoreApplication app(argc, argv);
    if (argc < 3) {
        std::cerr << "usage: voice-packs-test <fixture-dir> <work-dir>\n";
        return 2;
    }
    QString fixtures = QDir(QString::fromLocal8Bit(argv[1])).absolutePath();
    QString work = QDir(QString::fromLocal8Bit(argv[2])).absolutePath();
    QString root = work + QStringLiteral("/packs");
    QDir(work).mkpath(QStringLiteral("."));

    VoicePackStore store(root);
    auto zip = [&](const QString &name) { return fixtures + "/" + name; };

    PackInfo pack = store.importZip(zip(QStringLiteral("valid.zip")));
    check(pack.packId == "mypack" && pack.name == "My Pack" && pack.version == "1.0.0", "valid pack imports");
    check(pack.voices.size() == 1 && pack.voices.first().id == "alice", "pack catalog parsed");
    check(QFileInfo::exists(pack.modelsDir + "/phone.weights"), "models extracted");
    check(QFileInfo::exists(pack.modelsDir + "/manifest.json"), "manifest written");

    auto rescanned = VoicePackStore(root).scan();
    check(rescanned.size() == 1 && rescanned.first().packId == "mypack", "pack persists across stores");

    check(namespacedId("mypack", "alice") == "mypack:alice", "namespaced voice id");
    check(!isValidPackId("../escape") && !isValidPackId("con") && isValidPackId("mypack"), "pack id rules");
    check(!isValidVoiceId("alice:1") && isValidVoiceId("alice-1"), "voice id rules");

    PackInfo full = store.importZip(zip(QStringLiteral("full.zip")));
    check(full.voices.size() == 2, "full vocoder pack imports");

    PackInfo withIcons = store.importZip(zip(QStringLiteral("icons.zip")));
    check(withIcons.packId == "iconpack" && withIcons.voices.size() == 2, "pack with icons imports");
    check(!withIcons.iconPath.isEmpty() && QFileInfo::exists(withIcons.iconPath), "pack icon installed");
    check(withIcons.voiceIconPaths.contains("alice") &&
              QFileInfo::exists(withIcons.voiceIconPaths.value("alice")),
          "voice icon installed");
    check(!withIcons.voiceIconPaths.contains("bob"), "voice without icon stays iconless");

    expectReject([&] { store.importZip(zip(QStringLiteral("iconbad.zip"))); }, "non-PNG pack icon rejected");
    expectReject([&] { store.importZip(zip(QStringLiteral("iconbig.zip"))); }, "oversized-dimension icon rejected");
    expectReject([&] { store.importZip(zip(QStringLiteral("iconhuge.zip"))); }, "over-1MiB icon rejected");
    expectReject([&] { store.importZip(zip(QStringLiteral("iconghost.zip"))); }, "icon for unknown voice rejected");

    expectReject([&] { store.importZip(zip(QStringLiteral("badsize.zip"))); }, "wrong model size rejected");
    expectReject([&] { store.importZip(zip(QStringLiteral("nested.zip"))); }, "nested layout rejected");
    expectReject([&] { store.importZip(zip(QStringLiteral("evil.zip"))); }, "traversal rejected");
    check(!QFileInfo::exists(work + "/evil.weights"), "no traversal write");

    expectReject([&] { store.importZip(zip(QStringLiteral("official.zip"))); }, "official flamingo pack rejected (built in)");
    expectReject([&] { store.importZip(zip(QStringLiteral("older.zip"))); }, "downgrade rejected");
    PackInfo v2 = store.importZip(zip(QStringLiteral("v2.zip")));
    check(v2.version == "2.0.0", "upgrade replaces pack");

    check(store.remove("mypack"), "delete imported pack");
    check(!store.remove("mypack"), "double delete is false");
    check(!store.remove("../builtin"), "traversal delete refused");
    check(!store.remove("skye"), "builtin delete refused");
    check(!store.remove(QLatin1String(kOfficialPackId)), "official pack delete refused");

    // Corrupt an installed pack: scan must stay tolerant.
    check(full.packId == "fullpack", "second pack has its own id");
    QFile broken(full.modelsDir + "/phone.weights");
    check(broken.open(QIODevice::WriteOnly), "corrupt target writable");
    broken.write("x");
    broken.close();
    store.remove(withIcons.packId);
    check(VoicePackStore(root).scan().isEmpty(), "corrupt pack ignored by scan");
    store.remove(full.packId);

    // A corrupted installed icon makes the whole pack unscannable.
    VoicePackStore freshStore(root);
    freshStore.importZip(zip(QStringLiteral("icons.zip")));
    QFile badIcon(root + "/iconpack/icon.png");
    check(badIcon.open(QIODevice::WriteOnly), "installed icon writable");
    badIcon.write("junkjunkjunkjunkjunkjunk");
    badIcon.close();
    check(freshStore.scan().isEmpty(), "pack with corrupt icon ignored by scan");

    std::cout << (failures ? "FAILURES: " : "ALL OK, failures: ") << failures << "\n";
    return failures ? 1 : 0;
}
