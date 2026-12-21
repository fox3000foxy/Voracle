#pragma once
// GUI-independent UI text catalog (2.6.0 phase 2).
//
// The shipped translations in apps/desktop/translations/voracle_<lang>.ts
// are the single source for every frontend. At build time CMake compiles
// each .ts into a compact binary catalog (see tools/ts2catalog.cpp) that
// this header reads: key = source string, value = translation, with the
// English source as the built-in fallback exactly like Qt tr() (missing
// key or missing catalog -> the source string itself, unchanged).
//
// Binary format (all integers little-endian, magic "VRCLOCT1"):
//   u32 count
//   per entry: u16 keyLen, u16 valLen, key bytes, val bytes   (UTF-8)
// Entries are sorted by key so lookup is a binary search; duplicate keys
// keep the first value. Malformed input yields an empty catalog (never a
// crash): the UI then shows English sources, same as a missing .qm.
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace voracle::core {

class TextCatalog {
public:
    TextCatalog() = default;
    explicit TextCatalog(std::string_view blob) { load(blob); }

    void load(std::string_view blob) {
        entries_.clear();
        if (blob.size() < 12 || blob.substr(0, 8) != "VRCLOCT1") return;
        auto u32 = [&](std::size_t off) -> std::uint32_t {
            return std::uint32_t(static_cast<unsigned char>(blob[off])) |
                   (std::uint32_t(static_cast<unsigned char>(blob[off + 1])) << 8) |
                   (std::uint32_t(static_cast<unsigned char>(blob[off + 2])) << 16) |
                   (std::uint32_t(static_cast<unsigned char>(blob[off + 3])) << 24);
        };
        const std::uint32_t count = u32(8);
        std::size_t pos = 12;
        for (std::uint32_t i = 0; i < count; ++i) {
            if (pos + 4 > blob.size()) { entries_.clear(); return; }
            const std::uint32_t klen =
                std::uint32_t(static_cast<unsigned char>(blob[pos])) |
                (std::uint32_t(static_cast<unsigned char>(blob[pos + 1])) << 8);
            const std::uint32_t vlen =
                std::uint32_t(static_cast<unsigned char>(blob[pos + 2])) |
                (std::uint32_t(static_cast<unsigned char>(blob[pos + 3])) << 8);
            pos += 4;
            if (pos + klen + vlen > blob.size()) { entries_.clear(); return; }
            entries_.push_back({std::string(blob.substr(pos, klen)),
                                std::string(blob.substr(pos + klen, vlen))});
            pos += klen + vlen;
        }
    }

    bool empty() const { return entries_.empty(); }
    std::size_t size() const { return entries_.size(); }

    // tr() equivalent: translation when present, otherwise the source text.
    std::string tr(std::string_view source) const {
        std::size_t lo = 0, hi = entries_.size();
        while (lo < hi) {
            const std::size_t mid = (lo + hi) / 2;
            if (entries_[mid].first < source) lo = mid + 1;
            else if (entries_[mid].first > source) hi = mid;
            else return entries_[mid].second;
        }
        return std::string(source);
    }

private:
    std::vector<std::pair<std::string, std::string>> entries_;  // sorted by key
};

// %1..%9 substitution identical for every frontend: replaces the bare
// digit token with the argument (1-based). Qt's arg() also handles %10+
// by padding; our call sites use at most %7, and numbers are formatted by
// the caller (see the status-line builder in the controller).
inline std::string formatTr(const TextCatalog &catalog, std::string_view source,
                            const std::vector<std::string> &args) {
    std::string out = catalog.tr(source);
    for (std::size_t i = 0; i < args.size(); ++i) {
        const std::string token = "%" + std::to_string(i + 1);
        std::string::size_type pos = 0;
        while ((pos = out.find(token, pos)) != std::string::npos) {
            out.replace(pos, token.size(), args[i]);
            pos += args[i].size();
        }
    }
    return out;
}

}  // namespace voracle::core
