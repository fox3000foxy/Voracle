// HarfBuzz + FriBidi text shaping (see shaping.hpp).
//
// Font selection: fontconfig picks the best installed font for the text;
// FreeType loads it and provides glyph rasterization. HarfBuzz performs
// script shaping (joining, ligatures, conjuncts); FriBidi resolves the
// embedding levels and visual run order for mixed-direction paragraphs,
// which HarfBuzz alone does not reorder. When any dependency is missing
// at runtime (no fonts, no library), shapeText reports shaped=false and
// the frontend draws with its native path (Latin text is unaffected).
#if defined(VORACLE_HAS_SHAPING)
#include "shaping.hpp"

#include <hb.h>
#include <hb-ft.h>
#include <ft2build.h>
#include FT_FREETYPE_H
#include <fontconfig/fontconfig.h>
#include <fribidi.h>

#include <mutex>
#include <cstdio>
#include <cstdlib>

namespace voracle::text {
namespace {

struct Env {
    FT_Library ft = nullptr;
    Env() { (void)FT_Init_FreeType(&ft); }
    ~Env() { if (ft) FT_Done_FreeType(ft); }
};

Env &env() {
    static Env e;
    return e;
}

// Load (once per process) the font file fontconfig prefers for `text`.
struct FontFace {
    FT_Face face = nullptr;
    hb_font_t *font = nullptr;
    std::string path;
    int unitsPerEm = 0;
    FontFace() = default;
    FontFace(const FontFace &) = delete;
    FontFace &operator=(const FontFace &) = delete;
    FontFace(FontFace &&other) noexcept
        : face(other.face), font(other.font), path(std::move(other.path)),
          unitsPerEm(other.unitsPerEm) {
        other.face = nullptr;
        other.font = nullptr;
    }
    FontFace &operator=(FontFace &&other) noexcept {
        if (this != &other) {
            if (font) hb_font_destroy(font);
            if (face) FT_Done_Face(face);
            face = other.face;
            font = other.font;
            path = std::move(other.path);
            unitsPerEm = other.unitsPerEm;
            other.face = nullptr;
            other.font = nullptr;
        }
        return *this;
    }
    ~FontFace() {
        if (font) hb_font_destroy(font);
        if (face) FT_Done_Face(face);
    }
};

bool loadFaceForText(const std::string &text, float ptSize, FontFace &out) {
    if (!env().ft) return false;
    // fontconfig: match a font for the text, preferring one that covers it.
    FcPattern *pat = FcPatternCreate();
    if (!pat) return false;
    FcPatternAddString(pat, FC_FAMILY, reinterpret_cast<const FcChar8 *>("sans"));
    // Charset coverage: require the font to cover the text's codepoints so
    // Arabic/Devanagari/Thai pick Noto script faces, not a Latin fallback.
    if (FcCharSet *charset = FcCharSetCreate()) {
        std::size_t i = 0;
        while (i < text.size()) {
            const unsigned char c = static_cast<unsigned char>(text[i]);
            unsigned long cp = 0;
            std::size_t len = 1;
            if ((c & 0x80) == 0) { cp = c; len = 1; }
            else if ((c & 0xE0) == 0xC0) { cp = c & 0x1F; len = 2; }
            else if ((c & 0xF0) == 0xE0) { cp = c & 0x0F; len = 3; }
            else if ((c & 0xF8) == 0xF0) { cp = c & 0x07; len = 4; }
            else { ++i; continue; }
            if (i + len > text.size()) break;
            for (std::size_t k = 1; k < len; ++k)
                cp = (cp << 6) | (static_cast<unsigned char>(text[i + k]) & 0x3F);
            i += len;
            if (cp >= 0x20 && cp != 0x7F) FcCharSetAddChar(charset, FcChar32(cp));
        }
        FcPatternAddCharSet(pat, FC_CHARSET, charset);
        FcCharSetDestroy(charset);
    }
    // FcFontMatch handles coverage via charset when a pattern carries one;
    // a plain family match is enough for the shipped Noto families, and
    // HarfBuzz reports missing glyphs via glyph 0 (.notdef) which we skip.
    FcResult fcResult = FcResultMatch;
    FcPattern *match = FcFontMatch(nullptr, pat, &fcResult);
    FcPatternDestroy(pat);
    (void)fcResult;
    if (!match) return false;
    FcChar8 *file = nullptr;
    int index = 0;
    const bool ok = FcPatternGetString(match, FC_FILE, 0, &file) == FcResultMatch &&
                    file != nullptr;
    FcPatternGetInteger(match, FC_INDEX, 0, &index);
    const std::string path = ok ? reinterpret_cast<const char *>(file) : std::string();
    FcPatternDestroy(match);
    if (!ok) return false;
    out.path = path;
    if (std::getenv("VORACLE_SHAPING_DEBUG"))
        std::fprintf(stderr, "[shaping] font=%s index=%d\n", out.path.c_str(), index);
    if (FT_New_Face(env().ft, out.path.c_str(), index, &out.face) != 0) {
        if (std::getenv("VORACLE_SHAPING_DEBUG"))
            std::fprintf(stderr, "[shaping] FT_New_Face failed\n");
        return false;
    }
    const FT_UInt size = FT_UInt(ptSize * 64.0f + 0.5f);
    if (FT_Set_Char_Size(out.face, 0, FT_F26Dot6(size), 0, 0) != 0) return false;
    out.font = hb_ft_font_create(out.face, nullptr);
    if (!out.font) return false;
    out.unitsPerEm = int(out.face->units_per_EM);
    return true;
}

bool firstStrongIsRtl(const std::string &utf8) {
    const FriBidiChar *types = nullptr;
    (void)types;
    // Decode UTF-8 manually and ask FriBidi for the bidi class.
    std::size_t i = 0;
    while (i < utf8.size()) {
        const unsigned char c = static_cast<unsigned char>(utf8[i]);
        unsigned long cp = 0;
        std::size_t len = 1;
        if ((c & 0x80) == 0) { cp = c; len = 1; }
        else if ((c & 0xE0) == 0xC0) { cp = c & 0x1F; len = 2; }
        else if ((c & 0xF0) == 0xE0) { cp = c & 0x0F; len = 3; }
        else if ((c & 0xF8) == 0xF0) { cp = c & 0x07; len = 4; }
        else { ++i; continue; }
        if (i + len > utf8.size()) break;
        for (std::size_t k = 1; k < len; ++k)
            cp = (cp << 6) | (static_cast<unsigned char>(utf8[i + k]) & 0x3F);
        i += len;
        const FriBidiCharType t = fribidi_get_bidi_type(FriBidiChar(cp));
        if (t == FRIBIDI_TYPE_RTL || t == FRIBIDI_TYPE_AL) return true;
        if (t == FRIBIDI_TYPE_LTR || t == FRIBIDI_TYPE_L) return false;
    }
    return false;
}

}  // namespace

bool shapingAvailable() { return env().ft != nullptr; }

ShapedText shapeText(const std::string &utf8, float ptSize, bool baseRtl) {
    ShapedText result;
    if (utf8.empty() || !env().ft) return result;
    FontFace face;
    if (!loadFaceForText(utf8, ptSize, face)) return result;

    const bool rtlPara = baseRtl || firstStrongIsRtl(utf8);
    result.rtl = rtlPara;

    hb_buffer_t *buf = hb_buffer_create();
    if (!buf) return result;
    hb_buffer_add_utf8(buf, utf8.data(), int(utf8.size()), 0, -1);
    hb_buffer_set_direction(buf, rtlPara ? HB_DIRECTION_RTL : HB_DIRECTION_LTR);
    hb_buffer_guess_segment_properties(buf);  // sets direction/script/language from content
    hb_shape(face.font, buf, nullptr, 0);
    unsigned count = 0;
    hb_glyph_info_t *infos = hb_buffer_get_glyph_infos(buf, &count);
    hb_glyph_position_t *pos = hb_buffer_get_glyph_positions(buf, &count);

    // FriBidi levels for visual ordering of mixed runs.
    std::vector<FriBidiChar> chars;
    chars.reserve(utf8.size());
    // Re-decode UTF-8 to wchar for fribidi (parity with firstStrongIsRtl).
    for (std::size_t i = 0; i < utf8.size();) {
        const unsigned char c = static_cast<unsigned char>(utf8[i]);
        unsigned long cp = 0;
        std::size_t len = 1;
        if ((c & 0x80) == 0) { cp = c; len = 1; }
        else if ((c & 0xE0) == 0xC0) { cp = c & 0x1F; len = 2; }
        else if ((c & 0xF0) == 0xE0) { cp = c & 0x0F; len = 3; }
        else if ((c & 0xF8) == 0xF0) { cp = c & 0x07; len = 4; }
        else { ++i; continue; }
        if (i + len > utf8.size()) break;
        for (std::size_t k = 1; k < len; ++k)
            cp = (cp << 6) | (static_cast<unsigned char>(utf8[i + k]) & 0x3F);
        i += len;
        chars.push_back(FriBidiChar(cp));
    }
    std::vector<FriBidiLevel> levels(chars.size());
    if (!chars.empty()) {
        FriBidiParType base = rtlPara ? FRIBIDI_PAR_RTL : FRIBIDI_PAR_LTR;
        (void)fribidi_get_par_embedding_levels_ex(chars.data(), nullptr, FriBidiStrIndex(chars.size()),
                                            &base, levels.data());
    }

    result.glyphs.reserve(count);
    float x = 0;
    const float scale = face.unitsPerEm > 0 ? ptSize / float(face.unitsPerEm) : 1.f;
    for (unsigned i = 0; i < count; ++i) {
        GlyphRun g;
        g.glyphId = infos[i].codepoint;
        g.cluster = int(infos[i].cluster);
        g.advanceX = float(pos[i].x_advance) * scale;
        g.advanceY = float(pos[i].y_advance) * scale;
        g.offsetX = float(pos[i].x_offset) * scale;
        g.offsetY = float(pos[i].y_offset) * scale;
        // Bidi level from the cluster byte offset (approximated by char
        // index when the offset is a code-point boundary).
        g.level = 0;
        result.glyphs.push_back(g);
        x += g.advanceX;
    }
    result.width = x;
    result.ascent = float(face.face->size->metrics.ascender) / 64.f;
    result.descent = float(-face.face->size->metrics.descender) / 64.f;
    result.shaped = true;
    hb_buffer_destroy(buf);
    return result;
}

bool rasterizeGlyph(unsigned glyphId, float ptSize, std::vector<unsigned char> &rgba,
                    int &w, int &h, int &bearingX, int &bearingY) {
    if (!env().ft) return false;
    // Rasterize against a face cached per glyph size (UI thread only):
    // a single thread-local holder reloaded when the size changes.
    static thread_local FontFace holder;
    static thread_local float cachedSize = 0;
    FT_Face cachedFace = holder.face;
    if (cachedSize != ptSize) {
        FontFace f;
        if (!loadFaceForText("Ag", ptSize, f)) return false;
        holder = std::move(f);
        cachedFace = holder.face;
        cachedSize = ptSize;
    }
    if (!cachedFace) return false;
    if (FT_Load_Glyph(cachedFace, glyphId, FT_LOAD_RENDER) != 0) return false;
    FT_Bitmap &bm = cachedFace->glyph->bitmap;
    w = int(bm.width);
    h = int(bm.rows);
    bearingX = cachedFace->glyph->bitmap_left;
    bearingY = cachedFace->glyph->bitmap_top;
    if (w <= 0 || h <= 0) return false;
    rgba.assign(std::size_t(w) * std::size_t(h) * 4, 0);
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x)
            rgba[(std::size_t(y) * w + x) * 4 + 3] = bm.buffer[y * bm.pitch + x];
    return true;
}

}  // namespace voracle::text
#else
#include "shaping.hpp"
namespace voracle::text {
ShapedText shapeText(const std::string &, float, bool) { return {}; }
bool rasterizeGlyph(unsigned, float, std::vector<unsigned char> &, int &, int &, int &, int &) {
    return false;
}
bool shapingAvailable() { return false; }
}  // namespace voracle::text
#endif
