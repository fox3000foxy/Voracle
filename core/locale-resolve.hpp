#pragma once
// GUI-independent UI-language resolution. Pure std::string logic extracted
// from apps/desktop/locale.hpp (2.6.0 phase 2) so the Qt frontend, the FLTK
// frontend and the CLI all resolve identically: exact match, then bare
// language (fr_CA -> fr), then English. The Qt header keeps its QString
// wrappers for compatibility; behavior is byte-identical (tested in both
// locale-test and core-interfaces-test).
#include <string>
#include <vector>

namespace voracle::core {

inline const std::vector<std::string> &supportedLocales() {
    static const std::vector<std::string> langs{
        "en", "fr", "de", "es", "it", "pt", "ru", "tr",
        "ar", "hi", "zh", "ja", "ko", "id", "th", "vi"};
    return langs;
}

inline std::string normalizeLocale(std::string name) {
    for (char &c : name)
        if (c == '-') c = '_';
    const std::string::size_type dot = name.find('.');
    if (dot != std::string::npos) name.erase(dot);
    const std::string::size_type at = name.find('@');
    if (at != std::string::npos) name.erase(at);
    // trim leading/trailing ASCII whitespace (QString::trimmed covers a few
    // more code points; system locale names are ASCII).
    std::string::size_type b = 0, e = name.size();
    auto space = [](char c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r'; };
    while (b < e && space(name[b])) ++b;
    while (e > b && space(name[e - 1])) --e;
    name = name.substr(b, e - b);
    const std::string::size_type us = name.find('_');
    std::string lang = us == std::string::npos ? name : name.substr(0, us);
    if (lang.empty()) return {};
    for (char &c : lang)
        if (c >= 'A' && c <= 'Z') c = char(c - 'A' + 'a');
    std::string out = lang;
    if (us != std::string::npos && us + 1 < name.size()) {
        std::string region = name.substr(us + 1);
        const std::string::size_type us2 = region.find('_');
        if (us2 != std::string::npos) region.erase(us2);
        for (char &c : region)
            if (c >= 'a' && c <= 'z') c = char(c - 'a' + 'A');
        out += '_' + region;
    }
    return out;
}

inline std::string resolveLocale(const std::string &systemName,
                                 const std::vector<std::string> &supported) {
    const std::string name = normalizeLocale(systemName);
    if (name.empty() || name == "C" || name == "POSIX") return "en";
    for (const auto &s : supported)
        if (s == name) return name;
    const std::string language = name.substr(0, name.find('_'));
    for (const auto &s : supported)
        if (s == language) return language;
    return "en";
}

inline std::string resolveLocale(const std::string &systemName) {
    return resolveLocale(systemName, supportedLocales());
}

// Arabic is the only shipped RTL locale (mirrors main.cpp in both frontends).
inline bool isRtlLocale(const std::string &lang) { return lang == "ar"; }

}  // namespace voracle::core
