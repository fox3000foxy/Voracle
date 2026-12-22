// Headless tests for the one-way Qt 2.5 -> FLTK settings import
// (core/settings-migrate.hpp; parse + whitelist/clamp application).
// Usage: settings-migrate-test
#include "settings-migrate.hpp"
#include <cstdio>
#include <filesystem>
#include <iostream>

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

    // Linux Desktop.conf shape: values under [General] only.
    const std::string conf =
        "[General]\n"
        "volume=123\n"
        "breathGate=true\n"
        "bufferMs=9999\n"          // out of range: must clamp, not reject
        "environmentProfile=outdoor_windy\n"
        "selectedVoiceId=official-flamingo:v0\n"
        "env_outdoor_windy_ambience=77\n"
        "env_outdoor_windy_hp=55\n"
        "notARealKey=whatever\n"   // unknown: must be dropped
        "[Window]\n"
        "volume=5\n"               // other group: must be ignored
        "geometry=big\n";
    const auto parsed = parseQSettingsIni(conf);
    check(parsed.size() == 8, "only [General] keys parsed (unknown key kept for the whitelist filter)");
    check(parsed.at("volume") == "123", "volume parsed");
    check(parsed.at("breathGate") == "true", "bool spelling parsed");

    // Ungrouped keys (before any header) are top-level in QSettings.
    const auto plain = parseQSettingsIni("volume=42\n# comment\n\nrnnoise=1\n");
    check(plain.size() == 2 && plain.at("volume") == "42" && plain.at("rnnoise") == "1",
          "ungrouped keys and comments handled");

    // CR endings (Windows-exported INI) and surrounding spaces.
    const auto crlf = parseQSettingsIni("[General]\r\n  volume = 9 \r\n");
    check(crlf.at("volume") == "9", "CRLF and spaces trimmed");

    // File reading: missing file -> empty, present file -> parsed.
    const auto tmpDir = std::filesystem::temp_directory_path();
    const std::string path = (tmpDir / "voracle-migrate-test.ini").string();
    {
        std::FILE *f = std::fopen(path.c_str(), "w");
        check(f != nullptr, "fixture file writable");
        if (f) {
            std::fprintf(f, "%s", conf.c_str());
            std::fclose(f);
        }
    }
    check(readQSettingsIniFile(path).size() == 8, "file parse matches text parse");
    check(readQSettingsIniFile(path + ".missing").empty(), "missing file -> empty import");
    std::remove(path.c_str());

    // Application through SettingsStore: clamps + whitelist.
    const std::string storePath = (tmpDir / "voracle-migrate-store.ini").string();
    std::remove(storePath.c_str());
    {
        SettingsStore store(storePath);
        const int applied = applyImportedSettings(store, parsed);
        check(applied == 7, "seven whitelisted keys applied (unknown dropped)");
        check(store.volume() == 123, "volume imported");
        check(store.breathGate(), "bool imported");
        check(store.bufferMs() == 350, "bufferMs clamped to range hi");
        check(store.environmentProfile() == "outdoor_windy", "profile imported");
        check(store.selectedVoiceId() == "official-flamingo:v0", "voice id imported");
        check(store.stringValue("env_outdoor_windy_ambience", "") == "77",
              "per-profile env key imported");
        check(store.stringValue("notARealKey", "") == "", "unknown key never stored");
        check(store.save(), "store saves after import");
    }
    {
        SettingsStore store(storePath);
        check(store.volume() == 123 && store.breathGate() && store.bufferMs() == 350,
              "imported values survive a save/load roundtrip");
    }
    std::remove(storePath.c_str());

    // Malformed values never abort the import.
    {
        SettingsStore store(storePath);
        const int applied = applyImportedSettings(
            store, {{"volume", "not-a-number"}, {"rnnoiseStrength", "42"}});
        check(applied == 1 && store.rnnoiseStrength() == 42 && store.volume() == 80,
              "bad int skipped, good int applied, defaults intact");
    }
    std::remove(storePath.c_str());

    // Real Qt 6.8 NativeFormat output (generated with an actual
    // QSettings{\"Voracle\",\"Desktop\"} on Linux): values needing
    // quotes are written quoted, Unicode is raw UTF-8. The parser must
    // keep quoted values intact (store setters decide what's known).
    {
        const std::string qtConf =
            "[General]\n"
            "breathGate=true\n"
            "bufferMs=250\n"
            "env_outdoor_windy_ambience=77\n"
            "environmentProfile=outdoor_windy\n"
            "noteUnicode=caf\xc3\xa9 \xe6\x97\xa5\xe6\x9c\xac\n"
            "noteWithEquals=\"a=b=c\"\n"
            "noteWithSpaces=\"  padded value  \"\n"
            "rnnoise=false\n"
            "volume=123\n";
        const auto qtParsed = parseQSettingsIni(qtConf);
        check(qtParsed.size() == 9, "real Qt conf: all [General] keys parsed");
        check(qtParsed.at("noteWithEquals") == "\"a=b=c\"",
              "real Qt conf: quoted value kept verbatim (incl. quotes)");
        check(qtParsed.at("noteUnicode").find("\xc3\xa9") != std::string::npos,
              "real Qt conf: UTF-8 preserved");
        SettingsStore qtStore(storePath);
        check(applyImportedSettings(qtStore, qtParsed) == 6,
              "real Qt conf: six known keys applied, note* dropped");
        check(qtStore.volume() == 123 && qtStore.bufferMs() == 250 && qtStore.breathGate(),
              "real Qt conf: values land in the store");
    }
    std::remove(storePath.c_str());

    std::cout << (failures ? "FAILURES: " : "ALL OK, failures: ") << failures << "\n";
    return failures ? 1 : 0;
}
