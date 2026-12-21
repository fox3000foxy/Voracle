#pragma once
// GUI-independent voice-pack identifier rules.
//
// Pure string validation (extracted from apps/desktop/voice-packs.hpp in
// the 2.6.0 phase-1 extraction; rules kept byte-identical so the Qt store
// and any future frontend/CLI/headless consumer validate identically).
// Ids are plain std::string. A pack id is refused when it is the shipped
// built-in Flamingo pack, when its shape is invalid, or when its first
// dot-segment is a reserved Windows device name (con/prn/aux/nul/comN/
// lptN) -- the segment before the first '.' because "con.txt" still
// resolves to the CON device on Windows.
#include <set>
#include <string>

namespace voracle::core {

// The official Flamingo voices ship built in (see docs/voice-packs.md).
// A runtime pack with this id would only duplicate them, so it is refused
// at import, scan and delete time; the canonical runtime ZIP is converted
// from the pinned official pack with tools/official-flamingo-pack.py.
inline constexpr const char *kOfficialPackId = "official-flamingo";

namespace detail {
inline bool isLetterOrDigit(char c, bool allowUpper) {
    return (c >= 'a' && c <= 'z') || (allowUpper && c >= 'A' && c <= 'Z') ||
           (c >= '0' && c <= '9');
}
inline bool matchesPackIdPattern(const std::string &id) {
    if (id.empty()) return false;
    const char first = id[0];
    if (!((first >= 'a' && first <= 'z') || (first >= '0' && first <= '9'))) return false;
    for (char c : id) {
        const bool ok = (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ||
                        c == '.' || c == '_' || c == '-';
        if (!ok) return false;
    }
    return true;
}
inline bool matchesVoiceIdPattern(const std::string &id) {
    if (id.empty()) return false;
    const char first = id[0];
    if (!isLetterOrDigit(first, true)) return false;
    for (char c : id) {
        const bool ok = isLetterOrDigit(c, true) || c == '.' || c == '_' || c == '-';
        if (!ok) return false;
    }
    return true;
}
inline bool shapeOk(const std::string &id, bool patternOk, bool allowUpper) {
    if (id.size() < 1 || id.size() > 64 || !patternOk) return false;
    const char last = id.back();
    const bool letter = (last >= 'a' && last <= 'z') ||
                        (allowUpper && last >= 'A' && last <= 'Z');
    return (letter || (last >= '0' && last <= '9')) &&
           id.find("..") == std::string::npos;
}
}  // namespace detail

inline bool isValidPackIdShape(const std::string &id) {
    return detail::shapeOk(id, detail::matchesPackIdPattern(id), false);
}

inline bool isValidVoiceIdShape(const std::string &id) {
    return detail::shapeOk(id, detail::matchesVoiceIdPattern(id), true);
}

inline bool isValidPackId(const std::string &id) {
    if (!isValidPackIdShape(id)) return false;
    static const std::set<std::string> reserved = [] {
        std::set<std::string> s{"con", "prn", "aux", "nul"};
        for (int i = 1; i <= 9; ++i) {
            s.insert("com" + std::to_string(i));
            s.insert("lpt" + std::to_string(i));
        }
        return s;
    }();
    const std::size_t dot = id.find('.');
    const std::string first = dot == std::string::npos ? id : id.substr(0, dot);
    return reserved.count(first) == 0;
}

inline bool isValidVoiceId(const std::string &id) {
    return isValidVoiceIdShape(id);
}

inline std::string namespacedId(const std::string &packId, const std::string &voiceId) {
    return packId + ":" + voiceId;
}

}  // namespace voracle::core
