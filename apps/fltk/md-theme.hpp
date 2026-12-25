#pragma once
// Material-style theme for the FLTK frontend: colour tokens, a small SVG
// raster cache, anti-aliased rounded shapes, icons and the Voracle logo.
//
// Every visual is vector source rasterized once per (key, size, screen
// scale) through FLTK's bundled nanosvg, then blitted from the cache. No
// image files, no extra dependency, and repaints cost plain alpha blits.
#include <FL/Fl.H>
#include <FL/Fl_RGB_Image.H>
#include <FL/Fl_SVG_Image.H>
#include <FL/Fl_Widget.H>
#include <FL/fl_draw.H>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

namespace voracle::md {

// ---- colour tokens (neutral greys only, no accent hue) -----------------------
using Rgb = std::uint32_t;
inline constexpr Rgb kSurface = 0x0f0f10;        // window
inline constexpr Rgb kSurfaceLow = 0x141415;     // rail, side panel, bottom bar
inline constexpr Rgb kContainer = 0x1b1b1d;      // fields, cards
inline constexpr Rgb kContainerHigh = 0x252527;  // hover, selected
inline constexpr Rgb kOutline = 0x29292c;
inline constexpr Rgb kGroove = 0x38383c;
inline constexpr Rgb kPrimary = 0xe9e9eb;        // emphasis is brightness
inline constexpr Rgb kOnPrimary = 0x121213;
inline constexpr Rgb kFocus = 0x8c8c92;
inline constexpr Rgb kText = 0xe6e6e8;
inline constexpr Rgb kMuted = 0x8b8b91;

inline Fl_Color fl(Rgb c) {
    return fl_rgb_color(uchar(c >> 16), uchar(c >> 8), uchar(c));
}
inline Rgb rgbOf(Fl_Color c) {
    uchar r, g, b;
    Fl::get_color(c, r, g, b);
    return (Rgb(r) << 16) | (Rgb(g) << 8) | b;
}
inline std::string hex(Rgb c) {
    char buf[8];
    std::snprintf(buf, sizeof(buf), "#%06x", unsigned(c & 0xffffff));
    return buf;
}
inline Rgb shade(Rgb c, float f) {  // f<1 darkens, f>1 lightens towards white
    auto ch = [f](Rgb v) {
        const float x = float(v & 255);
        return Rgb(std::clamp(f <= 1.f ? x * f : x + (255.f - x) * (f - 1.f), 0.f, 255.f));
    };
    return (ch(c >> 16) << 16) | (ch(c >> 8) << 8) | ch(c);
}
// Focus rings only while the keyboard is in use, never after a click.
inline bool focusRing(const Fl_Widget *w) {
    const int k = Fl::event_key();
    return Fl::focus() == w && k != 0 && !(k > FL_Button && k <= FL_Button + 8);
}

// ---- raster cache -----------------------------------------------------------
class RasterCache {
public:
    // `body` is the inside of an <svg> whose viewBox is vw x vh. With
    // `circle` the result is masked by its inscribed circle (nanosvg has no
    // clipPath support).
    template <class BodyFn>
    Fl_RGB_Image *get(const std::string &key, int w, int h, float vw, float vh, BodyFn body,
                      bool circle = false) {
        if (w <= 0 || h <= 0) return nullptr;
        const float scale = std::max(1.f, Fl::screen_scale(0));
        if (scale != scale_) {  // moved to another DPI: re-rasterize lazily
            items_.clear();
            scale_ = scale;
        }
        const std::string full = key + '@' + std::to_string(w) + 'x' + std::to_string(h);
        auto it = items_.find(full);
        if (it != items_.end()) return it->second.image.get();
        Item item = rasterize(body(), w, h, vw, vh, scale, circle);
        return (items_[full] = std::move(item)).image.get();
    }
    // Shrink an existing square image into a circle. Area-averaged: portraits
    // are reduced several times, which bilinear sampling would alias.
    Fl_RGB_Image *circleOf(const std::string &key, const Fl_Image *src, int size,
                           bool lookupOnly = false) {
        const std::string full = key + "@c" + std::to_string(size);
        auto it = items_.find(full);
        if (it != items_.end()) return it->second.image.get();
        if (lookupOnly) return nullptr;
        Item item;
        if (src && src->count() == 1 && src->d() >= 1 && src->data_w() > 0 && src->data_h() > 0) {
            const int d = src->d(), sw = src->data_w(), sh = src->data_h();
            const int ld = src->ld() ? src->ld() : sw * d;
            const auto *in = reinterpret_cast<const uchar *>(src->data()[0]);
            item.pixels.reset(new uchar[std::size_t(size) * size * 4]);
            const float fx = float(sw) / float(size), fy = float(sh) / float(size);
            for (int y = 0; y < size; ++y)
                for (int x = 0; x < size; ++x) {
                    const float x0 = x * fx, x1 = x0 + fx, y0 = y * fy, y1 = y0 + fy;
                    float sum[4] = {}, total = 0.f;
                    for (int v = int(y0); v < sh && float(v) < y1; ++v)
                        for (int u = int(x0); u < sw && float(u) < x1; ++u) {
                            const float k = (std::min(x1, u + 1.f) - std::max(x0, float(u))) *
                                            (std::min(y1, v + 1.f) - std::max(y0, float(v)));
                            const uchar *p = in + v * ld + u * d;
                            const float a = k * (d == 4 ? p[3] : d == 2 ? p[1] : 255) / 255.f;
                            for (int c = 0; c < 3; ++c) sum[c] += a * p[d >= 3 ? c : 0];
                            sum[3] += a;
                            total += k;
                        }
                    uchar *o = &item.pixels[(std::size_t(y) * size + x) * 4];
                    for (int c = 0; c < 3; ++c) o[c] = sum[3] > 0.f ? uchar(std::min(255.f, sum[c] / sum[3] + 0.5f)) : 0;
                    o[3] = total > 0.f ? uchar(std::min(255.f, 255.f * sum[3] / total + 0.5f)) : 0;
                }
            maskCircle(item.pixels.get(), size, size);
            item.image = std::make_unique<Fl_RGB_Image>(item.pixels.get(), size, size, 4);
        }
        return (items_[full] = std::move(item)).image.get();
    }

private:
    struct Item {
        std::unique_ptr<uchar[]> pixels;      // must outlive image
        std::unique_ptr<Fl_RGB_Image> image;  // destroyed first
    };
    static void maskCircle(uchar *px, int w, int h) {
        const float cx = w * 0.5f, cy = h * 0.5f, r = std::min(w, h) * 0.5f;
        for (int y = 0; y < h; ++y)
            for (int x = 0; x < w; ++x) {
                const float d = r - std::hypot(x + 0.5f - cx, y + 0.5f - cy);
                uchar &a = px[(std::size_t(y) * w + x) * 4 + 3];
                a = uchar(float(a) * std::clamp(d + 0.5f, 0.f, 1.f));
            }
    }
    static Item rasterize(const std::string &body, int w, int h, float vw, float vh, float scale,
                          bool circle) {
        Item item;
        const int pw = std::max(1, int(std::lround(w * scale)));
        const int ph = std::max(1, int(std::lround(h * scale)));
        char head[200];
        std::snprintf(head, sizeof(head),
                      "<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"%d\" height=\"%d\" "
                      "viewBox=\"0 0 %d %d\" preserveAspectRatio=\"none\">",
                      int(vw), int(vh), int(vw), int(vh));
        const std::string doc = std::string(head) + body + "</svg>";
        Fl_SVG_Image svg(nullptr, doc.c_str());
        if (svg.fail()) return item;
        svg.proportional = false;
        svg.resize(pw, ph);
        svg.normalize();
        if (!svg.array || svg.d() != 4 || svg.data_w() != pw || svg.data_h() != ph) return item;
        const std::size_t bytes = std::size_t(pw) * ph * 4;
        item.pixels.reset(new uchar[bytes]);
        std::copy(svg.array, svg.array + bytes, item.pixels.get());
        if (circle) maskCircle(item.pixels.get(), pw, ph);
        item.image = std::make_unique<Fl_RGB_Image>(item.pixels.get(), pw, ph, 4);
        if (pw != w || ph != h) item.image->scale(w, h, 0, 1);
        return item;
    }
    std::unordered_map<std::string, Item> items_;
    float scale_ = 0.f;
};

inline RasterCache &cache() {
    // Never destroyed: images must not outlive FLTK's graphics driver.
    static auto *c = new RasterCache();
    return *c;
}

// ---- shapes -----------------------------------------------------------------
inline void disc(int x, int y, int d, Rgb color) {
    auto *img = cache().get("disc" + hex(color), d, d, 100, 100, [&] {
        return "<circle cx=\"50\" cy=\"50\" r=\"50\" fill=\"" + hex(color) + "\"/>";
    });
    if (img) img->draw(x, y);
}

// Rounded rectangle: four quarters of one cached disc plus flat fills.
inline void roundRect(int x, int y, int w, int h, int r, Rgb color) {
    if (w <= 0 || h <= 0 || !fl_not_clipped(x, y, w, h)) return;
    r = std::clamp(r, 0, std::min(w, h) / 2);
    fl_color(fl(color));
    if (r == 0) {
        fl_rectf(x, y, w, h);
        return;
    }
    fl_rectf(x + r, y, w - 2 * r, h);
    fl_rectf(x, y + r, r, h - 2 * r);
    fl_rectf(x + w - r, y + r, r, h - 2 * r);
    auto *img = cache().get("disc" + hex(color), 2 * r, 2 * r, 100, 100, [&] {
        return "<circle cx=\"50\" cy=\"50\" r=\"50\" fill=\"" + hex(color) + "\"/>";
    });
    if (!img) return;
    img->draw(x, y, r, r, 0, 0);
    img->draw(x + w - r, y, r, r, r, 0);
    img->draw(x, y + h - r, r, r, 0, r);
    img->draw(x + w - r, y + h - r, r, r, r, r);
}
// Filled with a border: outer shape in the border colour, inner on top.
inline void roundRectBorder(int x, int y, int w, int h, int r, Rgb fill, Rgb border, int lw = 1) {
    roundRect(x, y, w, h, r, border);
    roundRect(x + lw, y + lw, w - 2 * lw, h - 2 * lw, std::max(0, r - lw), fill);
}

// ---- icons (24x24 stroke set) -----------------------------------------------
enum class Icon { Mic, Ambience, Packs, Tune, Plus, Bolt, Heart, HeartFilled, Noise, Stop, Shuffle,
                  Home, Rain, Wind, Tree, Meadow, Off, Search, Speaker, Globe, Download, Check, Dots, Retry };

inline const char *iconPath(Icon i) {
    switch (i) {
        case Icon::Mic:
            return "<rect x='9' y='2.5' width='6' height='11.5' rx='3'/><path d='M5.5 11.5 A6.5 6.5 0 0 0 18.5 11.5 M12 18 V21.5 M8.5 21.5 H15.5'/>";
        case Icon::Ambience:
            return "<path d='M7 17.5 A4 4 0 0 1 6.6 9.6 A5.6 5.6 0 0 1 17.3 8.4 A4.6 4.6 0 0 1 17.6 17.5 Z'/><path d='M9.5 21 H14.5'/>";
        case Icon::Packs:
            return "<rect x='3.5' y='3.5' width='7' height='7' rx='2'/><rect x='3.5' y='13.5' width='7' height='7' rx='2'/><rect x='13.5' y='13.5' width='7' height='7' rx='2'/><path d='M17 3.5 V10.5 M13.5 7 H20.5'/>";
        case Icon::Tune:
            return "<path d='M4 7 H11 M17 7 H20 M4 17 H7 M13 17 H20'/><circle cx='14' cy='7' r='2.8'/><circle cx='10' cy='17' r='2.8'/>";
        case Icon::Plus: return "<path d='M12 5 V19 M5 12 H19'/>";
        case Icon::Bolt: return "<path d='M13.5 3 L5 13.5 H11.5 L10.5 21 L19 10.5 H12.5 Z'/>";
        case Icon::Heart:
        case Icon::HeartFilled:
            return "<path d='M12 20 C4.5 15 3.2 11.5 3.2 8.8 A4.6 4.6 0 0 1 12 7 A4.6 4.6 0 0 1 20.8 8.8 C20.8 11.5 19.5 15 12 20 Z'/>";
        case Icon::Noise:
            return "<path d='M3 12 H5 M8 8 V16 M12 4.5 V19.5 M16 8 V16 M19 12 H21'/>";
        case Icon::Stop: return "<rect x='6.5' y='6.5' width='11' height='11' rx='2.5'/>";
        case Icon::Shuffle:
            return "<path d='M3 7 H6.5 C11 7 12 17 16.5 17 H20.5 M3 17 H6.5 C8 17 9 16 9.8 14.6 M13 9.4 C13.8 8 15 7 16.5 7 H20.5 M18 4.2 L20.8 7 L18 9.8 M18 14.2 L20.8 17 L18 19.8'/>";
        case Icon::Home: return "<path d='M4 11 L12 4 L20 11 V20 H14.5 V14.5 H9.5 V20 H4 Z'/>";
        case Icon::Rain:
            return "<path d='M7 14 A3.8 3.8 0 0 1 6.8 6.5 A5.4 5.4 0 0 1 17 5.6 A4.2 4.2 0 0 1 17.4 14 Z M8 17.5 L7 20.5 M12.5 17.5 L11.5 20.5 M17 17.5 L16 20.5'/>";
        case Icon::Wind:
            return "<path d='M3 9 H13.5 A3 3 0 1 0 10.8 5 M3 13 H18 A3 3 0 1 1 15.3 17 M3 17 H10'/>";
        case Icon::Tree:
            return "<path d='M12 21 V13 M12 3 L6 10.5 H8.5 L4.5 16.5 H19.5 L15.5 10.5 H18 Z'/>";
        case Icon::Meadow:
            return "<circle cx='16.5' cy='7' r='3'/><path d='M3 20 C7 12 11 12 14 20 M10.5 14.8 C14 11.5 18 13 21 20 M3 20 H21'/>";
        case Icon::Off: return "<circle cx='12' cy='12' r='8.5'/><path d='M6 6 L18 18'/>";
        case Icon::Search: return "<circle cx='10.8' cy='10.8' r='6.3'/><path d='M15.6 15.6 L20 20'/>";
        case Icon::Globe:
            return "<circle cx='12' cy='12' r='8.8'/><path d='M3.2 12 H20.8 M12 3.2 C6.8 8.4 6.8 15.6 12 20.8 C17.2 15.6 17.2 8.4 12 3.2 Z'/>";
        case Icon::Download: return "<path d='M12 4 V15 M7 10.5 L12 15.5 L17 10.5 M5 20 H19'/>";
        case Icon::Check: return "<path d='M5 12.8 L10 17.5 L19.5 7'/>";
        case Icon::Dots: return "<path d='M5.5 12 H5.6 M12 12 H12.1 M18.5 12 H18.6'/>";
        case Icon::Retry: return "<path d='M19.5 12 A7.5 7.5 0 1 1 16.8 6.2 M17.5 2.8 V6.8 H13.5'/>";
        case Icon::Speaker:
            return "<path d='M4 9.5 V14.5 H7.5 L12.5 19 V5 L7.5 9.5 Z M16 9 A4.2 4.2 0 0 1 16 15 M18.6 6.2 A8 8 0 0 1 18.6 17.8'/>";
    }
    return "";
}
inline void icon(Icon i, int x, int y, int size, Rgb color) {
    auto *img = cache().get("ic" + std::to_string(int(i)) + hex(color), size, size, 24, 24, [&] {
        const bool solid = i == Icon::HeartFilled || i == Icon::Stop;
        return "<g fill='" + (solid ? hex(color) : std::string("none")) + "' stroke='" + hex(color) +
               "' stroke-width='1.8' stroke-linecap='round' stroke-linejoin='round'>" + iconPath(i) +
               "</g>";
    });
    if (img) img->draw(x, y);
}

// ---- logo -------------------------------------------------------------------
// Mark: five level-meter bars stepping down into a V, watched over by the
// oracle's eye. One colour, no gradient. The wordmark uses the same round
// stroke and repeats the bar as the pupil of its "o".
inline std::string markBody(Rgb c) {
    return "<path d='M6 9 V18 M15 14.5 V29 M24 26 V40 M33 14.5 V29 M42 9 V18' fill='none' stroke='" + hex(c) +
           "' stroke-width='6' stroke-linecap='round'/><circle cx='24' cy='13' r='5' fill='" + hex(c) + "'/>";
}
inline std::string wordmarkBody(Rgb c) {
    return "<g fill='none' stroke='" + hex(c) +
           "' stroke-width='5.6' stroke-linecap='round' stroke-linejoin='round'>"
           "<path d='M5 12 L14 30 L23 12'/><circle cx='39' cy='21' r='9.2'/>"
           "<path d='M58 30.2 V12 M58 21 C58 15 61.5 12 67 12.2'/>"
           "<circle cx='83' cy='21' r='9.2'/><path d='M92.2 12 V30.2'/>"
           "<path d='M115.6 14.6 A9.2 9.2 0 1 0 115.6 27.4'/><path d='M127 3.8 V30.2'/>"
           "<path d='M138 21 H156.4 A9.2 9.2 0 1 0 153.6 27.6'/></g>"
           "<path d='M39 19 V23' stroke='" + hex(c) + "' stroke-width='4' stroke-linecap='round'/>";
}
inline void drawMark(int x, int y, int size) {
    if (auto *img = cache().get("mark", size, size, 48, 48, [] { return markBody(kPrimary); }))
        img->draw(x, y);
}
inline void drawWordmark(int x, int y, int w, Rgb color) {
    const int h = std::max(1, w * 34 / 162);
    if (auto *img = cache().get("word" + hex(color), w, h, 162, 34, [&] { return wordmarkBody(color); }))
        img->draw(x, y);
}
// App icon: the mark on its rounded tile.
inline std::string appIconBody() {
    return "<rect width='48' height='48' rx='11' fill='#1b1b1d'/>"
           "<g transform='translate(6.7 6.5) scale(0.72)'>" + markBody(0xf2f2f3) + "</g>";
}

}  // namespace voracle::md
