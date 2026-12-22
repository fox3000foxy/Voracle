#pragma once
// One-way import of the former Qt 2.5 settings into SettingsStore.
//
// The Qt build (v2.5.0, `QSettings prefs{"Voracle","Desktop"}`, NativeFormat)
// stored preferences as:
//   Windows: HKCU\Software\Voracle\Desktop registry values
//   Linux:   $XDG_CONFIG_HOME/Voracle/Desktop.conf (default
//            ~/.config/Voracle/Desktop.conf), an INI file whose
//            preferences live under a [General] section
//   macOS:   ~/Library/Preferences/Voracle.Desktop.plist (out of scope:
//            this parser is only wired on Windows/Linux desktops)
//
// Keys and value spellings match SettingsStore exactly (bools as
// "true"/"false", ints decimal, strings raw), so imported pairs are
// fed through the same setters (range clamps included). Import policy
// is the caller's: run once, only when no FLTK voracle.ini exists yet,
// then save() through SettingsStore so the migration happens exactly once.
#include "settings-store.hpp"
#include <cstdio>
#include <cstring>
#include <fstream>
#include <map>
#include <string>
#include <vector>
#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace voracle::core {

inline std::string trimKeyValue(const std::string &s) {
    std::size_t b = 0, e = s.size();
    auto sp = [](char c) { return c == ' ' || c == '\t'; };
    while (b < e && sp(s[b])) ++b;
    while (e > b && sp(s[e - 1])) --e;
    return s.substr(b, e - b);
}

// Parses one QSettings INI text (Linux Desktop.conf shape) into
// key/value pairs. Section headers switch the active group; only the
// "General" group (and ungrouped keys before any header) is imported,
// matching QSettings top-level keys. Lines without '=' are skipped,
// as are empty keys. Values are kept verbatim (trimmed), so the
// existing SettingsStore int/bool parsing applies unchanged.
inline std::map<std::string, std::string> parseQSettingsIni(const std::string &text) {
    std::map<std::string, std::string> out;
    std::string group;  // empty = ungrouped
    std::size_t pos = 0;
    while (pos <= text.size()) {
        const std::size_t nl = text.find('\n', pos);
        std::string line = text.substr(pos, nl == std::string::npos ? std::string::npos : nl - pos);
        pos = nl == std::string::npos ? text.size() + 1 : nl + 1;
        if (!line.empty() && line.back() == '\r') line.pop_back();
        const std::string t = trimKeyValue(line);
        if (t.empty() || t[0] == '#' || t[0] == ';') continue;
        if (t.front() == '[') {
            const std::size_t close = t.find(']');
            group = close == std::string::npos ? t.substr(1) : t.substr(1, close - 1);
            continue;
        }
        if (!group.empty() && group != "General") continue;
        const std::size_t eq = t.find('=');
        if (eq == std::string::npos || eq == 0) continue;
        const std::string key = trimKeyValue(t.substr(0, eq));
        if (key.empty()) continue;
        out[key] = trimKeyValue(t.substr(eq + 1));
    }
    return out;
}

// Reads a QSettings INI file; empty map when the file is missing.
inline std::map<std::string, std::string> readQSettingsIniFile(const std::string &path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) return {};
    return parseQSettingsIni(std::string(std::istreambuf_iterator<char>(in),
                                         std::istreambuf_iterator<char>()));
}

#if defined(_WIN32)
// Reads HKCU\Software\Voracle\Desktop values (REG_SZ/REG_EXPAND_SZ and
// REG_DWORD rendered decimal, matching QSettings' NativeFormat storage
// of the string/int/bool values the Qt build wrote). Empty when absent.
inline std::map<std::string, std::string> readQSettingsRegistry() {
    std::map<std::string, std::string> out;
    HKEY key = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\Voracle\\Desktop", 0,
                      KEY_READ, &key) != ERROR_SUCCESS)
        return out;
    DWORD index = 0;
    for (;;) {
        WCHAR name[256];
        DWORD nameLen = 256;
        BYTE data[4096];
        DWORD dataLen = sizeof(data);
        DWORD type = 0;
        const LSTATUS rc = RegEnumValueW(key, index++, name, &nameLen, nullptr, &type, data, &dataLen);
        if (rc != ERROR_SUCCESS) break;
        std::string valueName;
        {
            const int need = WideCharToMultiByte(CP_UTF8, 0, name, int(nameLen), nullptr, 0, nullptr, nullptr);
            if (need > 0) {
                valueName.resize(std::size_t(need));
                WideCharToMultiByte(CP_UTF8, 0, name, int(nameLen), valueName.data(), need, nullptr, nullptr);
            }
        }
        std::string rendered;
        if (type == REG_SZ || type == REG_EXPAND_SZ) {
            const wchar_t *ws = reinterpret_cast<const wchar_t *>(data);
            std::size_t chars = dataLen / sizeof(wchar_t);
            if (chars > 0 && ws[chars - 1] == L'\0') --chars;  // REG_SZ NUL terminator
            const int need = WideCharToMultiByte(CP_UTF8, 0, ws, int(chars), nullptr, 0, nullptr, nullptr);
            if (need > 0) {
                rendered.resize(std::size_t(need));
                WideCharToMultiByte(CP_UTF8, 0, ws, int(chars), rendered.data(), need, nullptr, nullptr);
            }
        } else if (type == REG_DWORD && dataLen >= sizeof(DWORD)) {
            DWORD v = 0;
            std::memcpy(&v, data, sizeof(DWORD));
            rendered = std::to_string(v);
        } else {
            continue;  // binary/multi values are not settings we import
        }
        out[valueName] = rendered;
    }
    RegCloseKey(key);
    return out;
}
#endif

// Applies imported pairs through the regular setters, so range keys
// clamp exactly like UI edits. Keys are whitelisted to the known
// SettingsStore surface (range specs + bool/string accessors + the
// per-profile env_<id>_ suffix pattern), so stray QSettings entries
// can never smuggle arbitrary keys into voracle.ini.
// Returns the number of keys applied.
inline int applyImportedSettings(SettingsStore &store,
                                 const std::map<std::string, std::string> &imported) {
    int applied = 0;
    auto knownScalar = [](const std::string &k) {
        static const char *const bools[] = {"rnnoise", "rnnoisePost", "sourceEnhance",
                                            "outputAgc", "breathGate"};
        if (k == "environmentProfile" || k == "selectedVoiceId") return true;
        for (const char *b : bools)
            if (k == b) return true;
        return findRangeSpec(k) != nullptr;
    };
    auto knownEnv = [](const std::string &k) {
        // env_<profile-id>_<suffix>, suffixes written by the Qt build.
        if (k.rfind("env_", 0) != 0) return false;
        static const char *const suffixes[] = {"ambience", "voice", "intensity", "hp", "lp"};
        for (const char *sfx : suffixes) {
            const std::string tail = std::string("_") + sfx;
            if (k.size() > 4 + tail.size() && k.compare(k.size() - tail.size(), tail.size(), tail) == 0)
                return true;
        }
        return false;
    };
    for (const auto &kv : imported) {
        const std::string &key = kv.first;
        const std::string &value = kv.second;
        if (knownScalar(key) || knownEnv(key)) {
            // Range keys go through the int setter (clamped); everything
            // else verbatim so bool/string parsing stays centralized.
            if (findRangeSpec(key)) {
                try { store.setInt(key, std::stoi(value)); } catch (...) { continue; }
            } else {
                store.setString(key, value);
            }
            ++applied;
        }
    }
    return applied;
}

}  // namespace voracle::core
