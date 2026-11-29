// A pose of the crest, the brand/LCD plates sharing the same bank at different sizes,
// and a frame of the footer storm are decoded once and kept without clobbering each other.
#include "header_plate.h"
#include "footer_storm.h"

#include <cstdio>
#include <vector>

int hdslavePlateDecodes();
int hdslaveStormInflates();

int main()
{
    using namespace hdslave_desktop;
    std::vector<uint32_t> pixels(160 * 60, 0);
    Canvas canvas;
    canvas.begin(pixels.data(), 160, 60, 1);

    HeaderPlate crest, lcd, brand;
    const Rect crestRect {0, 0, 60, 20};
    const Rect lcdRect {62, 0, 32, 20};
    const Rect brandRect {96, 0, 28, 20};

    // Interleave crest, LCD and brand (all sharing desktopHeaderBank at distinct sizes):
    // none may wipe another's cache.
    if (!brand.paint(canvas, 637, brandRect) ||
        !crest.paint(canvas, 0, crestRect) ||
        !lcd.paint(canvas, 601, lcdRect) ||
        !crest.paint(canvas, 1, crestRect) ||
        !lcd.paint(canvas, 602, lcdRect) ||
        !crest.paint(canvas, 0, crestRect) ||
        !lcd.paint(canvas, 601, lcdRect) ||
        !brand.paint(canvas, 637, brandRect))
    {
        std::fprintf(stderr, "FAIL: header plates did not paint\n");
        return 1;
    }
    // 1 brand + 2 crest + 2 lcd = 5 unique decodes.
    if (hdslavePlateDecodes() != 5)
    {
        std::fprintf(stderr, "FAIL: interleaved header plates decoded %d times, want 5\n", hdslavePlateDecodes());
        return 1;
    }

    // Two distinct window sizes for the same crest bank must coexist without thrashing.
    HeaderPlate crestBig;
    const Rect bigRect {0, 24, 80, 28};
    if (!crestBig.paint(canvas, 0, bigRect) ||
        !crest.paint(canvas, 1, crestRect) ||
        !crestBig.paint(canvas, 0, bigRect) ||
        !crest.paint(canvas, 0, crestRect))
    {
        std::fprintf(stderr, "FAIL: multi-size crest plates did not paint\n");
        return 1;
    }
    if (hdslavePlateDecodes() != 6)
    {
        std::fprintf(stderr, "FAIL: multi-size crest decoded %d times, want 6\n", hdslavePlateDecodes());
        return 1;
    }

    // Clearing caches drops retained poses so closed editors hold no decoded bitmaps.
    clearPlateCaches();
    HeaderPlate afterClear;
    if (!afterClear.paint(canvas, 0, crestRect) || hdslavePlateDecodes() != 7)
    {
        std::fprintf(stderr, "FAIL: clearPlateCaches did not release cached frames (decodes=%d)\n", hdslavePlateDecodes());
        return 1;
    }

    std::vector<uint32_t> stormPixels(400 * 48, 0);
    Canvas storm;
    storm.begin(stormPixels.data(), 400, 48, 1);
    const Rect strip {0, 0, 400, 40};
    FooterStorm first, second;
    if (first.paint(storm, strip, 0, true, true).empty())
    {
        std::fprintf(stderr, "FAIL: footer storm did not paint\n");
        return 1;
    }
    const int once = hdslaveStormInflates();
    if (second.paint(storm, strip, 0, true, true).empty() || hdslaveStormInflates() != once)
    {
        std::fprintf(stderr, "FAIL: footer frame inflated %d times after a second view, first was %d\n",
                     hdslaveStormInflates(), once);
        return 1;
    }
    clearStormCache();
    FooterStorm third;
    if (third.paint(storm, strip, 0, true, true).empty() || hdslaveStormInflates() != once + 1)
    {
        std::fprintf(stderr, "FAIL: clearStormCache did not release storm frames\n");
        return 1;
    }
    clearPlateCaches();
    clearStormCache();
    std::printf("ok  interleaved header plates, multi-size crests, cache clear and storm reuse verified\n");
    return 0;
}
