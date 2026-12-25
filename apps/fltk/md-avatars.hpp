#pragma once
// Portraits of the built-in voices: original illustrations from
// apps/fltk/avatars, embedded as JPEG by tools/embed-avatars.py. Each one is
// decoded on first use and kept only at the sizes actually displayed.
#include "md-theme.hpp"

#include <FL/Fl_JPEG_Image.H>

#include <map>
#include <memory>
#include <string>

namespace voracle::embedded_avatars {
struct Asset {
    const char *id;
    const unsigned char *data;
    unsigned int size;
};
extern const Asset kAssets[];
extern const unsigned int kAssetCount;
}  // namespace voracle::embedded_avatars

namespace voracle::md {

// JPEG bytes of voice bank portraits by voice id, decoded on demand as well.
inline std::map<std::string, std::string> &bankPortraits() {
    static std::map<std::string, std::string> portraits;
    return portraits;
}

// Imported voices without artwork get a plain silhouette.
inline Fl_RGB_Image *avatar(const std::string &voiceId, int size) {
    for (unsigned int i = 0; i < embedded_avatars::kAssetCount; ++i) {
        const auto &asset = embedded_avatars::kAssets[i];
        if (voiceId != asset.id) continue;
        const std::string key = "av:" + voiceId;
        if (auto *hit = cache().circleOf(key, nullptr, size, true)) return hit;
        const Fl_JPEG_Image source(asset.id, asset.data, int(asset.size));
        if (source.fail()) break;
        if (auto *img = cache().circleOf(key, &source, size)) return img;
    }
    if (const auto it = bankPortraits().find(voiceId); it != bankPortraits().end()) {
        const std::string key = "av:" + voiceId, &jpeg = it->second;
        if (auto *hit = cache().circleOf(key, nullptr, size, true)) return hit;
        const Fl_JPEG_Image source(nullptr, reinterpret_cast<const unsigned char *>(jpeg.data()), int(jpeg.size()));
        if (!source.fail())
            if (auto *img = cache().circleOf(key, &source, size)) return img;
    }
    return cache().get("nobody", size, size, 96, 96, [] {
        return "<rect width='96' height='96' fill='" + hex(kContainerHigh) + "'/><g fill='" + hex(kGroove) +
               "'><circle cx='48' cy='39' r='16'/><path d='M16 96 C16 70 30 62 48 62 C66 62 80 70 80 96 Z'/></g>";
    }, true);
}

}  // namespace voracle::md
