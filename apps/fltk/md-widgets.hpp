#pragma once
// Widgets of the FLTK frontend: navigation rail, search field, voice grid,
// ambience tiles and a scroll area with a slim thumb.
//
// The voice grid is one widget on purpose: hover and selection changes only
// damage the cells they touch, and nothing is animated.
#include "md-avatars.hpp"
#include "md-theme.hpp"

#include <FL/Fl_Button.H>
#include <FL/Fl_Group.H>
#include <FL/Fl_Input.H>
#include <FL/Fl_Scroll.H>
#include <FL/Fl_Tooltip.H>
#include <FL/Fl_Widget.H>

#include <functional>
#include <string>
#include <vector>

namespace voracle::md {

// Text drawing is provided by main.cpp (HarfBuzz shaping when available,
// FLTK's native path otherwise). Vertically centred in the box.
using TextFn = void (*)(const char *text, int x, int y, int w, int h, Fl_Align align, Rgb color,
                        int size, bool bold);
inline TextFn textFn = nullptr;
inline float uiScale = 1.f;
inline int dp(float v) { return int(v * uiScale + 0.5f); }

inline void text(const std::string &s, int x, int y, int w, int h, Fl_Align align, Rgb color,
                 int size, bool bold = false) {
    if (textFn && !s.empty() && fl_not_clipped(x, y, w, h))
        textFn(s.c_str(), x, y, w, h, align, color, size, bold);
}
inline int textWidth(const std::string &s, int size, bool bold = false) {
    fl_font(bold ? FL_HELVETICA_BOLD : FL_HELVETICA, size);
    return int(std::ceil(fl_width(s.c_str())));
}
// Cut on a UTF-8 boundary and add an ellipsis when the text is too wide.
inline std::string elide(const std::string &s, int size, bool bold, int maxW) {
    if (textWidth(s, size, bold) <= maxW) return s;
    std::string cut = s;
    while (!cut.empty()) {
        while (!cut.empty() && (static_cast<unsigned char>(cut.back()) & 0xC0) == 0x80) cut.pop_back();
        if (!cut.empty()) cut.pop_back();
        if (textWidth(cut + "\xE2\x80\xA6", size, bold) <= maxW) break;
    }
    return cut + "\xE2\x80\xA6";
}

// ---- navigation rail --------------------------------------------------------
class RailLogo : public Fl_Widget {
public:
    RailLogo(int x, int y, int w, int h) : Fl_Widget(x, y, w, h) {}
    void draw() override {
        fl_rectf(x(), y(), w(), h(), fl(kSurfaceLow));
        const int m = dp(34), word = dp(52);
        drawMark(x() + (w() - m) / 2, y() + dp(16), m);
        drawWordmark(x() + (w() - word) / 2, y() + dp(56), word, kText);
    }
};

class IconButton : public Fl_Button {
public:
    IconButton(int x, int y, int w, int h, Icon icon, Rgb back = kSurfaceLow, Rgb fill = kSurfaceLow)
        : Fl_Button(x, y, w, h), icon_(icon), back_(back), fill_(fill) {
        box(FL_NO_BOX);
    }
    void selected(bool on) {
        if (on == selected_) return;
        selected_ = on;
        redraw();
    }
    int handle(int event) override {
        if (event == FL_ENTER || event == FL_LEAVE) {
            hover_ = event == FL_ENTER;
            redraw();
            Fl_Button::handle(event);
            return 1;
        }
        return Fl_Button::handle(event);
    }
    void draw() override {
        fl_rectf(x(), y(), w(), h(), fl(back_));
        const Rgb fill = selected_ || hover_ ? kContainerHigh : fill_;
        roundRectBorder(x(), y(), w(), h(), dp(10), fill, focusRing(this) ? kFocus : fill);
        const int s = dp(20);
        md::icon(icon_, x() + (w() - s) / 2, y() + (h() - s) / 2, s, selected_ || hover_ ? kText : kMuted);
    }

private:
    Icon icon_;
    Rgb back_, fill_;
    bool selected_ = false, hover_ = false;
};

// ---- search field -----------------------------------------------------------
class SearchField : public Fl_Group {
public:
    SearchField(int x, int y, int w, int h, const std::string &hint) : Fl_Group(x, y, w, h) {
        input = new Input(x + dp(14), y + dp(4), w - dp(56), h - dp(8), hint);
        end();
        resizable(input);
    }
    void draw() override {
        if (damage() & ~FL_DAMAGE_CHILD) {
            fl_rectf(x(), y(), w(), h(), fl(kSurface));
            roundRectBorder(x(), y(), w(), h(), dp(10), kContainer, kOutline);
            icon(Icon::Search, x() + w() - dp(34), y() + (h() - dp(20)) / 2, dp(20), kMuted);
        }
        draw_children();
    }
    class Input : public Fl_Input {
    public:
        Input(int x, int y, int w, int h, const std::string &hint) : Fl_Input(x, y, w, h), hint_(hint) {
            box(FL_FLAT_BOX);
            color(fl(kContainer));
            textcolor(fl(kText));
            cursor_color(fl(kText));
            selection_color(fl(kGroove));
            textsize(dp(14));
            when(FL_WHEN_CHANGED);
        }
        int handle(int event) override {
            // Escape clears the search; it must not reach the window.
            if (event == FL_KEYBOARD && Fl::event_key() == FL_Escape) {
                if (size() > 0) {
                    value("");
                    do_callback();
                }
                return 1;
            }
            return Fl_Input::handle(event);
        }
        void draw() override {
            if (size() == 0) clear_damage(FL_DAMAGE_ALL);  // repaint under the hint
            Fl_Input::draw();
            if (size() == 0) text(hint_, x() + dp(4), y(), w() - dp(4), h(), FL_ALIGN_LEFT, kMuted, dp(14));
        }

    private:
        std::string hint_;
    };
    Input *input = nullptr;
};
// Lower case without Latin accents, so "sebastien" finds "S\xC3\xA9bastien".
inline std::string foldForSearch(const std::string &s) {
    static const char *latin = "aaaaaaaceeeeiiiidnooooo/ouuuuyts";  // U+00E0..U+00FF
    std::string out;
    for (std::size_t i = 0; i < s.size(); ++i) {
        const auto c = static_cast<unsigned char>(s[i]);
        if (c == 0xC3 && i + 1 < s.size()) out += latin[static_cast<unsigned char>(s[++i]) & 0x1F];
        else out += c >= 'A' && c <= 'Z' ? char(c + 32) : char(c);
    }
    return out;
}

// ---- scroll area ------------------------------------------------------------
// One fixed-width inner group, horizontally centred; the stock scrollbar is
// overpainted with a slim rounded thumb.
class MdScroll : public Fl_Scroll {
public:
    MdScroll(int x, int y, int w, int h, Rgb background) : Fl_Scroll(x, y, w, h), bg_(background) {
        type(Fl_Scroll::VERTICAL);
        box(FL_FLAT_BOX);
        color(fl(background));
        scrollbar.box(FL_FLAT_BOX);
        scrollbar.color(fl(background));
    }
    void inner(Fl_Group *g) { inner_ = g; }
    void centreInner() {
        if (!inner_) return;
        const int free = w() - dp(kBar) - inner_->w();
        inner_->position(x() + std::max(0, free / 2), inner_->y());
    }
    void resize(int X, int Y, int W, int H) override {
        Fl_Scroll::resize(X, Y, W, H);
        centreInner();
    }
    void draw() override {
        Fl_Scroll::draw();
        if (!scrollbar.visible()) return;
        const int sx = scrollbar.x(), sy = scrollbar.y(), sw = scrollbar.w(), sh = scrollbar.h();
        fl_rectf(sx, sy, sw, sh, fl(bg_));
        const double lo = scrollbar.minimum(), hi = scrollbar.maximum();
        const double frac = hi > lo ? (scrollbar.value() - lo) / (hi - lo) : 0.0;
        const int thumb = std::max(dp(28), int(sh * scrollbar.slider_size()));
        roundRect(sx + (sw - dp(5)) / 2, sy + int((sh - thumb) * frac), dp(5), thumb, dp(3), kGroove);
    }
    static constexpr float kBar = 13.f;

private:
    Rgb bg_;
    Fl_Group *inner_ = nullptr;
};

// ---- bottom bar -------------------------------------------------------------
// Two equal fields on the same margins as the page above, at any width.
class DeviceBar : public Fl_Group {
public:
    DeviceBar(int x, int y, int w, int h) : Fl_Group(x, y, w, h) {}
    void fields(Fl_Widget *a, Fl_Widget *b) {
        a_ = a;
        b_ = b;
        place();
    }
    void resize(int X, int Y, int W, int H) override {
        Fl_Widget::resize(X, Y, W, H);
        place();
        redraw();
    }

private:
    void place() {
        if (!a_) return;
        child(0)->resize(x(), y(), w(), 1);  // separator
        const int pad = dp(20), gap = dp(8), fw = (w() - 2 * pad - gap) / 2, fy = y() + (h() - a_->h()) / 2;
        a_->resize(x() + pad, fy, fw, a_->h());
        b_->resize(x() + w() - pad - fw, fy, fw, b_->h());
    }
    Fl_Widget *a_ = nullptr, *b_ = nullptr;
};

// ---- ambience tile ----------------------------------------------------------
class AmbienceTile : public Fl_Button {
public:
    AmbienceTile(int x, int y, int w, int h, Icon icon) : Fl_Button(x, y, w, h), icon_(icon) {
        type(FL_RADIO_BUTTON);
        box(FL_NO_BOX);
    }
    int handle(int event) override {
        if (event == FL_ENTER || event == FL_LEAVE) {
            hover_ = event == FL_ENTER;
            redraw();
            Fl_Button::handle(event);
            return 1;
        }
        return Fl_Button::handle(event);
    }
    void draw() override {
        const bool on = value() != 0;
        fl_rectf(x(), y(), w(), h(), fl(kSurface));
        const Rgb fill = on || hover_ ? kContainerHigh : kContainer;
        roundRectBorder(x(), y(), w(), h(), dp(12), fill, focusRing(this) ? kFocus : (on ? kMuted : fill));
        const int d = dp(40), s = dp(20);
        const int ix = x() + dp(12), iy = y() + (h() - d) / 2;
        disc(ix, iy, d, on ? kPrimary : (hover_ ? kGroove : kContainerHigh));
        md::icon(icon_, ix + (d - s) / 2, iy + (d - s) / 2, s, on ? kOnPrimary : kText);
        const int tx = ix + d + dp(8), tw = x() + w() - tx - dp(8);
        // "Family . Detail" labels read better on two lines.
        const std::string full = label() ? label() : "";
        const std::size_t cut = full.find(" \xC2\xB7 ");
        if (cut == std::string::npos) {
            text(elide(full, dp(13), true, tw), tx, y(), tw, h(), FL_ALIGN_LEFT, kText, dp(13), true);
        } else {
            const int mid = y() + h() / 2;
            text(elide(full.substr(0, cut), dp(11), false, tw), tx, mid - dp(19), tw, dp(18),
                 FL_ALIGN_LEFT, kMuted, dp(11));
            text(elide(full.substr(cut + 4), dp(13), true, tw), tx, mid - dp(2), tw, dp(20),
                 FL_ALIGN_LEFT, kText, dp(13), true);
        }
    }

private:
    Icon icon_;
    bool hover_ = false;
};

// ---- voice browser ----------------------------------------------------------
struct VoiceCard {
    std::string id, label;
    int pitch = 0;
    bool imported = false;
    bool favorite = false;
    Fl_Image *icon = nullptr;  // pack artwork, null for drawn portraits
    // Voice bank only.
    enum State { Remote, Busy, Ready, Failed } state = Ready;
    bool female = false;
    std::string keywords;  // extra words the search accepts
};

// Also displays the online voice bank (`bank`): a click plays a sample, the
// badge downloads the voice, and an installed voice is selected like any other.
class VoicesView : public Fl_Widget {
public:
    bool bank = false;
    std::function<void(int)> onListen, onBadge;
    struct Strings {
        std::string filters[6];  // in Filter order
        std::string empty, favoriteHint;
        std::string download, remove;  // bank badge hints
    } str;
    std::vector<VoiceCard> voices;
    std::function<void(int)> onSelect, onFavorite;
    std::function<void()> onStart;

    VoicesView(int x, int y, int w, int h) : Fl_Widget(x, y, w, h) {}

    void relayout() {
        buildLayout();
        redraw();
    }
    void query(const std::string &q) {
        query_ = foldForSearch(q);
        scroll_ = 0;
        relayout();
    }
    int selected() const { return selected_; }
    void selected(int index) {
        if (index == selected_) return;
        const int old = selected_;
        selected_ = index;
        damageVoice(old);
        damageVoice(index);
    }
    void favorite(int index, bool on) {
        if (index < 0 || index >= int(voices.size())) return;
        voices[std::size_t(index)].favorite = on;
        if (filter_ == kFavorites) relayout();
        else damageVoice(index);
    }
    void playing(int index) {
        if (index == playing_) return;
        damageVoice(playing_);
        playing_ = index;
        damageVoice(playing_);
    }
    void state(int index, VoiceCard::State s) {
        auto &v = voices[std::size_t(index)];
        if (v.state == s) return;
        v.state = s;
        if (filter_ == kImported) relayout();
        else damageVoice(index);
    }
    // Shown voices that are not installed yet.
    std::vector<int> missing() const {
        std::vector<int> out;
        for (int i : shown_)
            if (voices[std::size_t(i)].state == VoiceCard::Remote || voices[std::size_t(i)].state == VoiceCard::Failed)
                out.push_back(i);
        return out;
    }
    // One line on the right of the filters.
    void note(const std::string &s) {
        if (s == note_) return;
        note_ = s;
        redraw();
    }
    void running(bool on) {
        if (on == running_) return;
        running_ = on;
        damageVoice(selected_);
    }

    void resize(int X, int Y, int W, int H) override {
        Fl_Widget::resize(X, Y, W, H);
        buildLayout();
    }

    int handle(int event) override {
        switch (event) {
            case FL_ENTER: return 1;
            case FL_MOVE: setHover(hitAt(Fl::event_x(), Fl::event_y())); return 1;
            case FL_LEAVE: setHover({}); return 1;
            case FL_FOCUS:
            case FL_UNFOCUS: damageVoice(selected_); return 1;
            case FL_MOUSEWHEEL:
                if (Fl::event_dy() == 0) return 0;
                scrollTo(scroll_ + Fl::event_dy() * dp(44));
                setHover(hitAt(Fl::event_x(), Fl::event_y()));
                return 1;
            case FL_PUSH: return push();
            case FL_DRAG:
                if (dragging_) {
                    const int track = h() - thumbH();
                    if (track > 0)
                        scrollTo(int(double(Fl::event_y() - y() - dragOffset_) / track * maxScroll()));
                }
                return 1;
            case FL_RELEASE: dragging_ = false; return 1;
            case FL_KEYBOARD: return key();
            default: return Fl_Widget::handle(event);
        }
    }

    void draw() override {
        fl_push_clip(x(), y(), w(), h());
        fl_rectf(x(), y(), w(), h(), fl(kSurface));
        for (int i = 0; i < kFilterCount; ++i) {
            const Rect &r = chips_[i];
            const bool on = i == filter_, hot = hover_ == Target{Hit::Chip, i};
            const int cy = y() + r.y - scroll_;
            if (on || hot) roundRect(x() + r.x, cy, r.w, r.h, dp(8), on ? kContainerHigh : kContainer);
            text(str.filters[i], x() + r.x, cy, r.w, r.h, FL_ALIGN_CENTER, on ? kText : kMuted, dp(13), on);
        }
        if (!note_.empty()) {
            const Rect &last = chips_[kFilterCount - 1];
            const int nx = last.x + last.w + dp(12);
            text(elide(note_, dp(12), false, w() - nx - dp(20)), x() + nx, y() + last.y - scroll_, w() - nx - dp(20),
                 last.h, FL_ALIGN_RIGHT, kMuted, dp(12));
        }
        for (std::size_t slot = 0; slot < shown_.size(); ++slot) drawCard(int(slot));
        if (shown_.empty())
            text(str.empty, x(), y() + gridTop_ + dp(60), w(), dp(30), FL_ALIGN_CENTER, kMuted, dp(14));
        if (maxScroll() > 0) roundRect(x() + w() - dp(8), thumbY(), dp(4), thumbH(), dp(2), kGroove);
        fl_pop_clip();
    }

private:
    enum Filter { kAll, kDeep, kNatural, kBright, kFavorites, kImported, kFilterCount };
    enum class Hit { None, Chip, Voice, Heart, Bar };
    struct Target {
        Hit kind = Hit::None;
        int index = 0;
        bool operator==(const Target &o) const { return kind == o.kind && index == o.index; }
    };
    struct Rect { int x = 0, y = 0, w = 0, h = 0; };

    static bool in(const Rect &r, int px, int py) {
        return px >= r.x && py >= r.y && px < r.x + r.w && py < r.y + r.h;
    }
    bool matches(const VoiceCard &v) const {
        if (!query_.empty() && foldForSearch(v.label).find(query_) == std::string::npos &&
            (v.keywords.empty() || foldForSearch(v.keywords).find(query_) == std::string::npos))
            return false;
        if (bank) switch (filter_) {  // All, Women, Men, Deep, Bright, Installed
            case 1: return v.female;
            case 2: return !v.female;
            case 3: return v.pitch <= -2;
            case 4: return v.pitch >= 6;
            case 5: return v.state == VoiceCard::Ready;
            default: return true;
        }
        switch (filter_) {
            case kDeep: return v.pitch <= -2;
            case kNatural: return v.pitch > -2 && v.pitch < 3;
            case kBright: return v.pitch >= 3;
            case kFavorites: return v.favorite;
            case kImported: return v.imported;
            default: return true;
        }
    }
    // Geometry, in content coordinates.
    void buildLayout() {
        const int pad = dp(20), inner = w() - 2 * pad;
        int cx = pad;
        for (int i = 0; i < kFilterCount; ++i) {
            const int cw = textWidth(str.filters[i], dp(13), true) + dp(24);
            chips_[i] = {cx, dp(2), cw, dp(32)};
            cx += cw + dp(4);
        }
        gridTop_ = dp(46);
        shown_.clear();
        for (std::size_t i = 0; i < voices.size(); ++i)
            if (matches(voices[i])) shown_.push_back(int(i));
        columns_ = std::max(3, inner / dp(132));
        cellW_ = inner / columns_;
        const int rows = (int(shown_.size()) + columns_ - 1) / columns_;
        contentH_ = gridTop_ + rows * cellH() + dp(12);
        scroll_ = std::clamp(scroll_, 0, maxScroll());
        hover_ = {};
    }
    int cellH() const { return dp(152); }
    int maxScroll() const { return std::max(0, contentH_ - h()); }
    int thumbH() const { return std::max(dp(36), h() * h() / std::max(1, contentH_)); }
    int thumbY() const {
        return y() + (maxScroll() ? int(double(h() - thumbH()) * scroll_ / maxScroll()) : 0);
    }
    Rect cell(int slot) const {
        return {dp(20) + (slot % columns_) * cellW_, gridTop_ + (slot / columns_) * cellH(), cellW_, cellH()};
    }
    Rect face(int slot) const {
        const Rect c = cell(slot);
        const int d = dp(100);
        return {c.x + (c.w - d) / 2, c.y + dp(12), d, d};
    }
    Rect badge(int slot) const {
        const Rect f = face(slot);
        const int d = dp(30);
        return {f.x + f.w - d + dp(3), f.y + f.h - d + dp(3), d, d};
    }

    Target hitAt(int px, int py) const {
        const int lx = px - x(), cy = py - y() + scroll_;
        if (maxScroll() > 0 && lx >= w() - dp(12)) return {Hit::Bar, 0};
        for (int i = 0; i < kFilterCount; ++i)
            if (in(chips_[i], lx, cy)) return {Hit::Chip, i};
        for (int s = 0; s < int(shown_.size()); ++s) {
            if (in(badge(s), lx, cy)) return {Hit::Heart, s};
            if (in(cell(s), lx, cy)) return {Hit::Voice, s};
        }
        return {};
    }
    void damageRect(const Rect &r) {
        const int ry = y() + r.y - scroll_;
        const int top = std::max(y(), ry), bottom = std::min(y() + h(), ry + r.h);
        if (bottom > top) damage(FL_DAMAGE_USER1, x() + r.x, top, r.w, bottom - top);
    }
    void damageVoice(int index) {
        for (std::size_t s = 0; s < shown_.size(); ++s)
            if (shown_[s] == index) damageRect(cell(int(s)));
    }
    void damageTarget(const Target &t) {
        if (t.kind == Hit::Chip) damageRect(chips_[t.index]);
        else if ((t.kind == Hit::Voice || t.kind == Hit::Heart) && t.index < int(shown_.size()))
            damageRect(cell(t.index));
    }
    void setHover(const Target &t) {
        if (t == hover_) return;
        damageTarget(hover_);
        hover_ = t;
        damageTarget(hover_);
        const bool hand = t.kind != Hit::None && t.kind != Hit::Bar;
        if (window()) window()->cursor(hand ? FL_CURSOR_HAND : FL_CURSOR_DEFAULT);
        if (t.kind == Hit::Heart) {
            const Rect r = badge(t.index);
            const bool ready = voices[std::size_t(shown_[std::size_t(t.index)])].state == VoiceCard::Ready;
            const std::string &hint = !bank ? str.favoriteHint : (ready ? str.remove : str.download);
            Fl_Tooltip::enter_area(this, r.x, r.y - scroll_, r.w, r.h, hint.c_str());
        } else {
            Fl_Tooltip::exit(this);
        }
    }
    void scrollTo(int v) {
        v = std::clamp(v, 0, maxScroll());
        if (v == scroll_) return;
        scroll_ = v;
        redraw();
    }
    void select(int index) {
        if (index != selected_ && onSelect) onSelect(index);
    }

    // Installed voices are used, the others are played.
    void activate(int index) {
        const bool ready = voices[std::size_t(index)].state == VoiceCard::Ready;
        if (ready ? bool(onSelect) : bool(onListen)) (ready ? onSelect : onListen)(index);
    }

    int push() {
        take_focus();
        const Target t = hitAt(Fl::event_x(), Fl::event_y());
        if (bank && (t.kind == Hit::Voice || t.kind == Hit::Heart)) {
            const int index = shown_[std::size_t(t.index)];
            if (t.kind == Hit::Heart) { if (onBadge) onBadge(index); }
            else if (Fl::event_button() == FL_RIGHT_MOUSE) { if (onListen) onListen(index); }
            else activate(index);
            return 1;
        }
        if (Fl::event_button() == FL_RIGHT_MOUSE) {
            if ((t.kind == Hit::Voice || t.kind == Hit::Heart) && onFavorite)
                onFavorite(shown_[std::size_t(t.index)]);
            return 1;
        }
        switch (t.kind) {
            case Hit::Chip:
                filter_ = t.index;
                scroll_ = 0;
                relayout();
                break;
            case Hit::Heart: if (onFavorite) onFavorite(shown_[std::size_t(t.index)]); break;
            case Hit::Voice:
                select(shown_[std::size_t(t.index)]);
                if (Fl::event_clicks() > 0 && !running_ && onStart) {
                    Fl::event_clicks(0);
                    onStart();
                }
                break;
            case Hit::Bar: {
                dragging_ = true;
                const int ty = thumbY(), py = Fl::event_y();
                dragOffset_ = py >= ty && py < ty + thumbH() ? py - ty : thumbH() / 2;
                break;
            }
            default: break;
        }
        return 1;
    }
    int key() {
        int slot = -1;
        for (std::size_t s = 0; s < shown_.size(); ++s)
            if (shown_[s] == selected_) slot = int(s);
        int next = slot;
        switch (Fl::event_key()) {
            case FL_Left: next = slot - 1; break;
            case FL_Right: next = slot + 1; break;
            case FL_Up: next = slot - columns_; break;
            case FL_Down: next = slot + columns_; break;
            case FL_Page_Up: scrollTo(scroll_ - h() / 2); return 1;
            case FL_Page_Down: scrollTo(scroll_ + h() / 2); return 1;
            case FL_Enter:
                if (bank && slot >= 0) {
                    if (voices[std::size_t(selected_)].state == VoiceCard::Ready) activate(selected_);
                    else if (onBadge) onBadge(selected_);
                } else if (onStart) onStart();
                return 1;
            case ' ':
                if (!bank || slot < 0) return 0;
                if (onListen) onListen(selected_);
                return 1;
            case 'f':
                if (slot >= 0 && onFavorite) onFavorite(selected_);
                return slot >= 0;
            default: return 0;
        }
        if (shown_.empty()) return 0;
        if (slot < 0) next = 0;
        if (next < 0 || next >= int(shown_.size())) return 1;
        if (bank) selected(shown_[std::size_t(next)]);  // highlight only
        else select(shown_[std::size_t(next)]);
        const Rect c = cell(next);
        if (c.y < scroll_) scrollTo(c.y);
        else if (c.y + c.h > scroll_ + h()) scrollTo(c.y + c.h - h());
        return 1;
    }

    void drawCard(int slot) {
        Rect c = cell(slot);
        c.x += x();
        c.y += y() - scroll_;
        if (!fl_not_clipped(c.x, c.y, c.w, c.h)) return;
        const int index = shown_[std::size_t(slot)];
        const VoiceCard &v = voices[std::size_t(index)];
        const bool on = index == selected_;
        const bool hot = (hover_.kind == Hit::Voice || hover_.kind == Hit::Heart) && hover_.index == slot;
        Rect f = face(slot);
        f.x += x();
        f.y += y() - scroll_;
        if (on || hot) {
            const int o = dp(6), i = o - dp(focusRing(this) && on ? 3.f : 2.f);
            disc(f.x - o, f.y - o, f.w + 2 * o, on ? kPrimary : kGroove);
            disc(f.x - i, f.y - i, f.w + 2 * i, kSurface);
        }
        Fl_RGB_Image *img = v.icon ? cache().circleOf("pk:" + v.id, v.icon, f.w) : nullptr;
        if (!img) img = avatar(v.id, f.w);
        if (img) img->draw(f.x, f.y);
        text(elide(v.label, dp(13), true, c.w - dp(6)), c.x, f.y + f.h + dp(9), c.w, dp(20),
             FL_ALIGN_CENTER, on || hot ? kText : kMuted, dp(13), true);
        if (bank) {
            drawBankBadges(v, index, slot);
            return;
        }
        const bool live = on && running_;
        if (!live && !hot && !v.favorite) return;
        Rect b = badge(slot);
        b.x += x();
        b.y += y() - scroll_;
        const int rim = dp(3), s = dp(14);
        disc(b.x, b.y, b.w, kSurface);
        const bool heartHot = hover_ == Target{Hit::Heart, slot};
        disc(b.x + rim, b.y + rim, b.w - 2 * rim, live && !hot ? kPrimary : (heartHot ? kGroove : kContainerHigh));
        icon(live && !hot ? Icon::Mic : (v.favorite ? Icon::HeartFilled : Icon::Heart), b.x + (b.w - s) / 2,
             b.y + (b.h - s) / 2, s, live && !hot ? kOnPrimary : kText);
    }

    void drawBankBadges(const VoiceCard &v, int index, int slot) {
        Rect b = badge(slot);
        b.x += x();
        b.y += y() - scroll_;
        const int rim = dp(3), s = dp(14);
        const bool hot = hover_ == Target{Hit::Heart, slot}, ready = v.state == VoiceCard::Ready;
        const Icon glyph = ready ? Icon::Check : v.state == VoiceCard::Busy ? Icon::Dots
                           : v.state == VoiceCard::Failed ? Icon::Retry : Icon::Download;
        disc(b.x, b.y, b.w, kSurface);
        disc(b.x + rim, b.y + rim, b.w - 2 * rim, ready ? kPrimary : (hot ? kGroove : kContainerHigh));
        icon(glyph, b.x + (b.w - s) / 2, b.y + (b.h - s) / 2, s, ready ? kOnPrimary : kText);
        if (index != playing_) return;
        const int px = b.x - face(slot).w + b.w - dp(6);  // opposite corner
        disc(px, b.y, b.w, kSurface);
        disc(px + rim, b.y + rim, b.w - 2 * rim, kContainerHigh);
        icon(Icon::Speaker, px + (b.w - s) / 2, b.y + (b.h - s) / 2, s, kText);
    }

    Rect chips_[kFilterCount];
    std::string note_;
    int playing_ = -1;
    std::vector<int> shown_;  // indices into voices
    std::string query_;
    Target hover_;
    int filter_ = kAll, selected_ = -1, columns_ = 3, cellW_ = 1, gridTop_ = 0;
    int contentH_ = 0, scroll_ = 0, dragOffset_ = 0;
    bool dragging_ = false, running_ = false;
};

// Selected voice at the top of the side panel.
class VoiceHero : public Fl_Widget {
public:
    VoiceHero(int x, int y, int w, int h) : Fl_Widget(x, y, w, h) {}
    void show(const VoiceCard &v, const std::string &detail) {
        voice_ = v;
        detail_ = detail;
        redraw();
    }
    void draw() override {
        fl_rectf(x(), y(), w(), h(), fl(kSurfaceLow));
        if (voice_.id.empty()) return;
        const int d = dp(148);
        Fl_RGB_Image *img = voice_.icon ? cache().circleOf("pk:" + voice_.id, voice_.icon, d) : nullptr;
        if (!img) img = avatar(voice_.id, d);
        if (img) img->draw(x() + (w() - d) / 2, y() + dp(8));
        text(elide(voice_.label, dp(20), true, w()), x(), y() + dp(168), w(), dp(28), FL_ALIGN_CENTER, kText, dp(20), true);
        text(elide(detail_, dp(12), false, w()), x(), y() + dp(196), w(), dp(18), FL_ALIGN_CENTER, kMuted, dp(12));
    }

private:
    VoiceCard voice_;
    std::string detail_;
};

}  // namespace voracle::md
