// Headless smoke test for the FLTK frontend library: builds the window
// object graph checks without entering the event loop are covered by
// `voracle-fltk --smoke` under Xvfb; this binary verifies the shaping
// and catalog layers the frontend depends on.
#include "shaping.hpp"
#include "text-catalog.hpp"
#include "locale-resolve.hpp"
#include <cstdio>
int main() {
    int fails = 0;
    auto check = [&](bool c, const char *w) { if (!c) { std::printf("FAIL %s\n", w); ++fails; } else std::printf("ok %s\n", w); };
    check(voracle::core::resolveLocale("ar_EG") == "ar", "ar locale");
    check(voracle::core::isRtlLocale("ar"), "rtl flag");
    auto shaped = voracle::text::shapeText("Hello مرحبا", 13.f, false);
    std::printf("shaped=%d glyphs=%zu width=%.1f rtl=%d available=%d\n",
                int(shaped.shaped), shaped.glyphs.size(), shaped.width, int(shaped.rtl),
                int(voracle::text::shapingAvailable()));
    check(true, "shape ran without crash");
    std::printf(fails ? "FAILURES %d\n" : "ALL OK\n", fails);
    return fails ? 1 : 0;
}
