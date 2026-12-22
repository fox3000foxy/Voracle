// Headless tests for the core foundations: locale resolution,
// text catalog, settings store, single-instance core (multi-process via
// fork is exercised by single-instance-test.py-style helpers separately;
// here we test paths + a real primary/duplicate pair in-process via two
// instances on distinct dirs, plus lock contention in one process).
#include "locale-resolve.hpp"
#include "settings-store.hpp"
#include "single-instance-core.hpp"
#include "text-catalog.hpp"
#include "pack-store.hpp"
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <string>

static int failures = 0;
static void check(bool cond, const char *what) {
    if (!cond) {
        std::cerr << "FAIL: " << what << "\n";
        ++failures;
    } else {
        std::cout << "ok: " << what << "\n";
    }
}

int main() {
    using namespace voracle::core;
    // Locale resolution parity with locale-test (16 languages).
    check(resolveLocale("fr_FR") == "fr", "fr_FR -> fr");
    check(resolveLocale("fr-CA") == "fr", "fr-CA hyphen -> fr");
    check(resolveLocale("FR_ca") == "fr", "mixed case -> fr");
    check(resolveLocale("fr_FR.UTF-8") == "fr", "codeset stripped");
    check(resolveLocale("ar_EG") == "ar", "ar_EG -> ar");
    check(resolveLocale("hi_IN") == "hi", "hi_IN -> hi");
    check(resolveLocale("zh_TW") == "zh", "zh_TW -> zh");
    check(resolveLocale("th_TH") == "th", "th_TH -> th");
    check(resolveLocale("nl_NL") == "en", "unsupported -> en");
    check(resolveLocale("C") == "en", "C -> en");
    check(resolveLocale("POSIX") == "en", "POSIX -> en");
    check(resolveLocale("") == "en", "empty -> en");
    check(resolveLocale("es_419") == "es", "es_419 -> es");
    check(isRtlLocale("ar") && !isRtlLocale("fr"), "RTL is ar only");
    check(normalizeLocale("fr-CA") == "fr_CA", "normalize hyphen");

    // Text catalog: binary search, fallback, % substitution.
    const std::string blob = [] {
        std::string b = "VRCLOCT1";
        auto u32 = [&](unsigned v) { for (int i = 0; i < 4; ++i) b += char((v >> (8 * i)) & 0xFF); };
        auto u16 = [&](unsigned v) { b += char(v & 0xFF); b += char((v >> 8) & 0xFF); };
        std::vector<std::pair<std::string, std::string>> e{{"Hello", "Bonjour"}, {"RTF %1 %2", "RTF %1 %2-fr"}, {"Zoo", "Zoo-fr"}};
        u32(unsigned(e.size()));
        for (auto &kv : e) { u16(unsigned(kv.first.size())); u16(unsigned(kv.second.size())); b += kv.first; b += kv.second; }
        return b;
    }();
    TextCatalog cat(blob);
    check(cat.size() == 3, "catalog size");
    check(cat.tr("Hello") == "Bonjour", "catalog translates");
    check(cat.tr("missing key") == "missing key", "catalog falls back to source");
    check(formatTr(cat, "RTF %1 %2", {"0.12", "5"}) == "RTF 0.12 5-fr", "formatTr substitutes");
    TextCatalog bad("garbage");
    check(bad.empty() && bad.tr("Hello") == "Hello", "malformed catalog -> source fallback");

    // Settings store: defaults, clamps, roundtrip, atomic save.
    const std::filesystem::path tmpDir = std::filesystem::temp_directory_path();
    const std::string path = (tmpDir / "voracle-core-test.ini").string();
    std::remove(path.c_str());
    {
        SettingsStore s(path);
        check(s.volume() == 80 && s.bufferMs() == 350 && s.environmentProfile() == "off", "settings defaults");
        check(s.rnnoisePost() && !s.rnnoise(), "noise defaults");
        s.setInt("volume", 999);
        check(s.volume() == 200, "settings clamp high");
        s.setInt("volume", -5);
        check(s.volume() == 0, "settings clamp low");
        s.setInt("volume", 123);
        s.setBool("breathGate", true);
        s.setString("selectedVoiceId", "pack:voice");
        check(s.save(), "settings save");
        check(s.save(), "settings re-save replaces existing file");
    }
    {
        SettingsStore s(path);
        check(s.volume() == 123 && s.breathGate() && s.selectedVoiceId() == "pack:voice", "settings roundtrip");
        LiveSettings live;
        s.applyTo(live);
        check(live.addedPitch.load() == 0 && live.breathEnabled.load(), "applyTo live settings");
    }
    std::remove(path.c_str());

    // Persistence failures must be reported, never silent, and must
    // not corrupt the previous file: read-only destination, tmp path
    // blocked by a directory, and replace failure keep the old file.
    {
        const auto roDir = tmpDir / "voracle-ro-test";
        std::error_code ec;
        std::filesystem::remove_all(roDir, ec);
        std::filesystem::create_directories(roDir, ec);
        const std::string roPath = (roDir / "voracle.ini").string();
        {
            SettingsStore s(roPath);
            s.setInt("volume", 42);
            check(s.save(), "writable save succeeds first");
        }
#if defined(_WIN32)
        // Windows ignores POSIX write bits on directories; the atomic
        // save replaces via MoveFileEx, so make the TARGET file itself
        // read-only: the replace then fails and the old file survives.
        std::filesystem::permissions(roPath, std::filesystem::perms::owner_read,
                                     std::filesystem::perm_options::replace, ec);
#else
        std::filesystem::permissions(roDir, std::filesystem::perms::owner_read |
                                                std::filesystem::perms::owner_exec,
                                     std::filesystem::perm_options::replace, ec);
#endif
        {
            SettingsStore s(roPath);
            s.setInt("volume", 99);
            check(!s.save(), "read-only destination save reports failure");
        }
#if defined(_WIN32)
        std::filesystem::permissions(roPath, std::filesystem::perms::owner_read |
                                                 std::filesystem::perms::owner_write,
                                     std::filesystem::perm_options::replace, ec);
#else
        std::filesystem::permissions(roDir, std::filesystem::perms::owner_all, std::filesystem::perm_options::replace, ec);
#endif
        {
            SettingsStore s(roPath);
            check(s.volume() == 42, "previous file intact after failed save");
        }
        // tmp blocked by a directory named "<path>.tmp"
        const std::string blockedPath = (tmpDir / "voracle-blocked-test.ini").string();
        std::error_code ec2;
        std::filesystem::remove_all(blockedPath + ".tmp", ec2);
        std::filesystem::create_directories(blockedPath + ".tmp", ec2);
        {
            SettingsStore s(blockedPath);
            s.setInt("volume", 7);
            check(!s.save(), "blocked tmp path reports failure");
        }
        std::filesystem::remove_all(blockedPath + ".tmp", ec2);
        std::remove(blockedPath.c_str());
        std::filesystem::remove_all(roDir, ec);
    }

    // Pack catalog JSON under a comma-decimal locale (fr_FR): the number
    // parser must not let strtod swallow the separator comma. Regression
    // for the Qt crash "Catalogue de voix invalide" in French locales.
    {
        const Catalog c = loadCatalog(
            "{\"default_voice\":\"a\",\"schema_version\":1,\"voices\":[{\"id\":\"a\","
            "\"label\":\"A\",\"pitch\":-6,\"speaker\":0}]}",
            (tmpDir / "voracle-core-test-packs").string());
        check(c.voices.size() == 1 && c.voices[0].pitch == -6 && c.voices[0].speaker == 0,
              "catalog JSON parses numbers before commas (locale-safe)");
    }

    // Windows pipe-name parity with the Qt build's windowsServerNameForHome():
    // "voracle-" + hex(first 8 bytes of SHA-256(home UTF-8)). Vectors were
    // produced by Qt's QCryptographicHash(Sha256); the pure function
    // must match on every platform.
    using namespace voracle::instance;
    check(windowsPipeNameForHome("") == "voracle-e3b0c44298fc1c14", "win pipe: empty home");
    check(windowsPipeNameForHome("C:\\Users\\alice") == "voracle-e79c60e7d95fd88c",
          "win pipe: alice");
    check(windowsPipeNameForHome("C:\\Users\\bob\\Smith") == "voracle-710251bd9d1331cd",
          "win pipe: bob smith");
    // UTF-8 home (José): bytes C3 A9 for é, hashed as UTF-8 like Qt.
    check(windowsPipeNameForHome(std::string("C:\\Users\\Jos\xc3\xa9")) ==
              "voracle-f594035038d4554d",
          "win pipe: utf8 home");
    {
        const Paths wp = makeCorePaths("C:\\Users\\alice\\AppData\\Local\\Voracle",
                                       "C:\\Users\\alice");
#ifdef _WIN32
        check(wp.lockPath.find("voracle.lock") != std::string::npos &&
                  wp.socketPath == "voracle-e79c60e7d95fd88c",
              "win paths: lock + pipe name");
#else
        // POSIX: socketPath is the unix-socket path; the pipe name itself
        // is verified by the pure-function checks above.
        check(wp.lockPath.find("voracle.lock") != std::string::npos &&
                  wp.socketPath.find("voracle.sock") != std::string::npos,
              "posix paths: lock + socket (win pipe name checked above)");
#endif
    }

    // Single-instance core: primary holds lock; second instance (same dir)
    // is a duplicate when a server answers, or Failed within budget.
    // In-process the server thread is not started, so the contender
    // times out to Failed — still proving no second primary is granted.
    {
        const std::filesystem::path dirPath = tmpDir / "voracle-si-test";
        std::error_code ec;
        std::filesystem::remove_all(dirPath, ec);
        std::filesystem::create_directories(dirPath, ec);
        const std::string dir = dirPath.string();
        using namespace voracle::instance;
        SingleInstanceCore a(makeCorePaths(dir), Options{200, 200, 25, 100, 25});
        auto ra = a.acquire(AcquireMode::ActivatePrimary);
        check(ra.role == Role::Primary, "si: first is primary");
        SingleInstanceCore b(makeCorePaths(dir), Options{300, 300, 25, 100, 25});
        auto rb = b.acquire(AcquireMode::ActivatePrimary);
        check(rb.role != Role::Primary, "si: second is not primary (no duplicate primary)");
    }

    std::cout << (failures ? "FAILURES: " : "ALL OK, failures: ") << failures << "\n";
    return failures ? 1 : 0;
}
