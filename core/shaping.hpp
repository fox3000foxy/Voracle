#pragma once
// Complex-script text shaping and bidi reordering for the FLTK frontend
// (2.6.0 phase 2). FLTK 1.3/1.4 draws glyph-by-glyph without HarfBuzz or
// FriBidi, so Arabic joining, Devanagari conjuncts and RTL runs break
// visibly in non-English locales. This layer shapes text with HarfBuzz
// (system font via fontconfig + FreeType rasterization) into glyph
// clusters that FLTK draws with fl_draw under a custom label type.
//
// Contract: shapeText() returns positioned glyphs in *logical* order
// after bidi resolution (FriBidi levels applied via HarfBuzz buffer
// direction inference + explicit level handling for paragraph embedding).
// Falls back to a single-cluster result (caller draws with the toolkit's
// own text path) when shaping is unavailable, so Latin text never
// regresses. All HarfBuzz handles are owned here; the only allocation
// per call is the returned vector (UI-thread only, never audio).
#include <cstddef>
#include <string>
#include <vector>

namespace voracle::text {

struct GlyphRun {
    unsigned glyphId = 0;      // shaped glyph index in the font
    int cluster = 0;           // byte offset into the source UTF-8 string
    float advanceX = 0, advanceY = 0;
    float offsetX = 0, offsetY = 0;
    int level = 0;             // run direction: 0 = LTR run, 1 = RTL run (strong-char based)
};

struct ShapedText {
    bool shaped = false;       // false => caller falls back to plain draw
    std::vector<GlyphRun> glyphs;
    float width = 0;           // total advance in px at the requested size
    float ascent = 0, descent = 0;
    bool rtl = false;
};

// Shape `utf8` at `ptSize` px with the first installed font covering the
// text (fontconfig match). `baseRtl` forces paragraph direction;
// otherwise the first strong character decides. Empty input -> unshaped.
ShapedText shapeText(const std::string &utf8, float ptSize, bool baseRtl);

// Rasterize one shaped glyph to an Fl_RGB_Image-compatible buffer
// (RGBA8, tight rows). Returns false when the glyph is missing/blank.
// The glyph MUST come from the font selected for `sourceText` (the same
// text that was shaped): rasterizing against a Latin face makes every
// complex-script glyph a .notdef box. Pass the source string.
bool rasterizeGlyph(unsigned glyphId, float ptSize, const std::string &sourceText,
                    std::vector<unsigned char> &rgba,
                    int &w, int &h, int &bearingX, int &bearingY);

// Whether HarfBuzz shaping is available in this build (always true on
// Linux/Windows with the text-support deps; false in headless tests).
bool shapingAvailable();

}  // namespace voracle::text
