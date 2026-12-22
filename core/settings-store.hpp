#pragma once
// GUI-independent settings store.
//
// One plain INI file shared by every frontend (`voracle.ini` by default,
// located next to the executable or under the per-user config dir): the
// Qt build's QSettings file is never touched by this code, and this file
// is never read by Qt, so the two frontends cannot corrupt each other's
// settings. Keys and defaults mirror the former Qt frontend exactly
// (range/noise/toggleRow helpers and applyPrefsToLive), so behavior is
// identical whichever frontend the user runs.
//
// Writes are atomic (tmp file + rename) and happen only on explicit
// save(); reads tolerate a missing/corrupt file (defaults win). Values
// are clamped to the same ranges the Qt sliders enforce.
#include "live-settings.hpp"
#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif
#include <algorithm>
#include <cstdio>
#include <fstream>
#include <map>
#include <string>
#include <vector>

namespace voracle::core {

struct RangeSpec {
    const char *key;
    int lo, hi, def;
    const char *unit;
    int step;
};

inline const std::vector<RangeSpec> &allRangeSpecs() {
    static const std::vector<RangeSpec> specs{
        {"beatricePitch", -12, 12, 0, " semitones", 1},
        {"inputGain", 0, 200, 100, "%", 1},
        {"volume", 0, 200, 80, "%", 1},
        {"rnnoiseStrength", 0, 100, 100, "%", 10},
        {"rnnoisePostStrength", 0, 100, 70, "%", 10},
        {"bufferMs", 40, 350, 350, " ms", 10},
        {"breathAttenuation", 0, 40, 16, " dB", 1},
        {"envAmb", 0, 200, 100, "%", 1},
        {"envVoice", -12, 6, 0, " dB", 1},
        {"envIntensity", 0, 100, 100, "%", 1},
        {"envHp", 20, 1000, 20, " Hz", 1},
        {"envLp", 2000, 12000, 12000, " Hz", 1},
    };
    return specs;
}

inline const RangeSpec *findRangeSpec(const std::string &key) {
    for (const auto &s : allRangeSpecs())
        if (key == s.key) return &s;
    return nullptr;
}

class SettingsStore {
public:
    explicit SettingsStore(std::string path) : path_(std::move(path)) { load(); }

    const std::string &path() const { return path_; }

    int intValue(const std::string &key, int def) const {
        auto it = values_.find(key);
        if (it == values_.end()) return def;
        try {
            return std::stoi(it->second);
        } catch (...) {
            return def;
        }
    }
    bool boolValue(const std::string &key, bool def) const {
        auto it = values_.find(key);
        if (it == values_.end()) return def;
        return it->second == "true" || it->second == "1";
    }
    std::string stringValue(const std::string &key, const std::string &def) const {
        auto it = values_.find(key);
        return it == values_.end() ? def : it->second;
    }
    void setInt(const std::string &key, int v) {
        if (const RangeSpec *s = findRangeSpec(key))
            v = std::clamp(v, s->lo, s->hi);
        values_[key] = std::to_string(v);
    }
    void setBool(const std::string &key, bool v) { values_[key] = v ? "true" : "false"; }
    void setString(const std::string &key, const std::string &v) { values_[key] = v; }

    // Typed accessors with the exact main.cpp defaults.
    int beatricePitch() const { return intValue("beatricePitch", 0); }
    int inputGain() const { return intValue("inputGain", 100); }
    int volume() const { return intValue("volume", 80); }
    bool rnnoise() const { return boolValue("rnnoise", false); }
    int rnnoiseStrength() const { return intValue("rnnoiseStrength", 100); }
    bool rnnoisePost() const { return boolValue("rnnoisePost", true); }
    int rnnoisePostStrength() const { return intValue("rnnoisePostStrength", 70); }
    bool sourceEnhance() const { return boolValue("sourceEnhance", true); }
    bool outputAgc() const { return boolValue("outputAgc", true); }
    bool breathGate() const { return boolValue("breathGate", false); }
    int breathAttenuation() const { return intValue("breathAttenuation", 16); }
    int bufferMs() const { return intValue("bufferMs", 350); }
    std::string environmentProfile() const { return stringValue("environmentProfile", "off"); }
    std::string selectedVoiceId() const { return stringValue("selectedVoiceId", ""); }

    void applyTo(LiveSettings &live) const {
        live.addedPitch.store(beatricePitch());
        live.inputGain.store(float(inputGain()) / 100.f);
        live.outputGain.store(float(volume()) / 100.f);
        live.preEnabled.store(rnnoise());
        live.preStrength.store(float(rnnoiseStrength()) / 100.f);
        live.postEnabled.store(rnnoisePost());
        live.postStrength.store(float(rnnoisePostStrength()) / 100.f);
        live.enhance.store(sourceEnhance());
        live.outputAgc.store(outputAgc());
        live.breathEnabled.store(breathGate());
        live.breathAttenuationDb.store(float(breathAttenuation()));
    }

    void load() {
        values_.clear();
        std::ifstream in(path_);
        if (!in) return;
        std::string line;
        while (std::getline(in, line)) {
            if (!line.empty() && line.back() == '\r') line.pop_back();
            const auto eq = line.find('=');
            if (eq == std::string::npos || eq == 0) continue;
            const std::string key = trim(line.substr(0, eq));
            if (key.empty() || key[0] == '#' || key[0] == '[') continue;
            values_[key] = trim(line.substr(eq + 1));
        }
    }

    bool save() const {
        const std::string tmp = path_ + ".tmp";
        std::FILE *f = std::fopen(tmp.c_str(), "w");
        if (!f) return false;
        for (const auto &kv : values_)
            std::fprintf(f, "%s=%s\n", kv.first.c_str(), kv.second.c_str());
        std::fflush(f);
        bool ok = std::fclose(f) == 0;
        if (ok) {
#if defined(_WIN32)
            // MSVC rename() refuses to replace an existing destination, and
            // remove-then-rename leaves a window with no settings file at
            // all. MoveFileEx with REPLACE_EXISTING is a single atomic
            // replace on the same volume (tmp sits beside the target).
            ok = MoveFileExA(tmp.c_str(), path_.c_str(),
                             MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != FALSE;
#else
            ok = std::rename(tmp.c_str(), path_.c_str()) == 0;
#endif
        }
        if (!ok) {
            std::remove(tmp.c_str());
            // Read-only dirs / AV locks used to fail silently: the store
            // keeps working in memory, but the loss must be diagnosable.
            std::fprintf(stderr, "[voracle-settings] save failed for %s\n", path_.c_str());
        }
        return ok;
    }

private:
    static std::string trim(const std::string &s) {
        std::size_t b = 0, e = s.size();
        auto sp = [](char c) { return c == ' ' || c == '\t'; };
        while (b < e && sp(s[b])) ++b;
        while (e > b && sp(s[e - 1])) --e;
        return s.substr(b, e - b);
    }
    std::string path_;
    std::map<std::string, std::string> values_;
};

}  // namespace voracle::core
