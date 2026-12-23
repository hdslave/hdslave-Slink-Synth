// SP-16 touch panel. The host paints the six encoder values below this canvas.
#pragma once
#include "step_controls.h"
#include "screen.h"
#include "tb3po.h"
#include <sixteen/screen.h>
#include <sixteen/screen-v1.h>
#include "sp16_graphics.h"
#include "pulse_keys.h"
#include "../assets/sp16-thorn/index.h"
#include "../assets/sp16-thorn/controls.h"
#include <array>
#include <limits>
#include <memory>
#include <new>

extern "C" const uint32_t slink_sp16_controls[];

namespace tbmpc::sp16
{
using namespace ParamId;
struct Bank { const char* name; std::array<uint32_t, 6> ids; };
enum Page { performPage, voicePage, slidePage, lfoPage, patternPage, clockPage };
inline constexpr Bank banks[] = {
    {"Perform", {cutoff, resonance, envMod, decay, accent, volume}},
    {"Voice",   {waveform, tuning, filter, peakSpread, drive, accentDecay}},
    {"Slide",   {glide, slideTime, gate, octave, transpose, SIXTEEN_SCREEN_V1_INVALID_PARAM_ID}},
    {"LFO",     {pitchLfoAmount, pitchLfoSpeed, cutoffLfoAmount, cutoffLfoSpeed, pitchLfoShape, cutoffLfoShape}},
    {"Pattern", {seedMode, seed, mutate, density, scale, root}},
    {"Clock",   {clockDiv, swing, reset, steps, mode, SIXTEEN_SCREEN_V1_INVALID_PARAM_ID}}
};
inline constexpr uint32_t voiceControls[] = {filter, peakSpread, cutoff, resonance};
inline bool controlEnabled(uint32_t id, int filterMode, int slideMode, int playMode)
{
    return (id!=peakSpread || filterMode==filterTwinPeak) && (id!=slideTime || slideMode==1 || playMode==1);
}
// Whether turning a control can be heard now. One that cannot looks dormant, and still turns: the pattern's settings
// wait while keys play the voice, Slide's choice belongs to the pattern, and Mutate needs seeds that change.
inline bool controlHeard(uint32_t id, int filterMode, int slideMode, int playMode, int seedLocked)
{
    if (!controlEnabled(id,filterMode,slideMode,playMode)) return false;
    if (id==mutate && seedLocked==1) return false;
    if (playMode!=1) return true;
    for (const uint32_t own : {seedMode,seed,regen,seedBack,mutate,density,scale,root,octave,steps,gate,transpose,
                               clockDiv,swing,reset,glide})
        if (id==own) return false;
    return true;
}

// What the host's last key did in Mode: Sequence, in one word for the panel: a count, whether it played a step, and the
// step or the semitones it transposes by.
struct KeyUse
{
    static constexpr uint32_t after(uint32_t before, int step, int semitones)
    {
        return ((before & ~511u)+512u) | (step>=0 ? 256u | uint32_t(step) : uint32_t(semitones+128));
    }
    static void text(uint32_t use, char* to, size_t size)
    {
        if (use & 256u) std::snprintf(to,size,"Step %d",int(use & 255u)+1);
        else std::snprintf(to,size,"Key %+d",int(use & 255u)-128);
    }
};

using hdui::Ink;
constexpr Ink bg = 0xff080812, cell = 0xff100d1a, grid = 0xff302840;
constexpr Ink inactive = 0xff787583;
constexpr Ink paper = 0xfff1efff, muted = 0xffb9b1cb, steel = 0xffb6c8fa, ice = 0xff96b7ff;
// The title card starts at x=6 and the header action keys end at x=772.
constexpr int gridLeft = 6, gridWidth = 767;
constexpr int bodyTop = 100, tabTop = 247, tabWidth = 79;
constexpr int tabLeft = gridLeft+gridWidth-5*tabWidth-controls::tab.w;
constexpr int footerTop = tabTop + 2, footerHeight = 33, footerBottom = footerTop + footerHeight;
constexpr int stormX = 127;
static_assert(thorn::storm.h == footerHeight - 2, "Bake the storm at the footer aperture height");
constexpr int gridTop = 131, gridHeight = 113;
// Sequence | Notes, on every page: what plays the voice. The storm keeps the rest of its window.
constexpr int playModeKeyWidth = 59, playModeGap = 2;
constexpr int playModeX = stormX+thorn::storm.w-2*playModeKeyWidth-playModeGap;
constexpr uint32_t keyUseMs = 1500;

struct ActionButton
{
    int x, y, w, h;
    bool contains(int px,int py,int pad=0) const
    {
        return px>=x-pad && px<x+w+pad && py>=y-pad && py<y+h+pad;
    }
};
constexpr ActionButton transportButton{624,60,81,29}, regenButton{gridLeft+gridWidth-controls::regen.w,55,controls::regen.w,controls::regen.h},
                       patternSetupButton{regenButton.x,82,regenButton.w,17};

// Tapping the smiley folds the artwork away. The header becomes one 30-pixel strip (y = 2..31), with two
// background rows above it and two below, holding the SLINK wordmark and seed on one key, a framed crown,
// the step counter, Play, Regen, Edit and a half-size smiley. Every page moves up by compactLift rows, and
// the XY pads, plots and pitch rail take the extra height. The lightning stays in the footer.
constexpr int compactLift = 66, compactTop = bodyTop - compactLift;
// The header's keys and their hit areas, with and without the artwork.
struct HeaderLayout
{
    ActionButton transport, regen, edit, faceHit;
};
inline constexpr HeaderLayout fullHeader{transportButton, regenButton, patternSetupButton, {720,0,55,51}};
namespace compactStrip
{
inline constexpr int stripY = 2, stripH = 30;
// One key from the old wordmark plate through the seed plate, including the gap that separated them.
inline constexpr ActionButton identity{6,stripY,264,stripH};
// Seed taps stay on the barcode side. The wordmark itself does not recall a seed.
inline constexpr ActionButton seedPlate{126,stripY,identity.x+identity.w-126,stripH};
// The crown plate. Its picture is a uniform crop of the 332x90 crown, drawn to the plate edges.
inline constexpr ActionButton crest{275,stripY,83,stripH},
                              stepPlate{363,stripY,176,stripH},
                              face{744,stripY,30,29};
inline constexpr int crestSourceW = (crest.w * thorn::crest.h + crest.h / 2) / crest.h;
inline constexpr int crestSourceX = (thorn::crest.w - crestSourceW) / 2;
// The SLINK wordmark slice in thorn::backdrop (165x26 at 10,11), uniformly reduced to 108x17.
inline constexpr int logoSourceX = 10, logoSourceY = 11, logoSourceW = 165, logoSourceH = 26;
inline constexpr int logoDrawH = 17;
inline constexpr int logoDrawW = (logoDrawH * logoSourceW + logoSourceH / 2) / logoSourceH;
inline constexpr int logoDrawX = identity.x + 9;
inline constexpr int logoDrawY = stripY + (stripH - logoDrawH) / 2;
// The label, number and barcode sit with the wordmark. Three pixels closer than the first shared plate.
inline constexpr int seedNudge = -6;
inline constexpr int seedTitleX = seedPlate.x + 7 + seedNudge;
inline constexpr int seedDigitsX = seedTitleX + controls::seedTitle.w + 4;
inline constexpr int seedBarsX = seedDigitsX + 4 * controls::hexDigit.w + 3;
inline constexpr int stepTitleX = stepPlate.x + 7;
inline constexpr int stepNumberX = stepTitleX + controls::stepTitle.w + 4;
inline constexpr int lengthX = stepNumberX + controls::stepNumber.w + 4;
inline constexpr int traceX = lengthX + controls::length.w + 4;
inline constexpr int traceY = stripY + 4, traceH = stripH - 8;
inline constexpr int traceW = stepPlate.x + stepPlate.w - 8 - traceX;
static_assert(stripY > 0 && stripY + stripH + stripY == compactTop);
static_assert(crestSourceW == 249 && crestSourceX == 41 && crest.w * thorn::crest.h == crestSourceW * crest.h);
static_assert(crestSourceX + crestSourceW <= thorn::crest.w);
static_assert(logoDrawW == 108 && logoDrawX + logoDrawW + 2 <= seedTitleX);
static_assert(seedPlate.x > identity.x && seedPlate.x + seedPlate.w == identity.x + identity.w);
static_assert(identity.x + identity.w + 5 == crest.x && crest.x + crest.w + 5 == stepPlate.x);
static_assert(seedBarsX + 15 * 3 + 2 <= seedPlate.x + seedPlate.w - 6);
static_assert(traceW >= 48 && traceX + traceW <= stepPlate.x + stepPlate.w - 6);
static_assert(face.y == stripY && face.y + face.h <= stripY + stripH);
static_assert(2 * face.w <= thorn::face.w && 2 * face.h <= thorn::face.h);
}
inline constexpr HeaderLayout compactHeader{{544,compactStrip::stripY + 1,81,controls::transport.h},
                                            {630,compactStrip::stripY,controls::regen.w,compactStrip::stripH},
                                            {688,compactStrip::stripY,controls::regen.w,compactStrip::stripH},
                                            compactStrip::face};
static_assert(compactStrip::stepPlate.x + compactStrip::stepPlate.w + 5 == compactHeader.transport.x &&
              compactHeader.transport.x + compactHeader.transport.w + 5 == compactHeader.regen.x &&
              compactHeader.regen.x + compactHeader.regen.w + 5 == compactHeader.edit.x &&
              compactHeader.edit.x + compactHeader.edit.w + 3 == compactStrip::face.x);
static_assert(compactHeader.transport.y >= compactStrip::stripY &&
              compactHeader.transport.y + compactHeader.transport.h == compactStrip::stripY + compactStrip::stripH);

struct Raster : hdui::Raster
{
    Raster(uint32_t* pixels, int stride, int height) : hdui::Raster{pixels,stride,height} {}

    static unsigned glyph(char c) { return c >= 32 && c < 127 ? unsigned(c-32) : unsigned('?'-32); }
    static int measure(const char* s, const rave::Font& font)
    {
        int width = 0;
        for (; *s; ++s) width += font.widths[glyph(*s)];
        return width;
    }

    void label(int x, int y, int end, const char* s, Ink fg, const rave::Font& font) const
    {
        const Ink solid = fg | 0xff000000u;
        const int dy0 = y < 0 ? -y : 0;
        const int dy1 = std::min(font.height, h - y);
        if (dy0 >= dy1) return;
        const int fStride = font.stride;
        const int glyphBytes = font.height * fStride;
        for (; *s; ++s)
        {
            const unsigned index = glyph(*s);
            const int advance = font.widths[index];
            if (x + advance > end) break;
            const int maxDx = std::min(advance + 1, end - x);
            if (maxDx > 0)
            {
                const int fullPairs = maxDx >> 1;
                const bool oddTail = (maxDx & 1) != 0;
                const auto* rowInk = font.ink + index * glyphBytes + dy0 * fStride;
                Ink* dstRow = px + (y + dy0) * w + x;
                for (int dy = dy0; dy < dy1; ++dy, rowInk += fStride, dstRow += w)
                {
                    for (int p = 0; p < fullPairs; ++p)
                    {
                        const unsigned packed = rowInk[p];
                        if (!packed) continue;
                        const unsigned a0 = packed >> 4;
                        if (a0)
                            dstRow[p * 2] = (a0 == 15u) ? solid : composite(dstRow[p * 2], fg, a0);
                        const unsigned a1 = packed & 15u;
                        if (a1)
                            dstRow[p * 2 + 1] = (a1 == 15u) ? solid : composite(dstRow[p * 2 + 1], fg, a1);
                    }
                    if (oddTail)
                    {
                        const unsigned a0 = rowInk[fullPairs] >> 4;
                        if (a0)
                            dstRow[fullPairs * 2] = (a0 == 15u) ? solid : composite(dstRow[fullPairs * 2], fg, a0);
                    }
                }
            }
            x += advance;
        }
    }
    static constexpr Ink composite(Ink dest, Ink fg, unsigned a)
    {
#ifdef TBMPC_SP16
        const unsigned b = 15u - a;
        const uint32_t rb = (fg & 0x00ff00ffu) * a + (dest & 0x00ff00ffu) * b + 0x00080008u;
        const uint32_t g  = ((fg >> 8) & 255u) * a + ((dest >> 8) & 255u) * b + 8u;
        return 0xff000000u
             | (((rb * 17u + ((rb >> 4) & 0x00ff00ffu)) >> 8) & 0x00ff00ffu)
             | ((g * 17u + (g >> 4)) & 0xff00u);
#else
        const unsigned b = 15-a;
        const unsigned red = (((fg>>16)&255)*a+((dest>>16)&255)*b+7)/15;
        const unsigned green = (((fg>>8)&255)*a+((dest>>8)&255)*b+7)/15;
        const unsigned blue = ((fg&255)*a+(dest&255)*b+7)/15;
        return 0xff000000u | (red<<16) | (green<<8) | blue;
#endif
    }
    void blend(int x, int y, Ink fg, unsigned a) const
    {
        auto& dest = px[y*w+x];
        dest = composite(dest,fg,a);
    }

    // The artwork is already sampled at screen resolution with straight alpha.
    void tile(const controls::Tiles& tiles, int frame, int x, int y,
              const unsigned char (*clear)[2]=nullptr) const
    {
        const auto* source = slink_sp16_controls + tiles.offset + frame*tiles.w*tiles.h;
        if (tiles.opaque)
        {
            for (int row=0; row<tiles.h; ++row)
                std::memcpy(px+(y+row)*w+x,source+row*tiles.w,tiles.w*sizeof(Ink));
            return;
        }
        for (int row = 0; row < tiles.h; ++row)
        {
            auto* dest = px + (y+row)*w+x;
            auto span = [&](int first, int end) {
                for (int col=first; col<end; ++col)
                {
                    const Ink color = source[col];
                    const unsigned alpha = color >> 24;
                    if (alpha == 255) dest[col] = color;
                    else if (alpha)
                    {
                        const unsigned a = ((alpha + 8u) * 241u) >> 12;
                        const unsigned b = 15u - a;
                        const Ink d = dest[col];
                        const uint32_t rb = (color & 0x00ff00ffu) * a + (d & 0x00ff00ffu) * b + 0x00080008u;
                        const uint32_t g  = ((color >> 8) & 255u) * a + ((d >> 8) & 255u) * b + 8u;
                        dest[col] = 0xff000000u
                                  | (((rb * 17u + ((rb >> 4) & 0x00ff00ffu)) >> 8) & 0x00ff00ffu)
                                  | ((g * 17u + (g >> 4)) & 0xff00u);
                    }
                }
            };
            if (clear) span(0,clear[row][0]);
            span(clear ? clear[row][1] : 0,tiles.w);
            source += tiles.w;
        }
    }

    // Quantize each trace endpoint once. Only the two edge pixels need coverage scaling.
    static int traceCoordinate(double y)
    {
#if defined(TBMPC_SP16) && defined(__arm__)
        const double scaled = 16.0 * y;
        return int(scaled >= 0.0 ? scaled + 0.5 : scaled - 0.5);
#else
        return int(std::lround(16*y));
#endif
    }

    void trace(int x, double from, double to, Ink fg, int halfWidth=12, unsigned opacity=15) const
    {
        traceSixteenths(x,traceCoordinate(from),traceCoordinate(to),fg,halfWidth,opacity);
    }

    [[gnu::noinline]] void traceSixteenths(int x, int from, int to, Ink fg, int halfWidth, unsigned opacity=15) const
    {
        const int upper=std::min(from,to)-halfWidth, lower=std::max(from,to)+halfWidth;
        const int first=upper>>4, last=lower>>4;
        Ink* ptr = px + first * w + x;
        const uint32_t fgRB = fg & 0x00ff00ffu;
        const uint32_t fgG  = (fg >> 8) & 255u;
        const auto blendInline = [&](Ink& dst, unsigned a) {
            const unsigned b = 15u - a;
            const Ink d = dst;
            const uint32_t rb = fgRB * a + (d & 0x00ff00ffu) * b + 0x00080008u;
            const uint32_t g  = fgG  * a + ((d >> 8) & 255u) * b + 8u;
            dst = 0xff000000u
                | (((rb * 17u + ((rb >> 4) & 0x00ff00ffu)) >> 8) & 0x00ff00ffu)
                | ((g * 17u + (g >> 4)) & 0xff00u);
        };
        const auto edge = [&](Ink& dst, int y) {
            const int coverage = std::min(lower, (y + 1) * 16) - std::max(upper, y * 16);
            blendInline(dst, (unsigned(coverage) * opacity + 8u) >> 4);
        };
        edge(*ptr, first);
        if (first == last) return;
        ptr += w;
        if (opacity == 15u)
        {
            const Ink solid = fg | 0xff000000u;
            for (int y = first + 1; y < last; ++y, ptr += w) *ptr = solid;
        }
        else
        {
            const uint32_t preRB = fgRB * opacity + 0x00080008u;
            const uint32_t preG  = fgG  * opacity + 8u;
            const unsigned b = 15u - opacity;
            for (int y = first + 1; y < last; ++y, ptr += w)
            {
                const Ink d = *ptr;
                const uint32_t rb = preRB + (d & 0x00ff00ffu) * b;
                const uint32_t g  = preG  + ((d >> 8) & 255u) * b;
                *ptr = 0xff000000u
                     | (((rb * 17u + ((rb >> 4) & 0x00ff00ffu)) >> 8) & 0x00ff00ffu)
                     | ((g * 17u + (g >> 4)) & 0xff00u);
            }
        }
        edge(*ptr, last);
    }

    // Single zero-spill out-of-line band rasterizer for Perform pad 0 (constant fg=0xff62759d, hw=6, opacity=9).
    [[gnu::noinline]] static void tracePerformBand(const Raster& r, int boundsX, int numWords, int firstTrace,
                                                   const int16_t* __restrict traceBuf,
                                                   const uint32_t* __restrict bandBits,
                                                   int clipMin, int clipMax)
    {
        constexpr Ink fg = 0xff62759du;
        constexpr uint32_t fgRB = fg & 0x00ff00ffu;
        constexpr uint32_t fgG  = (fg >> 8) & 255u;
        constexpr unsigned opacity = 9u;
        constexpr uint32_t preRB = fgRB * opacity + 0x00080008u;
        constexpr uint32_t preG  = fgG  * opacity + 8u;
        constexpr unsigned bMid = 15u - opacity;
        const int stride = r.w;
        Ink* const basePx = r.px + boundsX;
        auto blendEdge = [](Ink& dst, unsigned a) {
            if (!a) return;
            const unsigned b = 15u - a;
            const Ink d = dst;
            const uint32_t rb = fgRB * a + (d & 0x00ff00ffu) * b + 0x00080008u;
            const uint32_t g  = fgG  * a + ((d >> 8) & 255u) * b + 8u;
            dst = 0xff000000u
                | (((rb * 17u + ((rb >> 4) & 0x00ff00ffu)) >> 8) & 0x00ff00ffu)
                | ((g * 17u + (g >> 4)) & 0xff00u);
        };
        for (int wIdx = 0; wIdx < numWords; ++wIdx)
        {
            uint32_t mask = bandBits[wIdx];
            if (!mask) continue;
            const int baseCol = wIdx << 5;
            do
            {
                const int col = baseCol + __builtin_ctz(mask);
                mask &= mask - 1u;
                const int pT = col == 0 ? firstTrace : traceBuf[col - 1];
                const int cT = traceBuf[col];
                const int upper = (pT < cT ? pT : cT) - 6;
                const int lower = (pT > cT ? pT : cT) + 6;
                const int first = upper >> 4, last = lower >> 4;
                if (first >= clipMin && last <= clipMax)
                {
                    Ink* ptr = basePx + first * stride + col;
                    if (first == last)
                    {
                        blendEdge(*ptr, (unsigned(lower - upper) * opacity + 8u) >> 4);
                        continue;
                    }
                    blendEdge(*ptr, (unsigned(16 - (upper & 15)) * opacity + 8u) >> 4);
                    ptr += stride;
                    for (int y = first + 1; y < last; ++y, ptr += stride)
                    {
#if defined(TBMPC_SP16) && defined(__arm__)
                        asm ("" : "+r"(ptr));
#endif
                        const Ink d = *ptr;
                        const uint32_t rb = preRB + (d & 0x00ff00ffu) * bMid;
                        const uint32_t g  = preG  + ((d >> 8) & 255u) * bMid;
                        *ptr = 0xff000000u
                             | (((rb * 17u + ((rb >> 4) & 0x00ff00ffu)) >> 8) & 0x00ff00ffu)
                             | ((g * 17u + (g >> 4)) & 0xff00u);
                    }
                    const unsigned botCov = unsigned(lower & 15);
                    if (botCov) blendEdge(*ptr, (botCov * opacity + 8u) >> 4);
                    continue;
                }
                if (last < clipMin || first > clipMax) continue;
                const int yStart = first > clipMin ? first : clipMin;
                const int yStop = last < clipMax ? last : clipMax;
                Ink* ptr = basePx + yStart * stride + col;
                int y = yStart;
                if (y == first)
                {
                    const int cov = std::min(lower, (first + 1) * 16) - std::max(upper, first * 16);
                    blendEdge(*ptr, (unsigned(cov) * opacity + 8u) >> 4);
                    if (y == yStop) continue;
                    ++y; ptr += stride;
                }
                const int midEnd = yStop < last ? (yStop + 1) : last;
                for (; y < midEnd; ++y, ptr += stride)
                {
#if defined(TBMPC_SP16) && defined(__arm__)
                    asm ("" : "+r"(ptr));
#endif
                    const Ink d = *ptr;
                    const uint32_t rb = preRB + (d & 0x00ff00ffu) * bMid;
                    const uint32_t g  = preG  + ((d >> 8) & 255u) * bMid;
                    *ptr = 0xff000000u
                         | (((rb * 17u + ((rb >> 4) & 0x00ff00ffu)) >> 8) & 0x00ff00ffu)
                         | ((g * 17u + (g >> 4)) & 0xff00u);
                }
                if (y == last && y <= yStop)
                {
                    const int cov = std::min(lower, (last + 1) * 16) - std::max(upper, last * 16);
                    blendEdge(*ptr, (unsigned(cov) * opacity + 8u) >> 4);
                }
            } while (mask);
        }
    }

    // Zero-spill fused LFO band rasterizer: shadow (+32, hw=12, 0xff51448a) + curve (0, hw=12, fg) in ONE pass.
    // Uses an exact per-band column bitset and padded traceBuf[0..plotW] (traceBuf[0] == firstTrace).
    [[gnu::noinline, gnu::noclone]] static void traceLfoBand(const Raster& r, int leftX, int numWords,
                                                             const int16_t* __restrict traceBuf,
                                                             const uint32_t* __restrict bandBits,
                                                             Ink fg, int clipMin, int clipMax)
    {
        const int stride = r.w;
        Ink* const basePx = r.px + leftX;
        constexpr Ink shadowSolid = 0xff51448au;
        const Ink curveSolid = fg | 0xff000000u;
        auto drawSpan = [&](int j, int upper, int lower, Ink solid) {
            const int first = upper >> 4, last = lower >> 4;
            if (last < clipMin || first > clipMax) return;
            const uint32_t fgRB = solid & 0x00ff00ffu;
            const uint32_t fgG  = (solid >> 8) & 255u;
            auto blendCov = [&](Ink& dst, unsigned cov) {
                if (cov == 16u) { dst = solid; return; }
                const unsigned a = (cov * 15u + 8u) >> 4;
                const unsigned b = 15u - a;
                const Ink d = dst;
                const uint32_t rb = fgRB * a + (d & 0x00ff00ffu) * b + 0x00080008u;
                const uint32_t g  = fgG  * a + ((d >> 8) & 255u) * b + 8u;
                dst = 0xff000000u
                    | (((rb * 17u + ((rb >> 4) & 0x00ff00ffu)) >> 8) & 0x00ff00ffu)
                    | ((g * 17u + (g >> 4)) & 0xff00u);
            };
            const int yStart = first > clipMin ? first : clipMin;
            const int yStop = last < clipMax ? last : clipMax;
            Ink* ptr = basePx + yStart * stride + j;
            int y = yStart;
            if (y == first)
            {
                blendCov(*ptr, unsigned(16 - (upper & 15)));
                ++y; ptr += stride;
            }
            const int midEnd = yStop < last ? (yStop + 1) : last;
            for (; y < midEnd; ++y, ptr += stride)
            {
#if defined(TBMPC_SP16) && defined(__arm__)
                asm ("" : "+r"(ptr));
#endif
                *ptr = solid;
            }
            if (y == last && y <= yStop)
            {
                const unsigned botCov = unsigned(lower & 15);
                if (botCov) blendCov(*ptr, botCov);
            }
        };
        for (int wIdx = 0; wIdx < numWords; ++wIdx)
        {
            uint32_t mask = bandBits[wIdx];
            if (!mask) continue;
            const int baseCol = wIdx << 5;
            do
            {
                const int j = baseCol + __builtin_ctz(mask);
                mask &= mask - 1u;
                const int pT = traceBuf[j];
                const int cT = traceBuf[j + 1];
                const int lo = pT < cT ? pT : cT;
                const int hi = pT > cT ? pT : cT;
                drawSpan(j, lo + 20, hi + 44, shadowSolid);
                drawSpan(j, lo - 12, hi + 12, curveSolid);
            } while (mask);
        }
    }

    // Zero-spill fused Voice band rasterizer: floor (hw=8) or glow (hw=26) + core (hw=11) in ONE pass.
    // yTraceBuf is padded [0..plotCols] with yTraceBuf[0] == firstTrace; floorSeg[col] == (curFloor && prevFloor).
    [[gnu::noinline, gnu::noclone]] static void traceVoiceBand(const Raster& r, int plotLeftX, int numWords,
                                                               const int16_t* __restrict yTraceBuf,
                                                               const uint8_t* __restrict floorSeg,
                                                               const uint32_t* __restrict bandBits,
                                                               int clipMin, int clipMax)
    {
        const int stride = r.w;
        Ink* const basePx = r.px + plotLeftX;
        constexpr Ink glowSolid = 0xff5156a0u;
        constexpr Ink coreSolid = 0xffdce8ffu;
        constexpr Ink floorSolid = 0xff555578u;
        static constexpr std::array<Ink, 17> coreOnGlow = [] {
            std::array<Ink, 17> t{};
            for (unsigned cov = 0; cov <= 16u; ++cov)
                t[cov] = cov == 16u ? coreSolid : composite(glowSolid, coreSolid, (cov * 15u + 8u) >> 4);
            return t;
        }();
        auto blendCov = [](Ink& dst, Ink solid, unsigned cov) {
            if (cov == 16u) { dst = solid; return; }
            const unsigned a = (cov * 15u + 8u) >> 4;
            const unsigned b = 15u - a;
            const Ink d = dst;
            const uint32_t rb = (solid & 0x00ff00ffu) * a + (d & 0x00ff00ffu) * b + 0x00080008u;
            const uint32_t g  = ((solid >> 8) & 255u) * a + ((d >> 8) & 255u) * b + 8u;
            dst = 0xff000000u
                | (((rb * 17u + ((rb >> 4) & 0x00ff00ffu)) >> 8) & 0x00ff00ffu)
                | ((g * 17u + (g >> 4)) & 0xff00u);
        };
        auto drawSpan = [&](int col, int upper, int lower, Ink solid) {
            const int first = upper >> 4, last = lower >> 4;
            if (last < clipMin || first > clipMax) return;
            const int yStart = first > clipMin ? first : clipMin;
            const int yStop = last < clipMax ? last : clipMax;
            Ink* ptr = basePx + yStart * stride + col;
            int y = yStart;
            if (y == first)
            {
                blendCov(*ptr, solid, unsigned(16 - (upper & 15)));
                ++y; ptr += stride;
            }
            const int midEnd = yStop < last ? (yStop + 1) : last;
            for (; y < midEnd; ++y, ptr += stride)
            {
#if defined(TBMPC_SP16) && defined(__arm__)
                asm ("" : "+r"(ptr));
#endif
                *ptr = solid;
            }
            if (y == last && y <= yStop)
            {
                const unsigned botCov = unsigned(lower & 15);
                if (botCov) blendCov(*ptr, solid, botCov);
            }
        };
        for (int wIdx = 0; wIdx < numWords; ++wIdx)
        {
            uint32_t mask = bandBits[wIdx];
            if (!mask) continue;
            const int baseCol = wIdx << 5;
            do
            {
                const int col = baseCol + __builtin_ctz(mask);
                mask &= mask - 1u;
                const int cT = yTraceBuf[col + 1];
                if (floorSeg[col])
                {
                    const int upper = cT - 8, lower = cT + 8;
                    const int first = upper >> 4, last = lower >> 4;
                    if (last < clipMin || first > clipMax) continue;
                    Ink* ptr = basePx + first * stride + col;
                    if (first >= clipMin) blendCov(*ptr, floorSolid, unsigned(16 - (upper & 15)));
                    if (last <= clipMax)
                    {
                        const unsigned botCov = unsigned(lower & 15);
                        if (botCov) blendCov(ptr[(last - first) * stride], floorSolid, botCov);
                    }
                    continue;
                }
                const int pT = yTraceBuf[col];
                const int lo = pT < cT ? pT : cT;
                const int hi = pT > cT ? pT : cT;
                const int gUpper = lo - 26, gLower = hi + 26;
                const int gFirst = gUpper >> 4, gLast = gLower >> 4;
                if (gLast < clipMin || gFirst > clipMax) continue;
                const int cUpper = lo - 11, cLower = hi + 11;
                const int cFirst = cUpper >> 4, cLast = cLower >> 4;
                if (__builtin_expect(gFirst < cFirst && cLast < gLast, 1))
                {
                    const int yStart = gFirst > clipMin ? gFirst : clipMin;
                    const int yStop = gLast < clipMax ? gLast : clipMax;
                    Ink* ptr = basePx + yStart * stride + col;
                    int y = yStart;
                    if (y == gFirst)
                    {
                        blendCov(*ptr, glowSolid, unsigned(16 - (gUpper & 15)));
                        ++y; ptr += stride;
                    }
                    const int preCoreEnd = yStop < cFirst ? (yStop + 1) : cFirst;
                    for (; y < preCoreEnd; ++y, ptr += stride)
                    {
#if defined(TBMPC_SP16) && defined(__arm__)
                        asm ("" : "+r"(ptr));
#endif
                        *ptr = glowSolid;
                    }
                    if (y == cFirst && y <= yStop)
                    {
                        *ptr = coreOnGlow[16 - (cUpper & 15)];
                        ++y; ptr += stride;
                    }
                    const int coreEnd = yStop < cLast ? (yStop + 1) : cLast;
                    for (; y < coreEnd; ++y, ptr += stride)
                    {
#if defined(TBMPC_SP16) && defined(__arm__)
                        asm ("" : "+r"(ptr));
#endif
                        *ptr = coreSolid;
                    }
                    if (y == cLast && y <= yStop)
                    {
                        *ptr = coreOnGlow[cLower & 15];
                        ++y; ptr += stride;
                    }
                    const int postCoreEnd = yStop < gLast ? (yStop + 1) : gLast;
                    for (; y < postCoreEnd; ++y, ptr += stride)
                    {
#if defined(TBMPC_SP16) && defined(__arm__)
                        asm ("" : "+r"(ptr));
#endif
                        *ptr = glowSolid;
                    }
                    if (y == gLast && y <= yStop)
                    {
                        const unsigned botCov = unsigned(gLower & 15);
                        if (botCov) blendCov(*ptr, glowSolid, botCov);
                    }
                }
                else
                {
                    drawSpan(col, gUpper, gLower, glowSolid);
                    drawSpan(col, cUpper, cLower, coreSolid);
                }
            } while (mask);
        }
    }

    // Band-clipped traceSixteenths (opacity == 15): used for small markers (reticle/cutoff diamond).
    [[gnu::noinline, gnu::noclone]] void traceSixteenthsClipOpaque(int x, int from, int to, Ink fg, int halfWidth,
                                                                   int yMin, int yMax) const
    {
        const int upper = std::min(from, to) - halfWidth;
        const int lower = std::max(from, to) + halfWidth;
        const int first = upper >> 4;
        const int last = lower >> 4;
        if (last < yMin || first > yMax) return;
        const int yStart = first > yMin ? first : yMin;
        const int yStop = last < yMax ? last : yMax;
        Ink* ptr = px + yStart * w + x;
        const uint32_t fgRB = fg & 0x00ff00ffu;
        const uint32_t fgG  = (fg >> 8) & 255u;
        const auto blendInline = [&](Ink& dst, unsigned a) {
            const unsigned b = 15u - a;
            const Ink d = dst;
            const uint32_t rb = fgRB * a + (d & 0x00ff00ffu) * b + 0x00080008u;
            const uint32_t g  = fgG  * a + ((d >> 8) & 255u) * b + 8u;
            dst = 0xff000000u
                | (((rb * 17u + ((rb >> 4) & 0x00ff00ffu)) >> 8) & 0x00ff00ffu)
                | ((g * 17u + (g >> 4)) & 0xff00u);
        };
        int y = yStart;
        if (y == first)
        {
            const int coverage = std::min(lower, (first + 1) * 16) - std::max(upper, first * 16);
            blendInline(*ptr, (unsigned(coverage) * 15u + 8u) >> 4);
            if (y == yStop) return;
            ++y;
            ptr += w;
        }
        const int midEnd = yStop < last ? (yStop + 1) : last;
        if (y < midEnd)
        {
            const Ink solid = fg | 0xff000000u;
            for (; y < midEnd; ++y, ptr += w) *ptr = solid;
        }
        if (y == last && y <= yStop)
        {
            const int coverage = std::min(lower, (last + 1) * 16) - std::max(upper, last * 16);
            blendInline(*ptr, (unsigned(coverage) * 15u + 8u) >> 4);
        }
    }
    static int readingWidth(const char* s, bool large=false) { return measure(s, large ? rave::large : rave::normal); }
    void reading(int x,int y,int end,const char* s,Ink fg,bool large=false) const
        { label(x,y,end,s,fg,large ? rave::large : rave::normal); }
    void text(int x,int y,const char* s,Ink fg) const { label(x,y,SIXTEEN_SCREEN_DEFAULT_WIDTH,s,fg,rave::small); }
    void right(int end,int y,const char* s,Ink fg) const { label(end-measure(s,rave::small),y,end,s,fg,rave::small); }
    enum class Join { none, left, right };

    [[gnu::always_inline]] static inline void fillSpan(Ink* __restrict dst, int count, Ink c)
    {
        if (count <= 0) return;
#if defined(TBMPC_SP16) && defined(__ARM_NEON)
        if (count >= 4)
        {
            const uint32x4_t vc = vdupq_n_u32(c);
            const int n8 = count & ~7;
            int i = 0;
            for (; i < n8; i += 8)
            {
                vst1q_u32(dst + i, vc);
                vst1q_u32(dst + i + 4, vc);
            }
            if (count & 4)
            {
                vst1q_u32(dst + i, vc);
                i += 4;
            }
            const int rem = count & 3;
            if (rem)
            {
                dst[i] = c;
                if (rem > 1) dst[i + 1] = c;
                if (rem > 2) dst[i + 2] = c;
            }
            return;
        }
        dst[0] = c;
        if (count > 1) dst[1] = c;
        if (count > 2) dst[2] = c;
#else
        std::fill(dst, dst + count, c);
#endif
    }

    void plate(int x,int y,int width,int height,Ink upper,Ink lower,Ink edge,Join join=Join::none,
               bool fillCorners=false,int holeX=0,int holeY=0,int holeW=0,int holeH=0) const
    {
        const int denom = height - 1;
        const uint32_t invD = denom > 1 ? (0xffffffffu / uint32_t(denom)) + 1u : 0u;
        const int ur = int((upper>>16)&255), ug = int((upper>>8)&255), ub = int(upper&255);
        const int dr = int((lower>>16)&255) - ur, dg = int((lower>>8)&255) - ug, db = int(lower&255) - ub;
        const auto stepChannel = [&](int base, int diff, int row) -> unsigned {
            const int num = diff * row;
            if (denom <= 1) return unsigned(base + num);
            const int delta = num >= 0 ? int((uint64_t(uint32_t(num)) * invD) >> 32)
                                       : -int((uint64_t(uint32_t(-num)) * invD) >> 32);
            return unsigned(base + delta);
        };
        const bool inBounds = x >= 0 && y >= 0 && x + width <= w && y + height <= h;
        Ink* dstRow = px + y * w + x;
        for (int row=0; row<height; ++row, dstRow += w)
        {
            const int py = y + row;
            const int left = join==Join::left ? 0 : std::max(0,4-(height-1-row));
            const int right = join==Join::right ? 0 : std::max(0,4-row);
            const int span = width-left-right;
            if (span <= 0) continue;
            if (!inBounds)
            {
                if (fillCorners)
                {
                    if (left > 0) box(x, py, left, 1, bg);
                    if (right > 0) box(x + width - right, py, right, 1, bg);
                }
                if (row==0 || row==height-1) { box(x+left,py,span,1,edge); continue; }
                box(x+left,py,1,1,edge);
                if (join!=Join::right) box(x+left+span-1,py,1,1,edge);
                const Ink face = 0xff000000u | (stepChannel(ur,dr,row)<<16) | (stepChannel(ug,dg,row)<<8) | stepChannel(ub,db,row);
                const int innerWidth = span-(join==Join::right ? 1 : 2);
                box(x+left+1,py,innerWidth,1,face);
                continue;
            }
            if (fillCorners)
            {
                if (left > 0) fillSpan(dstRow, left, bg);
                if (right > 0) fillSpan(dstRow + width - right, right, bg);
            }
            if (row==0 || row==height-1)
            {
                fillSpan(dstRow + left, span, edge);
                continue;
            }
            dstRow[left] = edge;
            if (join != Join::right) dstRow[left + span - 1] = edge;
            const int innerStart = left + 1;
            const int innerWidth = span - (join==Join::right ? 1 : 2);
            if (innerWidth <= 0) continue;
            const Ink face = 0xff000000u | (stepChannel(ur,dr,row)<<16) | (stepChannel(ug,dg,row)<<8) | stepChannel(ub,db,row);
            if (holeW > 0 && py >= holeY && py < holeY + holeH)
            {
                const int innerEnd = innerStart + innerWidth;
                const int relHole0 = holeX - x;
                const int relHole1 = relHole0 + holeW;
                const int leftEnd = std::min(innerEnd, relHole0);
                if (leftEnd > innerStart)
                    fillSpan(dstRow + innerStart, leftEnd - innerStart, face);
                const int rightStart = std::max(innerStart, relHole1);
                if (innerEnd > rightStart)
                    fillSpan(dstRow + rightStart, innerEnd - rightStart, face);
            }
            else
            {
                fillSpan(dstRow + innerStart, innerWidth, face);
            }
        }
    }

    // Repaint a rectangular sub-region of a plate's vertical gradient (rows [rowBegin, rowEnd)).
    void plateSlice(int xStart, int plateY, int width, int plateHeight, int rowBegin, int rowEnd, Ink upper, Ink lower) const
    {
        const int denom = plateHeight - 1;
        const uint32_t invD = denom > 1 ? (0xffffffffu / uint32_t(denom)) + 1u : 0u;
        const int ur = int((upper>>16)&255), ug = int((upper>>8)&255), ub = int(upper&255);
        const int dr = int((lower>>16)&255) - ur, dg = int((lower>>8)&255) - ug, db = int(lower&255) - ub;
        const auto stepChannel = [&](int base, int diff, int row) -> unsigned {
            const int num = diff * row;
            if (denom <= 1) return unsigned(base + num);
            const int delta = num >= 0 ? int((uint64_t(uint32_t(num)) * invD) >> 32)
                                       : -int((uint64_t(uint32_t(-num)) * invD) >> 32);
            return unsigned(base + delta);
        };
        const bool inBounds = xStart >= 0 && xStart + width <= w && plateY + rowBegin >= 0 && plateY + rowEnd <= h;
        Ink* dstRow = px + (plateY + rowBegin) * w + xStart;
        for (int row = rowBegin; row < rowEnd; ++row, dstRow += w)
        {
            const Ink face = 0xff000000u | (stepChannel(ur,dr,row)<<16) | (stepChannel(ug,dg,row)<<8) | stepChannel(ub,db,row);
            if (inBounds) fillSpan(dstRow, width, face);
            else box(xStart, plateY + row, width, 1, face);
        }
    }

    // Repaint a rectangular enamel slice strictly inside a control/dormant key (rows [rowBegin, rowEnd)).
    void keySlice(int xStart, int keyY, int width, int keyHeight, int rowBegin, int rowEnd, slink::keys::Face face) const
    {
        if (width <= 0 || rowEnd <= rowBegin) return;
        using slink::keys::Face;
        using slink::keys::shade;
        const bool lit = face == Face::lit || face == Face::litBit || face == Face::noteFocus;
        const bool muted = face == Face::dormant;
        const Ink top = lit ? 0xff4859a9 : muted ? 0xff202027 : face == Face::step ? 0xff221e31 : 0xff2c293d;
        const Ink foot = lit ? 0xff202751 : muted ? 0xff13131b : 0xff10101c;
        const uint32_t invH = keyHeight > 2 ? (0xffffffffu / uint32_t(keyHeight - 1)) + 1u : 0u;
        const bool inBounds = xStart >= 0 && xStart + width <= w && keyY + rowBegin >= 0 && keyY + rowEnd <= h;
        Ink* dstRow = px + (keyY + rowBegin) * w + xStart;
        for (int j = rowBegin; j < rowEnd; ++j, dstRow += w)
        {
            const int t = keyHeight > 2 ? int((uint64_t(uint32_t(256 * j)) * invH) >> 32) : (256 * j);
            const Ink enamel = shade(top, foot, std::min(256, t * 3 / 2));
            if (inBounds) fillSpan(dstRow, width, enamel);
            else box(xStart, keyY + j, width, 1, enamel);
        }
    }

    [[gnu::noinline, gnu::noclone]] void key(int x,int y,int width,int height,slink::keys::Face face,Ink well=bg,int trim=slink::keys::windowInset,bool contact=true) const
    {
        if (width < 4 || height < 4)
        {
            if (face != slink::keys::Face::window) box(x,y,width,height,well);
            return;
        }
        if (x < 0 || y < 0 || x + width > w || y + height > h)
        {
            if (face != slink::keys::Face::window) box(x,y,width,height,well);
            slink::keys::key(x,y,width,height,1,face,[&](int xx,int yy,int ww,int hh,Ink ink) {
                box(xx,yy,ww,hh,ink);
            }, trim, 0, 14, contact);
            return;
        }
        using slink::keys::Face;
        using slink::keys::shade;
        const bool note = face == Face::note || face == Face::noteFocus;
        const bool bit = face == Face::bit || face == Face::litBit;
        const bool lit = face == Face::lit || face == Face::litBit || face == Face::noteFocus;
        const bool muted = face == Face::dormant;
        const int shoulder = note ? 3 : bit ? 3 : std::max(1, std::min({14, width / 5, height / 2}));
        const int heel = std::max(1, shoulder / 3);
        const Ink top = lit ? 0xff4859a9 : muted ? 0xff202027 : face == Face::step ? 0xff221e31 : 0xff2c293d;
        const Ink foot = lit ? 0xff202751 : muted ? 0xff13131b : 0xff10101c;
        const Ink crown = lit ? 0xffb5c7fe : note ? 0xff39364b : muted ? 0xff41404a : face == Face::step ? 0xff494359 : 0xff696579;
        const Ink lip = lit ? 0xff6d81c6 : muted ? 0xff303039 : 0xff393447;
        const auto recip = [](int d) -> uint32_t {
            return d > 1 ? (0xffffffffu / uint32_t(d)) + 1u : 0u;
        };
        const auto divFast = [](int n, int d, uint32_t inv) -> int {
            return d > 1 ? int((uint64_t(uint32_t(n)) * inv) >> 32) : n;
        };
        const uint32_t invShoulder = recip(shoulder);
        const uint32_t invHeel = recip(heel);
        const uint32_t invH = recip(height - 1);
        const auto sweep = [&](int radius, uint32_t invR, int depth) {
            const int d = std::max(0, radius - depth);
            return divFast(d * d + radius / 2, radius, invR);
        };
        const Ink cornerWell = (face == Face::window) ? 0xff080812u : well;
        Ink* dstRow = px + y * w + x;
        for (int j = 0; j < height; ++j, dstRow += w)
        {
            const int fromFoot = height - 1 - j;
            const int left = std::max(sweep(heel, invHeel, j), sweep(shoulder, invShoulder, fromFoot));
            const int right = width - std::max(sweep(shoulder, invShoulder, j), sweep(heel, invHeel, fromFoot));
            if (left > 0) fillSpan(dstRow, left, cornerWell);
            if (right < width) fillSpan(dstRow + right, width - right, cornerWell);
            const int t = divFast(256 * j, height - 1, invH);
            const Ink rim = bit && !lit ? shade(0xff393249, 0xff181522, t) : shade(crown, lip, t);
            if (j == 0 || fromFoot == 0)
            {
                fillSpan(dstRow + left, right - left, rim);
            }
            else
            {
                dstRow[left] = rim;
                const Ink enamel = note ? 0xff000000u : shade(top, foot, std::min(256, t * 3 / 2));
                if (face != Face::window || j < trim || fromFoot < trim)
                {
                    fillSpan(dstRow + left + 1, right - left - 2, enamel);
                }
                else
                {
                    const int innerLeft = trim + std::max(left, -(fromFoot - trim));
                    const int innerRight = width - trim - std::max(width - right, -(j - trim));
                    fillSpan(dstRow + left + 1, innerLeft - left - 1, enamel);
                    fillSpan(dstRow + innerRight, right - 1 - innerRight, enamel);
                }
                dstRow[right - 1] = shade(rim, foot, 90);
            }
        }
        if (muted || bit) return;
        const int gleam = std::min(width / 4, 16);
        fillSpan(px + y * w + x + heel + 1, gleam,
                 lit ? 0xffe1ebff : note ? 0xff524c60 : 0xff908b9f);
        if (contact && !note && height >= 11)
        {
            const int mark = std::min(width / 5, 12);
            fillSpan(px + (y + height - 2) * w + x + width - heel - mark - 2, mark,
                     lit ? 0xff93aaff : 0xff514b67);
        }
    }

    // Halfway to the background: artwork of a control that cannot be heard now.
    void dim(int x, int y, int width, int height) const
    {
        for (int j=y; j<y+height; ++j)
        {
            Ink* row = px+j*w+x;
            for (int i=0; i<width; ++i)
                row[i] = 0xff000000u | (((row[i]>>1) & 0x007f7f7fu) + ((bg>>1) & 0x007f7f7fu));
        }
    }

    // Same swept-shoulder geometry as slink::keys::key, with a custom enamel and rim palette.
    [[gnu::noinline, gnu::noclone]] void tintedKey(int x,int y,int width,int height,Ink top,Ink foot,Ink crown,Ink lip) const
    {
        if (x < 0 || y < 0 || x + width > w || y + height > h)
        {
            box(x,y,width,height,bg);
            return;
        }
        const int shoulder = std::max(1, std::min({14, width / 5, height / 2}));
        const int heel = std::max(1, shoulder / 3);
        const auto recip = [](int d) -> uint32_t {
            return d > 1 ? (0xffffffffu / uint32_t(d)) + 1u : 0u;
        };
        const auto divFast = [](int n, int d, uint32_t inv) -> int {
            return d > 1 ? int((uint64_t(uint32_t(n)) * inv) >> 32) : n;
        };
        const uint32_t invShoulder = recip(shoulder);
        const uint32_t invHeel = recip(heel);
        const uint32_t invH = recip(height - 1);
        const auto sweep = [&](int radius, uint32_t invR, int depth) {
            const int d = std::max(0, radius - depth);
            return divFast(d * d + radius / 2, radius, invR);
        };
        Ink* dstRow = px + y * w + x;
        for (int j = 0; j < height; ++j, dstRow += w)
        {
            const int fromFoot = height - 1 - j;
            const int left = std::max(sweep(heel, invHeel, j), sweep(shoulder, invShoulder, fromFoot));
            const int right = width - std::max(sweep(shoulder, invShoulder, j), sweep(heel, invHeel, fromFoot));
            if (left > 0) fillSpan(dstRow, left, bg);
            if (right < width) fillSpan(dstRow + right, width - right, bg);
            const int t = divFast(256 * j, height - 1, invH);
            const Ink rim = slink::keys::shade(crown, lip, t);
            if (j == 0 || fromFoot == 0)
                fillSpan(dstRow + left, right - left, rim);
            else
            {
                dstRow[left] = rim;
                const Ink enamel = slink::keys::shade(top, foot, std::min(256, t * 3 / 2));
                fillSpan(dstRow + left + 1, right - left - 2, enamel);
                dstRow[right - 1] = slink::keys::shade(rim, foot, 90);
            }
        }
        const int gleam = std::min(width / 4, 16);
        fillSpan(px + y * w + x + heel + 1, gleam, slink::keys::shade(crown, 0xffffffffu, 64));
        const int contact = std::min(width / 5, 12);
        fillSpan(px + (y + height - 2) * w + x + width - heel - contact - 2, contact, slink::keys::shade(lip, crown, 80));
    }

};

}
#include "sp16_thorn.h"
namespace tbmpc::sp16
{
class Panel
{
    static constexpr int ribbonHeight = 25;
    int ribbonY() const { return 103-lift(); }
    struct Card { int x, w; };

    int ribbonControls() const
    {
        if (bank == voicePage) return int(std::size(voiceControls));
        return bank == slidePage || bank == clockPage ? 5 : 0;
    }
    Card ribbonCard(int index) const
    {
        if (bank == slidePage && index == 0)
            return {gridLeft,186};
        const int first = bank == slidePage ? gridLeft+190 : gridLeft;
        const int count = ribbonControls() - (bank == slidePage ? 1 : 0);
        const int slot = bank == slidePage ? index-1 : index;
        const int available = gridLeft+gridWidth-first+4;
        const int x = first + slot*available/count;
        return {x,first + (slot+1)*available/count - x-4};
    }
    static constexpr int slideChoiceX = gridLeft+46, slideChoiceWidth = 66, slideChoiceGap = 3;

public:
    int bank = patternPage;
    bool patternSetup = false, performPitchEdit = false;
    ThornPage thorn;
    // The smiley's switch: the artwork folded away and the pages grown into the header's rows.
    bool compact = false;
    int lift() const { return compact ? compactLift : 0; }
    int top() const { return bodyTop-lift(); }
    void setCompact(bool on)
    {
        if (compact == on) return;
        release();
        compact = thorn.compact = on;
        voiceGridKind = -1;
        voiceCardPainted = {false,false,false,false};
        performPadPainted = {false,false};
        pendingFull = dirty = true;
    }
    enum class Header { none, face, crest, edit, counter, transport, regen, seedBack, seed };
    Header headerAt(int x, int y) const
    {
        const auto& h = thorn.header();
        if (h.faceHit.contains(x,y)) return Header::face;
        if (compact)
        {
            if (y < 0 || y >= compactTop) return Header::none;
            if (compactStrip::crest.contains(x,y)) return Header::crest;
            if (h.edit.contains(x,y)) return Header::edit;
            if (compactStrip::stepPlate.contains(x,y) && x < compactStrip::traceX) return Header::counter;
            if (h.transport.contains(x,y)) return Header::transport;
            if (h.regen.contains(x,y)) return Header::regen;
            if (compactStrip::seedPlate.contains(x,y))
                return x < compactStrip::seedBarsX-3 ? Header::seedBack : Header::seed;
            return Header::none;
        }
        if (x>=186 && x<518 && y>=6 && y<96) return Header::crest;
        if (h.edit.contains(x,y)) return Header::edit;
        if (x>=528 && x<620 && y>=6 && y<96) return Header::counter;
        if (h.transport.contains(x,y)) return Header::transport;
        if (h.regen.contains(x,y)) return Header::regen;
        if (x>=7 && x<72 && y>=50 && y<96) return Header::seedBack;
        if (x>=72 && x<179 && y>=50 && y<96) return Header::seed;
        return Header::none;
    }
    static constexpr int plotLeft=40, plotRight=732, plotBottom=225;
    int plotTop() const { return 135-lift(); }
    static constexpr int performScoreTop = 207;
    int performScoreBottom() const { return shown.steps > 16 ? tabTop : tabTop-2; }
    static constexpr unsigned envelopeResolution = 4; // display steps per input step
    static constexpr uint32_t performAxes[2][2] = {{cutoff,resonance}, {envMod,decay}};
    static constexpr int padLeft(int index) { return gridLeft + index*gridWidth/2; }
    static constexpr int padWidth(int index) { return padLeft(index+1)-padLeft(index); }
    static constexpr int plotStartX(int pad,int outerInset=1) { return padLeft(pad)+(pad ? 1 : outerInset); }
    static constexpr int plotEndX(int pad,int outerInset=1) { return padLeft(pad+1)-1-(pad ? outerInset : 0); }
    ActionButton performPad(int index) const
    {
        const int top = 117-lift();
        const int left = plotStartX(index,4);
        return {left,top,plotEndX(index,4)-left+1,performScoreTop-top-3};
    }
    int performPadAt(int x, int y) const
    {
        if (x<gridLeft || x>=gridLeft+gridWidth) return -1;
        const int pad = x>=padLeft(1);
        const auto bounds = performPad(pad);
        return y>=bounds.y && y<bounds.y+bounds.h ? pad : -1;
    }
    static constexpr int lfoBottom=216;
    int lfoTop() const { return 134-lift(); }
    static constexpr uint32_t lfoRateParam(int lane) { return lane ? cutoffLfoSpeed : pitchLfoSpeed; }
    static constexpr uint32_t lfoDepthParam(int lane) { return lane ? cutoffLfoAmount : pitchLfoAmount; }
    static constexpr uint32_t lfoShapeParam(int lane) { return lane ? cutoffLfoShape : pitchLfoShape; }
    static constexpr ActionButton lfoShapeCell(int lane, int shape) { return {padLeft(lane)+7+46*shape,221,44,21}; }
    static constexpr ActionButton lfoLockCell(int lane, int axis) { return {padLeft(lane)+240+62*axis,221,60,21}; }
    struct LfoLocks { bool rate = false, depth = false; };
    std::array<LfoLocks,2> lfoLocks {};
    float lfoStartRate = 0, lfoStartDepth = 0;
    enum class Gesture { none, filterXY, performXY, lfoXY, parameter, steps };
    Gesture gesture = Gesture::none;
    StepLane lane = StepLane::number;
    int startX=0, startY=0, startStep=-1, startOffset=0, lfoLane=0, performLane=0;
    uint16_t gestureSeed=0;
    uint32_t dragParam=0;
    float startValue=0;
    bool paintOn=false;
    float voiceCutoff=0, voiceRes=0;
    uint32_t voiceMs=0;
    bool voiceInitialized=false;
    void close()
    {
        release();
        voiceGridKind=-1;
        voiceCardPainted={false,false,false,false};
        shownPatternFocus=-1;
        performPadHeld={false,false};
        performPadPainted={false,false};
        paintedBank = -1;
    }
    void release()
    {
        gesture=Gesture::none;
        thorn.capturedBank=-1;
        finger=-1;
    }
    int ribbonColumnAt(int x, int y) const
    {
        if (y < ribbonY() || y >= ribbonY()+ribbonHeight) return -1;
        for (int i=0; i<ribbonControls(); ++i)
        {
            const auto card = ribbonCard(i);
            if (x >= card.x && x < card.x+card.w) return i;
        }
        return -1;
    }
    int slideChoiceAt(int x, int y) const
    {
        if (bank != slidePage || ribbonColumnAt(x,y) != 0 || x < slideChoiceX)
            return -1;
        const int offset = x-slideChoiceX;
        const int index = offset/(slideChoiceWidth+slideChoiceGap);
        return index < 2 && offset%(slideChoiceWidth+slideChoiceGap) < slideChoiceWidth ? index : -1;
    }
    StepLane patternLane(int y) const
    {
        if (y<thorn.pitchTop()) return StepLane::number;
        if (y<thorn::scoreRow::gate) return StepLane::pitch;
        if (y<thorn::scoreRow::accent) return StepLane::gate;
        return y<thorn::scoreRow::slide ? StepLane::accent : StepLane::slide;
    }
    int performRowBoundary(int row) const
    {
        return performScoreTop + row*(performScoreBottom()-performScoreTop)/(shown.steps>16 ? 2 : 1);
    }
    bool stepHeaderContains(int step, int y) const
    {
        if (bank == patternPage)
            return y >= thorn.stepTop() && y < thorn.pitchTop();
        if (bank == performPage)
            return y >= performRowBoundary(step/16) && y < performRowBoundary(step/16+1);
        return y >= ribbonTop(step) && y < ribbonTop(step)+14;
    }
    int gridTopY() const { return gridTop-lift(); }
    int gridHeightY() const { return gridHeight+lift(); }
    int ribbonTop(int step) const { return gridTopY() + (step/16)*gridHeightY()/(shown.steps>16 ? 2 : 1); }
    int ribbonBottom(int row) const { return gridTopY() + (row+1)*gridHeightY()/(shown.steps>16 ? 2 : 1) - 1; }
    int ribbonPitchTop(int row) const
    {
        const int height = shown.steps<=16 ? 42 : bank==clockPage ? 32 : 29;
        return ribbonBottom(row)+1-height;
    }
    bool localPlay = false;
    uint32_t keyUse = 0; // the host's last key in Mode: Sequence (KeyUse)
    int finger = -1;
    bool dirty = true;
    PatternView shown {};
    std::array<float, paramCount> values {};

    void select(int page)
    {
        release();
        voiceInitialized=false;
        voiceCardPainted={false,false,false,false};
        envelopeInitialized=false;
        performPitchEdit = false;
        bank = page;
        dirty = true;
    }
    void setPerformPitchEdit(bool active)
    {
        release();
        dirty |= performPitchEdit != active;
        performPitchEdit = active;
    }
    bool turn(int delta, int steps)
    {
        if (!delta || (bank != patternPage && bank != performPage)) return false;
        if (gesture == Gesture::none)
        {
            const int current = std::clamp(thorn.selected, 0, steps - 1);
            thorn.selected = int(std::clamp<int64_t>(int64_t(current) + delta, 0, steps - 1));
        }
        return true;
    }

    int knobPage() const { return patternSetup ? patternPage : bank; }
    const char* knobPageName(int page) const
    {
        return page == patternPage && patternSetup ? "Pattern Generation" : banks[page].name;
    }
    std::array<uint32_t, 6> knobIds(int page, int steps) const
    {
        if (page != patternPage || patternSetup) return banks[page].ids;
        const uint32_t pitch = stepParamBase + stepParamSlots * std::clamp(thorn.selected, 0, steps - 1);
        return {pitch, pitch + 1, pitch + 2, pitch + 3,
                SIXTEEN_SCREEN_V1_INVALID_PARAM_ID, SIXTEEN_SCREEN_V1_INVALID_PARAM_ID};
    }
    // The Sequence | Notes switch: 0 or 1, with the whole height of the footer to aim at.
    static int playModeAt(int x, int y)
    {
        if (y < tabTop || y >= SIXTEEN_SCREEN_DEFAULT_HEIGHT || x < playModeX || x >= stormX+thorn::storm.w) return -1;
        return x >= playModeX+playModeKeyWidth+playModeGap/2;
    }
    static int tabAt(int x,int y)
    {
        if (y < footerTop || y > footerBottom || x < tabLeft || x >= tabLeft+6*tabWidth) return -1;
        return (x-tabLeft)/tabWidth;
    }

    int stepAt(int x, int y) const
    {
        if (bank == patternPage) return thorn.stepAt(shown,x,y);
        if (bank == voicePage || bank == lfoPage) return -1;
        const int top = bank == performPage ? performScoreTop : gridTopY();
        const int height = bank == performPage ? performScoreBottom()-performScoreTop : gridHeightY();
        if (x < gridLeft || x >= gridLeft + gridWidth || y < top || y >= top + height)
            return -1;
        const int rows = shown.steps > 16 ? 2 : 1;
        const int row = ((y - top + 1) * rows - 1) / height;
        if (bank == clockPage && y >= ribbonTop(row*16)+14 && y < ribbonPitchTop(row))
            return -1;
        const int columns = bank == performPage ? performColumns() : 16;
        const int col = ((x - gridLeft + 1) * columns - 1) / gridWidth;
        const int index = row * 16 + col;
        return index < shown.steps ? index : -1;
    }

    int activeDragParams(uint32_t out[2]) const
    {
        if (gesture == Gesture::filterXY)
        {
            out[0] = cutoff;
            out[1] = resonance;
            return 2;
        }
        if (gesture == Gesture::performXY)
        {
            out[0] = performAxes[performLane][0];
            out[1] = performAxes[performLane][1];
            return 2;
        }
        if (gesture == Gesture::lfoXY)
        {
            int count = 0;
            if (!lfoLocks[lfoLane].rate) out[count++] = lfoRateParam(lfoLane);
            if (!lfoLocks[lfoLane].depth) out[count++] = lfoDepthParam(lfoLane);
            return count;
        }
        if (gesture == Gesture::parameter)
        {
            out[0] = dragParam;
            return 1;
        }
        return 0;
    }

    template<typename Value>
    uint32_t renderV2(uint32_t* pixels, uint16_t width, uint16_t height, uint16_t stride, uint32_t nowMs,
                      bool full, const PatternView& next, const Value* params,
                      unsigned envelopeLevel,
                      sixteen_screen_rect_t* dirtyOut, uint32_t maxDirty)
    {
        if (pixels == nullptr || width < SIXTEEN_SCREEN_DEFAULT_WIDTH || height < SIXTEEN_SCREEN_DEFAULT_HEIGHT
            || stride < width)
            return 0;
        if (dirtyOut == nullptr || maxDirty == 0)
        {
            pendingFull |= full;
            return 0;
        }
        full |= pendingFull;
        pendingFull = false;
        const bool layoutChanged = full || dirty;
        const bool sequenceChanged = !(shown == next);
        const int oldPerformColumns = performColumns();
        const int oldPlayhead = shown.running ? shown.current : -1;
        const bool notesChanged = sequenceChanged && (shown.steps != next.steps || shown.gates != next.gates
            || shown.accents != next.accents || shown.slides != next.slides
            || !std::equal(std::begin(shown.pitch),std::end(shown.pitch),std::begin(next.pitch)));
        const int selectedStep = thorn.selectedStep(next);
        const int oldSelection = shownSelection;
        const bool selectionChanged = selectedStep != oldSelection;
        shownSelection = selectedStep;
        shown = next;
        uint64_t changes=0;
        for (uint32_t i = 0; i < paramCount; ++i)
        {
            const float v = params[i].load(std::memory_order_relaxed);
            if (v != values[i]) changes |= uint64_t(1) << paramTable[i].id;
            values[i] = v;
        }
        dirty = false;
        const int playMode = int(value(mode)), seedLocked = int(value(seedMode));
        const bool keyUseWasShown = keyUseShown;
        const bool keyUsed = keyUse != shownKeyUse;
        if (keyUsed) keyUseSince = nowMs;
        shownKeyUse = keyUse;
        keyUseShown = playMode == 0 && (keyUsed || (keyUseShown && nowMs-keyUseSince < keyUseMs));
        const bool playModeChanged = playMode != paintedPlayMode || keyUsed || keyUseShown != keyUseWasShown;
        Raster r{pixels, stride, height};
        const auto changed = [changes](std::initializer_list<uint32_t> ids) {
            for (const auto id : ids)
                if (changes & (uint64_t(1) << id)) return true;
            return false;
        };
        const bool footerChanged = layoutChanged || changed({root,scale}) || playMode != paintedPlayMode;
        const bool surfaceValid = !full && paintedBank >= 0 && paintedCompact == compact;
        const int curRoot = int(value(root)), curScale = int(value(scale));
        const bool fullFooterPaint = !surfaceValid || changed({root,scale}) || paintedRoot != curRoot || paintedScale != curScale
            || paintedPlayMode != playMode;
        if (fullFooterPaint) drawFooter(r);
        else if (paintedBank != bank) drawFooterTabs(r, paintedBank, bank);
        bool bodyChanged = layoutChanged;
        bool filterPadChanged = false, envelopePadChanged = false, performScoreChanged = false;
        ActionButton envelopeDamage{};
        uint32_t performCells = 0;
        uint32_t patternDirtySteps = 0;
        bool patternFullDraw = false;
        std::array<bool,2> lfoChanged{};
        if (layoutChanged)
        {
            if (bank == voicePage)
            {
                const int ry = ribbonY(), vgTop = voiceGridTop(), vgBot = vgTop + voiceGridHeight();
                r.box(0, top(), 780, ry - top(), bg);
                r.box(0, ry, gridLeft, ribbonHeight, bg);
                for (int i = 0; i < int(std::size(voiceControls)) - 1; ++i)
                {
                    const auto a = ribbonCard(i), b = ribbonCard(i + 1);
                    r.box(a.x + a.w, ry, b.x - (a.x + a.w), ribbonHeight, bg);
                }
                const auto lastCard = ribbonCard(int(std::size(voiceControls)) - 1);
                r.box(lastCard.x + lastCard.w, ry, 780 - (lastCard.x + lastCard.w), ribbonHeight, bg);
                r.box(0, ry + ribbonHeight, 780, vgTop - (ry + ribbonHeight), bg);
                r.box(0, vgTop, gridLeft, vgBot - vgTop, bg);
                r.box(gridLeft + gridWidth, vgTop, 780 - (gridLeft + gridWidth), vgBot - vgTop, bg);
                r.box(0, vgBot, 780, tabTop - vgBot, bg);
            }
            else if (bank == performPage)
            {
                r.box(0, top(), 780, 3, bg);
                r.box(0, top() + 3, gridLeft, tabTop - (top() + 3), bg);
                r.box(gridLeft + gridWidth, top() + 3, 780 - (gridLeft + gridWidth), tabTop - (top() + 3), bg);
                r.box(gridLeft, performScoreTop - 1, gridWidth, 1, bg);
            }
            else if (bank == lfoPage)
            {
                const int plateY = top() + 3, plateH = 141 + lift(), plateBot = plateY + plateH;
                r.box(0, top(), 780, 3, bg);
                r.box(0, plateY, gridLeft, plateH, bg);
                r.box(gridLeft + gridWidth, plateY, 780 - (gridLeft + gridWidth), plateH, bg);
                r.box(0, plateBot, 780, tabTop - plateBot, bg);
            }
            // slidePage / clockPage clear their own margins in drawPattern; patternPage uses restoreScore.
        }
        if (bank==voicePage)
        {
            const uint32_t dt=nowMs-voiceMs;
            // Follow the finger more tightly than an encoder or automation step.
            const float response=gesture==Gesture::filterXY ? 16.f : 28.f;
            const float weight=voiceInitialized ? -std::expm1(-float(dt)/response) : 1.f;
            auto track=[weight](float& display,float target) {
                const float before=display;
                display+=(target-display)*weight;
                if (std::abs(target-display)<.0005f) display=target;
                return before!=display;
            };
            const bool cutoffMoved = track(voiceCutoff,value(cutoff));
            const bool resMoved = track(voiceRes,value(resonance));
            bodyChanged |= changed({cutoff,resonance,filter,peakSpread}) || cutoffMoved || resMoved;
            voiceInitialized=true;
            voiceMs=nowMs;
            if (bodyChanged) drawVoice(r, layoutChanged, changes, cutoffMoved, resMoved);
        }
        if (bank==lfoPage)
        {
            for (int lane=0;lane<2;++lane)
            {
                const bool shapeChanged = layoutChanged || changed({lfoShapeParam(lane)});
                const bool paramChanged = changed({lfoDepthParam(lane),lfoRateParam(lane)});
                lfoChanged[lane] = shapeChanged || paramChanged;
                if (lfoChanged[lane]) drawLfo(r,lane,shapeChanged);
            }
            bodyChanged |= lfoChanged[0] || lfoChanged[1];
        }
        if (bank==performPage)
        {
            filterPadChanged = layoutChanged || oldPerformColumns != performColumns() || changed({cutoff,resonance,filter,peakSpread});
            envelopePadChanged = layoutChanged || changed({envMod,decay});
            const auto glow = advanceEnvelope(nowMs,envelopeLevel);
            performScoreChanged = layoutChanged || notesChanged;
            if (filterPadChanged) drawPerformPad(r,0,0,layoutChanged);
            if (envelopePadChanged) drawPerformPad(r,1,glow,layoutChanged);
            else if (glow != shownEnvelope)
            {
                const auto bounds = performPad(1);
                const auto [cx,cy] = padPosition(1,bounds);
                envelopeDamage = glowArea(bounds,cx,cy,envelopeHalo(std::max(glow,shownEnvelope)));
                drawEnvelopeGlow(r,envelopeDamage,cx,cy,glow);
            }
            if (!performScoreChanged)
            {
                const int playhead = shown.running ? shown.current : -1;
                auto markChanged = [&](int before, int after) {
                    if (before == after) return;
                    for (int step : {before,after})
                        if (step >= 0 && step < shown.steps)
                            performCells |= 1u << step;
                };
                markChanged(oldPlayhead,playhead);
                markChanged(oldSelection,selectedStep);
                for (uint32_t cells=performCells; cells; cells &= cells-1)
                    drawPerformCell(r,__builtin_ctz(cells),selectedStep);
            }
            if (performScoreChanged) drawPerformScore(r);
            shownEnvelope = glow;
            bodyChanged |= filterPadChanged || envelopePadChanged || envelopeDamage.w || performScoreChanged || performCells;
        }
        if (bank==slidePage || bank==clockPage)
        {
            const bool ribbonChanged = layoutChanged
                || (bank==slidePage ? changed({glide,slideTime,gate,octave,transpose,mode})
                                    : changed({clockDiv,swing,reset,steps,mode}));
            const int newFocus = finger >= 0 ? finger : thorn.focusStep(shown);
            patternFullDraw = ribbonChanged || notesChanged || shownPatternFocus < 0;
            if (patternFullDraw)
            {
                drawPattern(r);
                bodyChanged = true;
            }
            else if (newFocus != shownPatternFocus)
            {
                for (int step : {shownPatternFocus, newFocus})
                    if (step >= 0 && step < shown.steps)
                        patternDirtySteps |= 1u << step;
                if (patternDirtySteps)
                {
                    drawPatternSteps(r, patternDirtySteps, newFocus);
                    bodyChanged = true;
                }
            }
            shownPatternFocus = newFocus;
        }
        const int button=value(mode)>=.5f ? 3 : shown.running ? (localPlay?1:2) : 0;
        const int curSeed = int(value(seed));
        const bool fullHeaderPaint = !surfaceValid || changed({seed,mode}) || paintedSeed != curSeed;
        const bool stepHeaderPaint = sequenceChanged || selectionChanged || !surfaceValid || paintedButton != button;
        const bool editPaint = fullHeaderPaint || paintedPatternSetup != patternSetup;
        thorn.notice = playMode == 1 ? "NOTES MODE: PATTERN OFF"
                     : patternSetup && seedLocked == 1 && value(mutate) > 0 ? "SEED LOCKED: MUTATE HAS NO EFFECT" : nullptr;
        ThornPage::DrawFlags tf{};
        const bool thornChanged = thorn.draw(r,shown,nowMs,full,fullHeaderPaint,stepHeaderPaint,bank==patternPage,
                                             layoutChanged || notesChanged,curSeed,button,tf);
        if (editPaint)
            drawPatternSetup(r);
        if (fullHeaderPaint && playMode == 1)
        {
            // The seed and Regen make the pattern, which is not heard.
            const auto& regenKey = thorn.header().regen;
            if (compact) r.dim(compactStrip::seedTitleX,compactStrip::stripY+3,compactStrip::seedBarsX+48-compactStrip::seedTitleX,compactStrip::stripH-6);
            else r.dim(12,54,160,40);
            r.dim(regenKey.x,regenKey.y,regenKey.w,regenKey.h);
        }
        const bool switchPaint = tf.storm || playModeChanged;
        if (switchPaint) drawPlayMode(r,playMode);
        paintedPlayMode = playMode;
        paintedCompact = compact;
        paintedPatternSetup = patternSetup;
        paintedBank = bank;
        paintedButton = button;
        paintedSeed = curSeed;
        paintedRoot = curRoot;
        paintedScale = curScale;
        if (!thornChanged && !bodyChanged && !footerChanged && !switchPaint)
            return 0;

        sixteen_screen_rect_t rects[SIXTEEN_SCREEN_MAX_DIRTY]{};
        uint32_t count = 0;
        if (full || layoutChanged)
            rects[count++] = {0, 0, SIXTEEN_SCREEN_DEFAULT_WIDTH, SIXTEEN_SCREEN_DEFAULT_HEIGHT};
        else
        {
            if (tf.header)
                rects[count++] = {0, 0, SIXTEEN_SCREEN_DEFAULT_WIDTH, (uint16_t)top()};
            else if (compact)
            {
                constexpr auto& plate = compactStrip::stepPlate;
                constexpr auto& transport = compactHeader.transport;
                if (tf.stepHeader)
                    rects[count++] = {plate.x, plate.y, uint16_t(transport.x+transport.w-plate.x), uint16_t(plate.h)};
                if (tf.crest) rects[count++] = screenRect(compactStrip::crest);
                if (tf.face) rects[count++] = screenRect(compactStrip::face);
            }
            else
            {
                if (tf.stepHeader) rects[count++] = {528,10,177,81};
                if (tf.crest) rects[count++] = {186, 6, thorn::crest.w, thorn::crest.h};
                if (tf.face) rects[count++] = {ThornPage::faceX, 0, thorn::face.w, ThornPage::faceBottom};
            }
            if (bank == performPage)
            {
                for (int pad=0; pad<2; ++pad)
                    if (pad == 0 ? filterPadChanged : envelopePadChanged)
                    {
                        rects[count++] = {int16_t(padLeft(pad)),int16_t(top()+3),uint16_t(padWidth(pad)),uint16_t(performScoreTop-top()-4)};
                    }
                if (performScoreChanged)
                    rects[count++] = {gridLeft,performScoreTop,gridWidth,tabTop-performScoreTop};
                for (uint32_t cells=performCells; cells; cells &= cells-1)
                    rects[count++] = screenRect(performCell(__builtin_ctz(cells)));
                if (envelopeDamage.w)
                    rects[count++] = screenRect(envelopeDamage);
            }
            else if (bank==lfoPage)
            {
                for (int lane=0;lane<2;++lane)
                    if (lfoChanged[lane])
                        rects[count++] = {int16_t(padLeft(lane)),int16_t(top()+3),uint16_t(padWidth(lane)),uint16_t(141+lift())};
            }
            else if ((bank==slidePage || bank==clockPage) && !patternFullDraw && patternDirtySteps)
            {
                if (bank == clockPage)
                {
                    const int rows = shown.steps > 16 ? 2 : 1;
                    uint32_t pairMask = 0;
                    for (uint32_t s = patternDirtySteps; s; s &= s - 1)
                        pairMask |= 1u << (__builtin_ctz(s) & ~1);
                    for (; pairMask; pairMask &= pairMask - 1)
                    {
                        const int step0 = __builtin_ctz(pairMask);
                        const int row = step0 / 16, col = step0 % 16;
                        const int rowCount = std::min(16, int(shown.steps) - row * 16);
                        const int x0 = stepX(col), x1 = stepX(std::min(rowCount, col + 2));
                        const int y0 = ribbonTop(row * 16), bottom = ribbonBottom(row);
                        const int plotEnd = ribbonPitchTop(row);
                        const int noteY = plotEnd + (bottom - plotEnd + 1) / 2 - (thorn::pitch.h + 1) / 2;
                        const int yEnd = (row == rows - 1) ? std::min(tabTop, std::max(bottom + 1, noteY + thorn::pitch.h))
                                                           : bottom + 1;
                        rects[count++] = {int16_t(x0), int16_t(y0), uint16_t(x1 - x0), uint16_t(yEnd - y0)};
                    }
                }
                else
                {
                    const int rows = shown.steps > 16 ? 2 : 1;
                    for (uint32_t s = patternDirtySteps; s; s &= s - 1)
                    {
                        const int step = __builtin_ctz(s);
                        const int row = step / 16, col = step % 16;
                        const int x0 = stepX(col), x1 = stepX(col + 1);
                        const int y0 = ribbonTop(row * 16), bottom = ribbonBottom(row);
                        const int noteY = ribbonPitchTop(row) + (rows == 1 ? 0 : -3);
                        const int yEnd = (row == rows - 1) ? std::min(tabTop, std::max(bottom + 1, noteY + thorn::pitch.h))
                                                           : bottom + 1;
                        rects[count++] = {int16_t(x0), int16_t(y0), uint16_t(x1 - x0), uint16_t(yEnd - y0)};
                    }
                }
            }
            else if (bodyChanged || tf.score)
                rects[count++] = {0, (int16_t)top(), SIXTEEN_SCREEN_DEFAULT_WIDTH, (uint16_t)(tabTop - top())};
            else
                for (uint32_t cells = tf.columns | tf.markers; cells; cells &= cells-1)
                {
                    const int col = __builtin_ctz(cells);
                    if (tf.columns & (1u<<col))
                        rects[count++] = {(int16_t)ThornPage::columnX(col), (int16_t)top(), 42, (uint16_t)(tabTop-top())};
                    else
                        rects[count++] = screenRect(thorn.markerRect(col));
                }
            if (footerChanged)
                rects[count++] = {0, (int16_t)tabTop, SIXTEEN_SCREEN_DEFAULT_WIDTH, (uint16_t)(SIXTEEN_SCREEN_DEFAULT_HEIGHT - tabTop)};
            else if (switchPaint)
                rects[count++] = {stormX, footerTop, thorn::storm.w, footerHeight};
        }
        if (maxDirty==1 && count>1)
        {
            int left=rects[0].x, top=rects[0].y, right=left+rects[0].width, bottom=top+rects[0].height;
            for (uint32_t i=1;i<count;++i)
            {
                left=std::min(left,int(rects[i].x)); top=std::min(top,int(rects[i].y));
                right=std::max(right,rects[i].x+rects[i].width); bottom=std::max(bottom,rects[i].y+rects[i].height);
            }
            dirtyOut[0]={int16_t(left),int16_t(top),uint16_t(right-left),uint16_t(bottom-top)};
            return 1;
        }
        while (count>maxDirty)
        {
            // If the host has fewer slots, combine the pair that adds the least upload area.
            // A single slot still gets the union of every draw.
            uint32_t bestA=0, bestB=1;
            int leastExtra=std::numeric_limits<int>::max();
            sixteen_screen_rect_t merged {};
            for (uint32_t a=0; a<count; ++a)
                for (uint32_t b=a+1; b<count; ++b)
                {
                    const auto& first=rects[a];
                    const auto& second=rects[b];
                    const int x=std::min(first.x,second.x), y=std::min(first.y,second.y);
                    const int width=std::max(first.x+first.width,second.x+second.width)-x;
                    const int height=std::max(first.y+first.height,second.y+second.height)-y;
                    const int extra=width*height-first.width*first.height-second.width*second.height;
                    if (extra<leastExtra)
                    {
                        leastExtra=extra;
                        merged={int16_t(x),int16_t(y),uint16_t(width),uint16_t(height)};
                        bestA=a;
                        bestB=b;
                    }
                }
            rects[bestA]=merged;
            rects[bestB]=rects[--count];
        }
        std::copy_n(rects,count,dirtyOut);
        return count;
    }

    template<typename Value>
    bool render(const sixteen_screen_surface_v1_t& s, bool full, const PatternView& next,
                const Value* params, unsigned envelopeLevel)
    {
        if (s.width != SIXTEEN_SCREEN_V1_WIDTH || s.height != SIXTEEN_SCREEN_V1_HEIGHT)
            return false;
        sixteen_screen_rect_t rect{};
        return renderV2(s.pixels, s.width, s.height, s.stride, s.now_ms, full, next, params,
                        envelopeLevel, &rect, 1) > 0;
    }

    bool envelopeAnimating() const { return bank == performPage && envelopeInMotion; }

private:
    bool pendingFull = false;
    bool paintedCompact = false;
    bool paintedPatternSetup = false;
    int paintedBank = -1, paintedButton = -1, paintedSeed = -1, paintedRoot = -1, paintedScale = -1, paintedPlayMode = -1;
    uint32_t shownKeyUse = 0, keyUseSince = 0;
    bool keyUseShown = false;
    int shownSelection = -1;
    int shownPatternFocus = -1;
    std::array<bool,2> performPadHeld{false,false};
    std::array<bool,2> performPadPainted{false,false};
    std::array<std::array<int16_t,2>,2> performReadoutX{};
    std::array<int16_t,2> lfoSpeedEnd{}, lfoDepthEnd{};
    std::array<bool,4> voiceCardPainted{false,false,false,false};
    std::array<bool,4> voiceCardEnabled{false,false,false,false};
    std::array<int16_t,4> voiceCardReadoutX{};
    unsigned shownEnvelope = 0;
    uint32_t envelopeMs = 0;
    float displayEnvelope = 0;
    bool envelopeInitialized = false, envelopeInMotion = false;

    unsigned advanceEnvelope(uint32_t now, unsigned input)
    {
        const float target = float(input);
        if (!envelopeInitialized)
        {
            displayEnvelope = target;
            envelopeInitialized = true;
        }
        else if (displayEnvelope != target)
        {
            const float time = target > displayEnvelope ? 18.f : 55.f;
            const float weight = -std::expm1(-float(now-envelopeMs)/time);
            displayEnvelope += (target-displayEnvelope)*weight;
            if (std::abs(target-displayEnvelope) < .125f) displayEnvelope = target;
        }
        envelopeInMotion = displayEnvelope != target;
        envelopeMs = now;
        return unsigned(displayEnvelope*envelopeResolution + .5f);
    }

    static sixteen_screen_rect_t screenRect(ActionButton r)
    {
        return {int16_t(r.x),int16_t(r.y),uint16_t(r.w),uint16_t(r.h)};
    }

    void drawPatternSetup(const Raster& r) const
    {
        const auto& b = thorn.header().edit;
        constexpr auto caption = "EDIT";
        r.key(b.x,b.y,b.w,b.h,patternSetup ? slink::keys::Face::lit : slink::keys::Face::control);
        r.text(b.x+(b.w-Raster::measure(caption,rave::small))/2,b.y+(b.h-13)/2,caption,paper);
    }

    void drawFooterTabs(const Raster& r, int oldBank, int newBank) const
    {
        auto paintTab = [&](int i) {
            if (i < 0 || i >= int(std::size(banks))) return;
            const int x = tabLeft + i * tabWidth;
            r.tile(controls::tab, i + (i == newBank ? int(std::size(banks)) : 0), x, footerTop);
            if (i) r.box(x - 2, footerTop + footerHeight / 2 + 1, 2, 1, i == newBank ? ice : 0xff524b69);
        };
        paintTab(oldBank);
        if (newBank != oldBank) paintTab(newBank);
    }

    void drawFooter(const Raster& r) const
    {
        const int right = stormX + thorn::storm.w;
        const int tabsEnd = tabLeft + 5 * tabWidth + controls::tab.w;
        r.box(0, tabTop, 780, footerTop - tabTop, bg);
        r.box(0, footerBottom, 780, 285 - footerBottom, bg);
        r.box(0, footerTop, gridLeft, footerHeight, bg);
        r.box(gridLeft + controls::scaleKey.w, footerTop, stormX - (gridLeft + controls::scaleKey.w), footerHeight, bg);
        r.box(right, footerTop, tabLeft - right, footerHeight, bg);
        for (int i = 0; i < int(std::size(banks)) - 1; ++i)
            r.box(tabLeft + i * tabWidth + controls::tab.w, footerTop, tabWidth - controls::tab.w, footerHeight, bg);
        r.box(tabsEnd, footerTop, 780 - tabsEnd, footerHeight, bg);
        static_assert(controls::scaleName.count == scaleCount);
        static_assert(controls::root.count == std::size(rootChoices));
        r.tile(controls::scaleKey,0,gridLeft,footerTop);
        const int rootIndex = int(value(root));
        const int slashX = rootChoices[rootIndex][1] ? 34 : 28;
        r.tile(controls::root,rootIndex,15,255);
        r.tile(controls::slash,0,slashX,255);
        const int choice = int(value(scale)), scaleX = slashX+9;
        if (isAddedMinorScale(choice))
            r.label(scaleX,259,gridLeft+controls::scaleKey.w,scaleShortNames[choice],paper,rave::small);
        else
        {
            // The original artwork still has the Folk and Japanese captions in their former slots.
            int tile = choice;
            if (choice == scaleFromVersion2(harmonicMinorScale)) tile = harmonicMinorScale;
            if (choice == scaleFromVersion2(ascendingMelodicMinorScale)) tile = ascendingMelodicMinorScale;
            r.tile(controls::scaleName,tile,scaleX,255);
        }
        if (value(mode) >= .5f) r.dim(gridLeft,footerTop,controls::scaleKey.w,footerHeight);
        for (int i=0; i<int(std::size(banks)); ++i)
        {
            const int x = tabLeft+i*tabWidth;
            r.tile(controls::tab,i+(i==bank ? int(std::size(banks)) : 0),x,footerTop);
            if (i) r.box(x-2,footerTop+footerHeight/2+1,2,1,i==bank ? ice : 0xff524b69);
        }
    }
    // What plays the voice, and one tap to change it. A key the host sent to the sequence shows what it did there.
    void drawPlayMode(const Raster& r, int playMode) const
    {
        constexpr int stormShown = playModeX-playModeGap-stormX;
        r.key(stormX,footerTop,stormShown,footerHeight,slink::keys::Face::window,bg,1,false);
        char used[16] = "";
        if (keyUseShown) KeyUse::text(shownKeyUse,used,sizeof(used));
        for (int i=0; i<2; ++i)
        {
            const int x = playModeX+i*(playModeKeyWidth+playModeGap);
            const bool active = i == playMode;
            r.box(x-playModeGap,footerTop,playModeGap,footerHeight,bg);
            r.key(x,footerTop,playModeKeyWidth,footerHeight,active ? slink::keys::Face::lit : slink::keys::Face::control);
            const char* label = i==0 && keyUseShown ? used : modeChoices[i];
            r.text(x+(playModeKeyWidth-Raster::measure(label,rave::small))/2,footerTop+(footerHeight-rave::small.height)/2,
                   label,active?paper:muted);
        }
    }
    void drawSlideSwitch(const Raster& r) const
    {
        const bool heard = value(mode) < .5f;
        r.text(gridLeft+9,ribbonY()+6,"Slide",heard ? muted : inactive);
        for (int i=0; i<2; ++i)
        {
            const int x = slideChoiceX+i*(slideChoiceWidth+slideChoiceGap);
            const bool active = i == int(value(glide));
            r.key(x,ribbonY()+2,slideChoiceWidth,ribbonHeight-4,!heard ? slink::keys::Face::dormant
                  : active ? slink::keys::Face::lit : slink::keys::Face::control);
            const char* label = glideChoices[i];
            r.text(x+(slideChoiceWidth-Raster::measure(label,rave::small))/2,ribbonY()+6,label,
                   heard ? (active?paper:muted) : (active?muted:inactive));
        }
    }

    void drawRibbonControls(const Raster& r) const
    {
        const TextContext ctx {value(resonance),value(filter),value(peakSpread)};
        for (int i=0; i<ribbonControls(); ++i)
        {
            const auto [x,width] = ribbonCard(i);
            const uint32_t id = banks[bank].ids[i];
            const bool enabled = controlHeard(id,int(value(filter)),int(value(glide)),int(value(mode)),int(value(seedMode)));
            r.key(x,ribbonY(),width,ribbonHeight,enabled ? slink::keys::Face::control : slink::keys::Face::dormant);
            if (bank == slidePage && i == 0)
            {
                drawSlideSwitch(r);
                continue;
            }
            const auto& param = paramTable[paramIndex(id)];
            char text[64];
            formatParam(param,value(id),text,sizeof(text),ctx);
            const char* label = param.name;
            if (id == slideTime) label = "303 Time";
            if (id == gate) label = "Gate Length";
            if (id == clockDiv) label = "Division";
            r.text(x+9,ribbonY()+6,label,enabled ? muted : inactive);
            r.right(x+width-10,ribbonY()+6,text,enabled ? paper : inactive);
        }

    }

    static Card stepKey(int col)
    {
        const int left = stepX(col) + (col!=0);
        const int end = stepX(col+1) - (col!=15);
        return {left,end-left};
    }

    void drawClockRulerPair(const Raster& r, int row, int col, int count, int top, int bottom, int focus) const
    {
        const int middle = (top+bottom)/2;
        const double beats = clockDivBeats[int(value(clockDiv))];
        const double swingShare = value(swing);
        const int end = stepX(std::min(count,col+2));
        const int x = stepX(col);
        const int straight = stepX(col+1);
        const bool paired = col+1 < count;
        const int split = paired ? straight+int(std::lround((end-x)*(swingShare-.5))) : end;
        const double beat = (row*16+col)*beats;
        const bool bar = std::abs(beat/4-std::round(beat/4)) < 1e-6;
        const bool first = focus == row*16+col;
        const bool second = paired && focus == row*16+col+1;
        for (int i=col; i<std::min(count,col+2); ++i)
        {
            const auto key = stepKey(i);
            r.box(key.x,top+1,key.w,bottom-top-2,focus==row*16+i ? 0xff1c2a58 : 0xff111225);
        }
        r.box(x+2,top+(bar?1:3),bar?2:1,bottom-top-(bar?2:6),bar?paper:steel);
        if (paired) r.box(straight,top+2,1,bottom-top-4,0xff69588e);
        r.box(x+6,middle-3,split-x-8,6,first?0xff7295ee:0xff36497f);
        r.box(x+6,middle-3,split-x-8,1,first?paper:ice);
        if (paired)
        {
            r.box(split+3,middle-3,end-split-6,6,second?0xff8972d6:0xff4d376d);
            r.box(split+3,middle-3,end-split-6,1,second?paper:0xffb292eb);
            r.box(split-1,middle-4,2,8,second?paper:ice);
        }
    }

    void drawClockRuler(const Raster& r, int row, int top, int bottom, int focus) const
    {
        const int count = std::min(16,int(shown.steps)-row*16);
        for (int col=0; col<count; col+=2)
            drawClockRulerPair(r, row, col, count, top, bottom, focus);
    }

    // Trace slide connector pixels for step `fromStep` across j in [jFirst, jLast] (where xEdge = stepX(col + 1)).
    void drawSlideSpan(const Raster& r, int fromStep, int xEdge, int y0, int y1, int jFirst, int jLast,
                       bool showSlide, bool mode303, double glideSpeed) const
    {
        constexpr double previewSeconds = .06;
        const int startPitch = shown.pitch[fromStep], endPitch = shown.pitch[fromStep + 1];
        double previous = y0;
        for (int j=0; j<=jLast; ++j)
        {
            const double t = j/12.0;
            double amount = t*t*(3-2*t);
            if (showSlide && mode303)
                amount = -std::expm1(-t*glideSpeed);
            else if (showSlide && endPitch != startPitch)
            {
                const auto ticks = int64_t(t*previewSeconds*moduleTickRate);
                amount = double(Tb3po::slideAfter(startPitch,endPitch,ticks)-startPitch)/(endPitch-startPitch);
            }
            const double next = y0+(y1-y0)*amount;
            if (j >= jFirst)
                r.trace(xEdge-6+j,previous,next,showSlide ? ice : muted);
            previous = next;
        }
    }

    // Incremental playhead update for Slide & Clock: repaints only the steps whose focus bit flipped.
    void drawPatternSteps(const Raster& r, uint32_t stepMask, int focus) const
    {
        if (shown.steps <= 0 || !stepMask) return;
        const int rows = shown.steps > 16 ? 2 : 1;
        if (bank == clockPage)
        {
            uint32_t pairMask = 0;
            for (uint32_t s = stepMask; s; s &= s - 1)
                pairMask |= 1u << (__builtin_ctz(s) & ~1);
            for (; pairMask; pairMask &= pairMask - 1)
            {
                const int step0 = __builtin_ctz(pairMask);
                const int row = step0 / 16, col = step0 % 16;
                const int count = std::min(16, int(shown.steps) - row * 16);
                const int numberTop = ribbonTop(row * 16);
                const int top = numberTop + 14;
                const int bottom = ribbonBottom(row);
                const int plotEnd = ribbonPitchTop(row);
                drawClockRulerPair(r, row, col, count, top, plotEnd, focus);
                for (int i = step0; i < std::min(step0 + 2, int(shown.steps)); ++i)
                {
                    if ((stepMask & (1u << i)) == 0) continue;
                    const int c = i % 16;
                    const auto key = stepKey(c);
                    const bool hit = focus == i;
                    char number[4] = { char('0' + (i + 1) / 10), char('0' + (i + 1) % 10), '\0', '\0' };
                    r.key(key.x, numberTop, key.w, 14, hit ? slink::keys::Face::lit : slink::keys::Face::step);
                    r.text(key.x + (key.w - Raster::measure(number, rave::small)) / 2, numberTop, number, hit ? paper : muted);
                    r.key(key.x, plotEnd, key.w, bottom - plotEnd + 1, hit ? slink::keys::Face::noteFocus : slink::keys::Face::note);
                    const int noteY = plotEnd + (bottom - plotEnd + 1) / 2 - (thorn::pitch.h + 1) / 2;
                    const int clipEnd = (rows == 2 && row == 0) ? (bottom + 1) : tabTop;
                    const int clipRows = noteY + thorn::pitch.h > clipEnd ? (clipEnd - noteY) : -1;
                    if (row == rows - 1 && noteY + thorn::pitch.h > bottom + 1)
                        r.box(key.x, bottom + 1, key.w, std::min(tabTop, noteY + thorn::pitch.h) - (bottom + 1), bg);
                    ThornPage::pitchLabel(r, shown.pitch[i], key.x + (key.w - thorn::pitch.w) / 2, noteY, clipRows);
                }
            }
            return;
        }

        const auto bounds = std::minmax_element(shown.pitch, shown.pitch + shown.steps);
        const int low = *bounds.first, range = std::max(128, int(*bounds.second) - low);
        const bool mode303 = value(glide) >= .5f;
        constexpr double previewSeconds = .06;
        const double glideSpeed = mode303 ? previewSeconds / slideSeconds(value(slideTime)) : 0;
        for (uint32_t s = stepMask; s; s &= s - 1)
        {
            const int i = __builtin_ctz(s);
            const int row = i / 16, col = i % 16;
            const int numberTop = ribbonTop(row * 16);
            const int top = numberTop + 14;
            const int bottom = ribbonBottom(row);
            const int plotEnd = ribbonPitchTop(row);
            const int pad = rows == 1 ? 7 : 4;
            auto pitchY = [&](int idx) { return plotEnd - pad - (shown.pitch[idx] - low) * (plotEnd - top - 2 * pad) / range; };
            const int x = stepX(col), w = stepX(col + 1) - x, y = pitchY(i);
            const bool hit = focus == i, gated = (shown.gates >> i) & 1u;

            // Column background + horizontal rules + left vertical border.
            r.box(x, top, w, plotEnd - top, hit ? 0xff302c62 : cell);
            for (int line = 0; line < 4; ++line)
                r.box(x, top + 3 + line * (plotEnd - top - 6) / 3, w, 1, grid);
            r.box(x, top, 1, plotEnd - top, col % 4 ? grid : 0xff655975);

            // Incoming slide from previous column (j = 6..12 lands at x + 0 .. x + 6).
            if (col > 0 && ((shown.slides >> (i - 1)) & 1u))
                drawSlideSpan(r, i - 1, x, pitchY(i - 1), y, 6, 12, true, mode303, glideSpeed);

            if (hit) r.box(x, top, w, 2, thorn::selectionEdge);
            const bool sliding = (shown.slides >> i) & 1u;
            if (sliding && col < 15 && i + 1 < shown.steps)
                drawSlideSpan(r, i, x + w, y, pitchY(i + 1), 0, 5, true, mode303, glideSpeed);
            else if (sliding)
                slideMark(r, x + w - 16, plotEnd - 4, muted);

            if (gated) r.box(x + 5, y - 1, w - 10, 4, hit ? paper : steel);
            else r.frame(x + 5, y - 2, w - 10, 4, muted);
            if ((shown.accents >> i) & 1u) accentMark(r, x + w / 2 - 4, top + 3, ice);
            r.box(x + 3, plotEnd - 3, w - 6, 2, 0xff292745);
            if (gated)
            {
                const int length = int(std::lround((w - 6) * (sliding ? 1.f : value(gate))));
                r.box(x + 3, plotEnd - 3, length, 2, sliding ? 0xffbf9af7 : ice);
            }

            char number[4] = { char('0' + (i + 1) / 10), char('0' + (i + 1) % 10), '\0', '\0' };
            const auto key = stepKey(col);
            r.key(key.x, numberTop, key.w, 14, hit ? slink::keys::Face::lit : slink::keys::Face::step);
            r.text(x + (w - Raster::measure(number, rave::small)) / 2, numberTop, number, hit ? paper : muted);
            r.key(key.x, plotEnd, key.w, bottom - plotEnd + 1, hit ? slink::keys::Face::noteFocus : slink::keys::Face::note);
            const int noteY = plotEnd + (rows == 1 ? 0 : -3);
            const int clipEnd = (rows == 2 && row == 0) ? (bottom + 1) : tabTop;
            const int clipRows = noteY + thorn::pitch.h > clipEnd ? (clipEnd - noteY) : -1;
            if (row == rows - 1 && noteY + thorn::pitch.h > bottom + 1)
                r.box(x, bottom + 1, w, std::min(tabTop, noteY + thorn::pitch.h) - (bottom + 1), bg);
            ThornPage::pitchLabel(r, shown.pitch[i], x + (w - thorn::pitch.w) / 2, noteY, clipRows);
        }
    }

    void drawPattern(const Raster& r) const
    {
        const int ry = ribbonY(), gTop = gridTopY();
        r.box(0, top(), 780, ry - top(), bg);
        const int rc = ribbonControls();
        r.box(0, ry, gridLeft, ribbonHeight, bg);
        for (int i = 0; i < rc - 1; ++i)
        {
            const auto a = ribbonCard(i), b = ribbonCard(i + 1);
            r.box(a.x + a.w, ry, b.x - (a.x + a.w), ribbonHeight, bg);
        }
        if (rc > 0)
        {
            const auto lastCard = ribbonCard(rc - 1);
            r.box(lastCard.x + lastCard.w, ry, 780 - (lastCard.x + lastCard.w), ribbonHeight, bg);
        }
        r.box(0, ry + ribbonHeight, 780, gTop - (ry + ribbonHeight), bg);
        drawRibbonControls(r);
        if (shown.steps <= 0)
        {
            r.box(0, gTop, 780, tabTop - gTop, bg);
            return;
        }
        r.box(0, gTop, gridLeft, tabTop - gTop, bg);
        r.box(gridLeft + gridWidth, gTop, 780 - (gridLeft + gridWidth), tabTop - gTop, bg);
        const int rows = shown.steps > 16 ? 2 : 1;
        const int lastBottom = ribbonBottom(rows - 1);
        if (lastBottom + 1 < tabTop)
            r.box(gridLeft, lastBottom + 1, gridWidth, tabTop - (lastBottom + 1), bg);
        const auto bounds = std::minmax_element(shown.pitch, shown.pitch + shown.steps);
        const int low = *bounds.first, range = std::max(128, int(*bounds.second)-low);
        const bool showSlide = bank == slidePage, mode303 = value(glide) >= .5f;
        constexpr double previewSeconds = .06;
        const double glideSpeed = showSlide && mode303 ? previewSeconds/slideSeconds(value(slideTime)) : 0;
        for (int row = 0; row < rows; ++row)
        {
            const int numberTop = ribbonTop(row*16);
            const int top = numberTop+14;
            const int bottom = ribbonBottom(row);
            const int plotEnd = ribbonPitchTop(row);
            const int rowCount = std::min(16, int(shown.steps) - row * 16);
            const int focus = finger >= 0 ? finger : thorn.focusStep(shown);
            // Clear only the 2px gutters between step keys and any unused trailing columns in this row.
            for (int col = 1; col < rowCount; ++col)
            {
                const int gx = stepX(col) - 1;
                r.box(gx, numberTop, 2, 14, bg);
                r.box(gx, plotEnd, 2, bottom - plotEnd + 1, bg);
                if (bank == clockPage)
                    r.box(gx, top + 1, 2, plotEnd - top - 2, bg);
            }
            if (rowCount < 16)
            {
                const int tailX = stepX(rowCount) - 1;
                const int tailW = gridLeft + gridWidth - tailX;
                r.box(tailX, numberTop, tailW, 14, bg);
                r.box(tailX, plotEnd, tailW, bottom - plotEnd + 1, bg);
                if (bank == clockPage)
                    r.box(tailX, top + 1, tailW, plotEnd - top - 2, bg);
            }
            if (bank == clockPage)
            {
                r.box(gridLeft, top, gridWidth, 1, bg);
                r.box(gridLeft, plotEnd - 1, gridWidth, 1, bg);
                drawClockRuler(r,row,top,plotEnd,focus);
            }
            else
            {
                if (focus >= row*16 && focus < (row+1)*16)
                {
                    const int fcol = focus % 16;
                    const int fx0 = stepX(fcol), fx1 = stepX(fcol + 1);
                    if (fx0 > gridLeft) r.box(gridLeft, top, fx0 - gridLeft, plotEnd - top, cell);
                    r.box(fx0, top, fx1 - fx0, plotEnd - top, 0xff302c62);
                    if (fx1 < gridLeft + gridWidth) r.box(fx1, top, gridLeft + gridWidth - fx1, plotEnd - top, cell);
                }
                else
                    r.box(gridLeft,top,gridWidth,plotEnd-top,cell);
                for (int line=0; line<4; ++line)
                    r.box(gridLeft, top+3+line*(plotEnd-top-6)/3, gridWidth, 1, grid);
                for (int col=0; col<16; ++col)
                    r.box(stepX(col), top, 1, plotEnd-top, col%4 ? grid : 0xff655975);
            }
            const int pad=rows==1 ? 7 : bank==slidePage ? 4 : 2;
            auto pitchY = [&](int i) { return plotEnd-pad-(shown.pitch[i]-low)*(plotEnd-top-2*pad)/range; };
            for (int i=row*16; i<std::min((row+1)*16, int(shown.steps)); ++i)
            {
                const int col = i%16, x = stepX(col), w = stepX(col+1)-x, y = pitchY(i);
                char number[4] = { char('0' + (i + 1) / 10), char('0' + (i + 1) % 10), '\0', '\0' };
                const auto key = stepKey(col);
                r.key(key.x,numberTop,key.w,14,focus==i ? slink::keys::Face::lit : slink::keys::Face::step);
                const auto label = bank==clockPage ? key : Card{x,w};
                r.text(label.x+(label.w-Raster::measure(number,rave::small))/2,numberTop,number,focus==i?paper:muted);
                const bool hit = focus == i, gated = (shown.gates >> i) & 1u;
                if (bank != clockPage)
                {
                    if (hit) r.box(x, top, w, 2, thorn::selectionEdge);
                    const bool sliding = (shown.slides >> i) & 1u;
                    if (sliding && col < 15 && i+1 < shown.steps)
                    {
                        const int target = pitchY(i+1), startPitch = shown.pitch[i], endPitch = shown.pitch[i+1];
                        double previous = y;
                        for (int j=0; j<=12; ++j)
                        {
                            const double t = j/12.0;
                            double amount = t*t*(3-2*t);
                            if (showSlide && mode303)
                                amount = -std::expm1(-t*glideSpeed);
                            else if (showSlide && endPitch != startPitch)
                            {
                                const auto ticks = int64_t(t*previewSeconds*moduleTickRate);
                                amount = double(Tb3po::slideAfter(startPitch,endPitch,ticks)-startPitch)/(endPitch-startPitch);
                            }
                            const double next = y+(target-y)*amount;
                            r.trace(x+w-6+j,previous,next,showSlide ? ice : muted);
                            previous = next;
                        }
                    }
                    else if (sliding) slideMark(r, x+w-16, plotEnd-4, muted);
                    if (gated) r.box(x+5,y-1,w-10,4,hit ? paper : steel);
                    else r.frame(x+5,y-2,w-10,4,muted);
                    if ((shown.accents >> i) & 1u) accentMark(r,x+w/2-4,top+3,ice);
                    if (showSlide)
                    {
                        r.box(x+3,plotEnd-3,w-6,2,0xff292745);
                        if (gated)
                        {
                            const int length = int(std::lround((w-6)*(sliding ? 1.f : value(gate))));
                            r.box(x+3,plotEnd-3,length,2,sliding ? 0xffbf9af7 : ice);
                        }
                    }
                }
                r.key(key.x,plotEnd,key.w,bottom-plotEnd+1,hit ? slink::keys::Face::noteFocus : slink::keys::Face::note);
                const int noteY = bank==clockPage ? plotEnd+(bottom-plotEnd+1)/2-(thorn::pitch.h+1)/2
                                                  : plotEnd+(rows==1?0:-3);
                ThornPage::pitchLabel(r,shown.pitch[i],label.x+(label.w-thorn::pitch.w)/2,noteY);

            }
        }
    }

    static int stepX(int col, int columns=16) { return gridLeft + col*gridWidth/columns; }
    int performColumns() const { return std::clamp(int(shown.steps),1,16); }

    struct FilterResponse
    {
        const int kind;
        const double nominal;
        const float feedback;
        const double spreadRatio, invSpreadRatio;
        double minHz, span, reference, invReference, floorGain, ceilingGain, safeFloorDenom;

        static double fastLog2(double x)
        {
#if defined(TBMPC_SP16) && defined(__arm__)
            uint64_t bits;
            std::memcpy(&bits, &x, sizeof(bits));
            int exp = int((bits >> 52) & 0x7ffu) - 1023;
            bits = (bits & 0x000fffffffffffffULL) | 0x3ff0000000000000ULL;
            double m;
            std::memcpy(&m, &bits, sizeof(m));
            if (m >= 1.4142135623730951)
            {
                m *= 0.5;
                ++exp;
            }
            const double s = (m - 1.0) / (m + 1.0);
            const double z = s * s;
            const double poly = 1.0 + z * (1.0 / 3.0 + z * (1.0 / 5.0 + z * (1.0 / 7.0
                              + z * (1.0 / 9.0 + z * (1.0 / 11.0 + z * (1.0 / 13.0 + z * (1.0 / 15.0)))))));
            return double(exp) + (2.0 * s * poly) * 1.44269504088896340736;
#else
            return std::log2(x);
#endif
        }

        static double fastLog10(double x)
        {
#if defined(TBMPC_SP16) && defined(__arm__)
            return fastLog2(x) * 0.30102999566398119521;
#else
            return std::log10(x);
#endif
        }

        FilterResponse(float cutoff, const TextContext& context)
            : kind(int(context.filter)), nominal(nominalHz(kind,cutoff)),
              feedback(feedbackOf(kind,context.resonance)),
              spreadRatio(kind == filterTwinPeak ? std::exp2(double(context.spread)) : 1.0),
              invSpreadRatio(1.0 / spreadRatio)
        {
            constexpr int lowerOctaves[] = {4, 2, 2};
            constexpr int upperOctaves[] = {2, 5, 3};
            constexpr double floorFactor = 0.0002511886431509580111085;   // 10^-3.6
            constexpr double ceilingFactor = 3981.07170553497250770252;   // 10^+3.6
            minHz = std::ldexp(nominalHz(kind,0),-lowerOctaves[kind]);
            span = cutoffOctaves + lowerOctaves[kind] + upperOctaves[kind];
            reference = filterGain2AtRatio(kind,feedback,spreadRatio,kind == filterTwinPeak ? std::sqrt(spreadRatio) : 1e-3);
            invReference = 1.0 / reference;
            floorGain = reference * floorFactor;
            ceilingGain = reference * ceilingFactor;
            safeFloorDenom = (1.0 / floorGain) * 1.000001;
        }
        double y(double relativeHz, int top, int bottom) const
        {
            double gain;
            if (kind == filter303)
            {
                const double w2 = relativeHz * relativeHz;
                const double re = w2 * w2 - 15.0 * w2 + 1.0 + feedback;
                const double im = relativeHz * (10.0 - 7.0 * w2);
                const double denom = re * re + im * im;
                if (denom > safeFloorDenom) return bottom;
                gain = double(float(1.0 / denom));
            }
            else if (kind == filter18dB)
            {
                const double w2 = relativeHz * relativeHz;
                const double re = 1.0 - 3.0 * w2 + feedback;
                const double im = relativeHz * (3.0 - w2);
                const double denom = re * re + im * im;
                if (denom > safeFloorDenom) return bottom;
                gain = double(float(1.0 / denom));
            }
            else
            {
                const double u = relativeHz * invSpreadRatio;
                const double u2 = u * u, om1 = 1.0 - u2;
                const double r1 = om1 * om1 - 4.0 * u2 + feedback, i1 = 4.0 * u * om1;
                const double w2 = relativeHz * relativeHz, om2 = 1.0 - w2;
                const double r2 = om2 * om2 - 4.0 * w2 + feedback, i2 = 4.0 * relativeHz * om2;
                const double dr = r2 - r1, di = i2 - i1;
                gain = double(float((dr * dr + di * di) / ((r1 * r1 + i1 * i1) * (r2 * r2 + i2 * i2))));
            }
            if (gain <= floorGain) return bottom;
            if (gain >= ceilingGain) return top;
            const double db = std::clamp(10.0 * fastLog10(gain * invReference), -36.0, 36.0);
            return top + (36.0 - db) * (bottom - top) / 72.0;
        }
    };

    static constexpr Ink performPadBackground = 0xff110e1e;

    std::pair<int,int> padPosition(int pad, ActionButton bounds) const
    {
        return {
            bounds.x+int(std::lround(value(performAxes[pad][0])*(bounds.w-1))),
            bounds.y+bounds.h-1-int(std::lround(value(performAxes[pad][1])*(bounds.h-1)))
        };
    }

    static int envelopeRadius(unsigned level)
    {
        // Quarter-pixel radius from 5 to 28 px.
        constexpr unsigned peak = 63*envelopeResolution;
        return 20 + int((level*92+peak/2)/peak);
    }
    static int envelopeHalo(unsigned level) { return (envelopeRadius(level)+31)/4; }

    static ActionButton glowArea(ActionButton pad, int cx, int cy, int halo)
    {
        const int x = std::max(pad.x,cx-halo), y = std::max(pad.y,cy-halo);
        return {x,y,std::min(pad.x+pad.w,cx+halo+1)-x,std::min(pad.y+pad.h,cy+halo+1)-y};
    }

    static void drawEnvelopeGlow(const Raster& r, ActionButton area, int cx, int cy, unsigned level)
    {
        const int radius = envelopeRadius(level);
        const int edge = radius*radius, inner = (radius-4)*(radius-4), rim = (radius+4)*(radius+4);
        const int outer = (radius+28)*(radius+28);
        const int strength = 5 + int(level/(7*envelopeResolution));
        const int fill = 2 + int(level/(20*envelopeResolution));
        static constexpr std::array<Ink,16> ring = [] {
            std::array<Ink,16> t{};
            for (unsigned a=0; a<16; ++a) t[a] = Raster::composite(performPadBackground,0xffcfa7ff,a);
            return t;
        }();
        static constexpr std::array<Ink,16> halo = [] {
            std::array<Ink,16> t{};
            for (unsigned a=0; a<16; ++a) t[a] = Raster::composite(performPadBackground,0xffa46ee1,a);
            return t;
        }();

        // Every pixel at the same squared radius shares its blended colour.
        // Precompute exact ceil(2^32 / D) reciprocals to eliminate ~1,200 divisions per frame.
        const uint32_t invEdge = (0xffffffffu / uint32_t(edge)) + 1u;
        const uint32_t invRing = (0xffffffffu / uint32_t(12 * radius)) + 1u;
        const uint32_t invHalo = (0xffffffffu / uint32_t(outer - rim)) + 1u;
        const int halfStrength = strength / 2;

        std::array<Ink,35*35> profile;
        const int size = (outer+15)/16;
        const int innerStart = std::min(size, (inner + 15) / 16);
        const int rimEnd = std::min(size, rim / 16 + 1);
        for (int d=0; d<innerStart; ++d)
        {
            const uint32_t num = uint32_t(fill * (edge - 16 * d));
            profile[d] = halo[uint32_t((uint64_t(num) * invEdge) >> 32)];
        }
        for (int d=innerStart; d<rimEnd; ++d)
        {
            const uint32_t num = uint32_t(strength * std::abs(16 * d - edge));
            profile[d] = ring[strength - int((uint64_t(num) * invRing) >> 32)];
        }
        for (int d=rimEnd; d<size; ++d)
        {
            const uint32_t num = uint32_t(halfStrength * (outer - 16 * d));
            profile[d] = halo[uint32_t((uint64_t(num) * invHalo) >> 32)];
        }
        for (int y=area.y; y<area.y+area.h; ++y)
        {
            const int dy = (y-cy)*(y-cy);
            auto* pixels = r.px + y*r.w;
            for (int x=area.x; x<area.x+area.w; ++x)
            {
                const int d = (x-cx)*(x-cx) + dy;
                pixels[x] = d<size ? profile[d] : performPadBackground;
            }
        }
        constexpr Ink crosshair = 0xffc4a5e1;
        r.blend(cx,cy,crosshair,5);
        for (int d : {-2,-1,1,2})
        {
            const unsigned opacity = std::abs(d)==1 ? 4 : 2;
            if (area.contains(cx+d,cy)) r.blend(cx+d,cy,crosshair,opacity);
            if (area.contains(cx,cy+d)) r.blend(cx,cy+d,crosshair,opacity);
        }
    }

    void drawPerformPad(const Raster& r, int pad, unsigned envelopeLevel=0, bool layoutChanged=true)
    {
        const TextContext context {value(resonance),value(filter),value(peakSpread)};
        const auto bounds = performPad(pad);
        const bool held = gesture == Gesture::performXY && performLane == pad;
        const Ink hue = pad ? 0xffcea6ef : ice;
        const int plateY = top() + 3, plateH = performScoreTop - top() - 4;
        const bool fullPlate = layoutChanged || !performPadPainted[pad] || performPadHeld[pad] != held;
        if (fullPlate)
        {
            r.plate(padLeft(pad),plateY,padWidth(pad),plateH,0xff21192f,0xff100d1a,
                    held ? hue : 0xff706580,pad ? Raster::Join::left : Raster::Join::right,
                    true, bounds.x, bounds.y, bounds.w, bounds.h);
            performPadHeld[pad] = held;
            performPadPainted[pad] = true;
        }
        for (int axis=0; axis<2; ++axis)
        {
            const uint32_t id = performAxes[pad][axis];
            const auto& param = paramTable[paramIndex(id)];
            const int left = bounds.x + axis*bounds.w/2;
            const int rEnd = left + bounds.w/2 - 5;
            char readout[32];
            formatParam(param,value(id),readout,sizeof(readout),context);
            const int rx = rEnd - Raster::measure(readout,rave::small);
            if (fullPlate)
            {
                r.text(left+2,top()+5,param.name,muted);
                r.label(rx,top()+5,rEnd,readout,paper,rave::small);
            }
            else
            {
                const int clearX = std::min(int(performReadoutX[pad][axis]), rx);
                r.plateSlice(clearX, plateY, rEnd - clearX, plateH, 2, bounds.y - plateY, 0xff21192f, 0xff100d1a);
                r.label(rx,top()+5,rEnd,readout,paper,rave::small);
            }
            performReadoutX[pad][axis] = int16_t(rx);
        }
        const int right = bounds.x+bounds.w-1, bottom = bounds.y+bounds.h-1;
        const auto [cx,cy] = padPosition(pad,bounds);
        if (pad)
        {
            const auto glow = glowArea(bounds,cx,cy,envelopeHalo(envelopeLevel));
            if (glow.y > bounds.y)
                r.box(bounds.x, bounds.y, bounds.w, glow.y - bounds.y, performPadBackground);
            if (glow.x > bounds.x)
                r.box(bounds.x, glow.y, glow.x - bounds.x, glow.h, performPadBackground);
            const int glowRight = glow.x + glow.w;
            if (glowRight < bounds.x + bounds.w)
                r.box(glowRight, glow.y, bounds.x + bounds.w - glowRight, glow.h, performPadBackground);
            const int glowBottom = glow.y + glow.h;
            if (glowBottom < bounds.y + bounds.h)
                r.box(bounds.x, glowBottom, bounds.w, bounds.y + bounds.h - glowBottom, performPadBackground);
            drawEnvelopeGlow(r,glow,cx,cy,envelopeLevel);
            return;
        }

        // Precompute the response trace + exact per-band column bitsets (288 B), then fuse in 16-row L1D bands.
        const FilterResponse response(value(cutoff),context);
        const double ratio = std::exp2(response.span/(bounds.w-1));
        double hz = response.minHz/response.nominal;
        constexpr int maxPadW = 384;
        constexpr int maxPadWords = (maxPadW + 31) / 32;
        constexpr int maxPadBands = 12;
        int16_t traceBuf[maxPadW];
        uint32_t bandBits[maxPadBands][maxPadWords];
        const int padW = bounds.w;
        const int numWords = (padW + 31) >> 5;
        const int numBands = (bounds.h + 15) >> 4;
        std::memset(bandBits, 0, sizeof(bandBits[0]) * size_t(numBands));
        const int firstTrace = Raster::traceCoordinate(response.y(hz, bounds.y + 4, bottom - 4));
        int prevT = firstTrace;
        for (int col = 0; col < padW; ++col, hz *= ratio)
        {
            const int curT = Raster::traceCoordinate(response.y(hz, bounds.y + 4, bottom - 4));
            traceBuf[col] = int16_t(curT);
            const int cFirst = (std::min(prevT, curT) - 6) >> 4;
            const int cLast = (std::max(prevT, curT) + 6) >> 4;
            const int b0 = std::clamp((cFirst - bounds.y) >> 4, 0, numBands - 1);
            const int b1 = std::clamp((cLast - bounds.y) >> 4, 0, numBands - 1);
            const uint32_t bit = 1u << (col & 31);
            const int wIdx = col >> 5;
            for (int b = b0; b <= b1; ++b) bandBits[b][wIdx] |= bit;
            prevT = curT;
        }

        const int columns = performColumns();
        int16_t vCols[16];
        Ink vColInk[16];
        int vColCount = 0;
        for (int col=1; col<columns && vColCount<16; ++col)
        {
            const int x = stepX(col,columns);
            if (x>right) break;
            vCols[vColCount] = int16_t(x - bounds.x);
            vColInk[vColCount] = col%4 ? 0xff191525 : 0xff211a30;
            ++vColCount;
        }
        const int hRow1 = bounds.y + bounds.h/4;
        const int hRow2 = bounds.y + 2*bounds.h/4;
        const int hRow3 = bounds.y + 3*bounds.h/4;
        const int cxRel = cx - bounds.x;
        const int tipX = std::clamp(cx,bounds.x+5,right-5), tipY = std::clamp(cy,bounds.y+5,bottom-5);
        for (int b = 0; b < numBands; ++b)
        {
            const int bandTop = bounds.y + (b << 4);
            const int bandBot = std::min(bottom, bandTop + 15);
            const int clipMin = b == 0 ? -1000 : bandTop;
            const int clipMax = b == numBands - 1 ? 1000 : bandBot;
            for (int y = bandTop; y <= bandBot; ++y)
            {
                Ink* __restrict dst = r.px + y * r.w + bounds.x;
                Ink rowInk = performPadBackground;
                if (y == cy) rowInk = 0xff31273e;
                else if (y == hRow2) rowInk = 0xff211a30;
                else if (y == hRow1 || y == hRow3) rowInk = 0xff191525;
                Raster::fillSpan(dst, padW, rowInk);
                if (y != cy)
                {
                    if (y != hRow1 && y != hRow2 && y != hRow3)
                        for (int m=0; m<vColCount; ++m)
                            dst[vCols[m]] = vColInk[m];
                    dst[cxRel] = 0xff31273e;
                }
            }
            Raster::tracePerformBand(r, bounds.x, numWords, firstTrace, traceBuf, bandBits[b],
                                     clipMin, clipMax);
            if (tipY + 4 >= bandTop && tipY - 4 <= bandBot)
            {
                const int r0 = std::max(-4, bandTop - tipY);
                const int r1 = std::min(4, bandBot - tipY);
                for (int row = r0; row <= r1; ++row)
                {
                    const int half = 4 - std::abs(row);
                    Ink* dst = r.px + (tipY + row) * r.w + tipX;
                    dst[-half] = hue;
                    dst[half] = hue;
                    if (half > 0) Raster::fillSpan(dst - half + 1, 2 * half - 1, held ? hue : cell);
                }
                if (tipY >= bandTop && tipY <= bandBot)
                    r.px[tipY * r.w + tipX] = paper;
            }
        }
    }

    ActionButton performCell(int step) const
    {
        const int row = step/16, col = step%16;
        const int columns = performColumns();
        const int x = stepX(col,columns), top = performRowBoundary(row);
        const int gutter = shown.steps > 16 ? 1 : 2;
        return {x,top,stepX(col+1,columns)-x,performRowBoundary(row+1)-top-gutter};
    }

    void drawPerformCell(const Raster& r, int step, int selected) const
    {
        const auto [x,top,w,h] = performCell(step);
        const bool compact = shown.steps > 16;
        const bool focus = step == selected;
        const uint32_t bit = 1u << step;
        r.box(x,top,1,h,step%4 ? grid : 0xff655975);
        if (focus && !performPitchEdit)
        {
            r.box(x+1,top,w-2,h,0xff302c62);
            r.box(x+w-1,top,1,h,0xff110e1e);
        }
        else
            r.box(x+1,top,w-1,h,0xff110e1e);

        // The step labels end at y+10. Leave one blank pixel before the marks.
        constexpr int marksTop = 12;
        const int pitchTop = top+marksTop, pitchBottom = top+h-4;
        constexpr int lowPitch = -24*128, highPitch = 36*128; // C0 to C5
        const int pitch = std::clamp(int(shown.pitch[step]),lowPitch,highPitch);
        const int y = pitchBottom - ((pitch-lowPitch)*(pitchBottom-pitchTop) + (highPitch-lowPitch)/2)
            / (highPitch-lowPitch);
        constexpr int lineLeft = 19;
        if (shown.gates&bit) r.box(x+lineLeft,y,w-lineLeft-5,compact ? 1 : 2,focus ? 0xff788dc7 : 0xff52658c);
        else
            for (int i=lineLeft; i<w-5; i+=5) r.box(x+i,y,2,1,0xff5a536b);

        char pitchText[16];
        formatStepNote(shown.pitch[step],pitchText,sizeof(pitchText));
        r.right(x+w-4,top-1,pitchText,0xff9388a6);
        const int number = step+1;
        const char numberText[] = {char('0'+number/10),char('0'+number%10),0};
        r.text(x+4,top-1,numberText,focus ? paper : muted);
        const int indicatorTop = pitchTop + (compact ? 1 : 2);
        if (shown.accents&bit) r.box(x+5,indicatorTop+1,2,2,ice);
        if (shown.slides&bit)
            for (int i=0; i<4; ++i) r.box(x+12+i,indicatorTop+3-i,1,1,ice);
        if (focus && performPitchEdit)
        {
            r.frame(x+1,top,w-2,h,0xff79a5ff);
            r.frame(x+2,top+1,w-4,h-2,0xff414c90);
        }
        if (shown.running && shown.current==step)
            r.box(x+3,top+h-2,w-6,compact ? 1 : 2,paper);
    }

    void drawPerformScore(const Raster& r) const
    {
        if (shown.steps <= 0)
        {
            r.box(gridLeft,performScoreTop,gridWidth,tabTop-performScoreTop,bg);
            return;
        }
        if (shown.steps <= 16)
        {
            const int cellBottom = performRowBoundary(1) - 2;
            r.box(gridLeft, cellBottom, gridWidth, tabTop - cellBottom, bg);
        }
        else
        {
            const int row1Top = performRowBoundary(1);
            const int row1End = performRowBoundary(2) - 1;
            r.box(gridLeft, row1Top - 1, gridWidth, 1, bg);
            r.box(gridLeft, row1End, gridWidth, tabTop - row1End, bg);
            if (shown.steps < 32)
            {
                const int usedX = stepX(shown.steps - 16);
                r.box(usedX, row1Top, gridLeft + gridWidth - usedX, row1End - row1Top, bg);
            }
        }
        const int selected = thorn.selectedStep(shown);
        for (int step=0; step<shown.steps; ++step)
            drawPerformCell(r,step,selected);
    }

    // One beat across each plot. Use the same detents and depth scales as the audio engine.
    void drawLfo(const Raster& r, int lane, bool fullLane)
    {
        const int x=padLeft(lane);
        const auto amount = value(lfoDepthParam(lane));
        const auto rate = value(lfoRateParam(lane));
        const auto shape = static_cast<LfoShape>(value(lfoShapeParam(lane)));
        const auto* detent = lfoDetent(rate);
        const double cycles = detent ? detent->cyclesPerBeat : rate;
        const Ink color = lane ? 0xffd1afff : steel;
        const int plateY = top() + 3, plateH = 141 + lift();
        const int left=plotStartX(lane), w=plotEndX(lane)-left;
        const int upper=lfoTop(), mid=(upper+lfoBottom)/2, amplitude=(lfoBottom-upper)/2-4;
        const int plotW = w + 1;
        char depth[40];
        fmt::writeFixed(depth, sizeof(depth), double(amount * (lane ? cutoffLfoOctaves : 12 * pitchLfoOctaves)),
                        2, false, lane ? " oct" : " st");
        char speed[40];
        formatParam(paramTable[paramIndex(lfoRateParam(lane))],rate,speed,sizeof(speed),{});
        const int speedEnd = std::min(SIXTEEN_SCREEN_DEFAULT_WIDTH, x + 154 + Raster::measure(speed, rave::small) + 1);
        const int depthEnd = std::min(x + 367, x + 275 + Raster::readingWidth(depth) + 1);
        if (fullLane)
        {
            r.plate(x,plateY,padWidth(lane),plateH,0xff20192d,0xff0d0c15,0xff706580,
                    lane ? Raster::Join::left : Raster::Join::right,
                    true, left, upper, plotW, lfoBottom - upper + 1);
            ThornPage::plotTitle(r,3+lane,x+12,top()+7);
        }
        else
        {
            // Restore only the plate gradient boxes directly behind the rate and depth readouts.
            const int sEnd = std::max(int(lfoSpeedEnd[lane]), speedEnd);
            const int dEnd = std::max(int(lfoDepthEnd[lane]), depthEnd);
            r.plateSlice(x + 154, plateY, sEnd - (x + 154), plateH, 11, 11 + rave::small.height, 0xff20192d, 0xff0d0c15);
            r.plateSlice(x + 275, plateY, dEnd - (x + 275), plateH, 8, 8 + rave::normal.height, 0xff20192d, 0xff0d0c15);
        }
        lfoSpeedEnd[lane] = int16_t(speedEnd);
        lfoDepthEnd[lane] = int16_t(depthEnd);
        r.text(x+154,top()+14,speed,muted);
        r.reading(x+275, top()+11, x+367, depth, paper);

        // Precompute waveform trace + exact per-band column bitsets, then fuse in 16-row L1D bands.
        constexpr int maxLfoW = 384;
        constexpr int maxLfoWords = (maxLfoW + 31) / 32;
        constexpr int maxLfoBands = 12;
        int16_t traceBuf[maxLfoW + 1];
        uint32_t bandBits[maxLfoBands][maxLfoWords];
        const int numWords = (plotW + 31) >> 5;
        const int numBands = ((lfoBottom - upper + 1) + 15) >> 4;
        std::memset(bandBits, 0, sizeof(bandBits[0]) * size_t(numBands));
        const float ampAmt = amplitude * amount;
        const int firstTrace = Raster::traceCoordinate(mid - ampAmt * ToneLfo::waveValue(0.0, shape));
        traceBuf[0] = int16_t(firstTrace);
        int prevT = firstTrace;
        const double invW = 1.0 / double(w);
        for (int j = 0; j <= w; ++j)
        {
            const int curT = Raster::traceCoordinate(mid - ampAmt * ToneLfo::waveValue(cycles * j * invW, shape));
            traceBuf[j + 1] = int16_t(curT);
            const int cFirst = (std::min(prevT, curT) - 12) >> 4;
            const int cLast = (std::max(prevT, curT) + 44) >> 4;
            const int b0 = std::clamp((cFirst - upper) >> 4, 0, numBands - 1);
            const int b1 = std::clamp((cLast - upper) >> 4, 0, numBands - 1);
            const uint32_t bit = 1u << (j & 31);
            const int wIdx = j >> 5;
            for (int b = b0; b <= b1; ++b) bandBits[b][wIdx] |= bit;
            prevT = curT;
        }
        const int vGrid[5] = { 0, w/4, 2*w/4, 3*w/4, w };
        for (int b = 0; b < numBands; ++b)
        {
            const int bandTop = upper + (b << 4);
            const int bandBot = std::min(lfoBottom, bandTop + 15);
            const int clipMin = b == 0 ? -1000 : bandTop;
            const int clipMax = b == numBands - 1 ? 1000 : bandBot;
            for (int y = bandTop; y <= bandBot; ++y)
            {
                Ink* __restrict dst = r.px + y * r.w + left;
                const Ink rowInk = (y == mid) ? grid : 0xff110e1e;
                Raster::fillSpan(dst, plotW, rowInk);
                if (y != mid)
                    for (int k = 0; k < 5; ++k) dst[vGrid[k]] = grid;
                else
                    dst[w] = grid;
            }
            Raster::traceLfoBand(r, left, numWords, traceBuf, bandBits[b], color, clipMin, clipMax);
            if (b == 0)
                r.right(left + w - 3, upper + 1, "1 beat", muted);
        }
        if (!fullLane) return;
        for (int i=0; i<int(LfoShape::count); ++i)
        {
            const auto cell = lfoShapeCell(lane,i);
            const auto wave = static_cast<LfoShape>(i);
            const bool selected = wave == shape;
            constexpr int width = 30;
            const int iconLeft = cell.x + (cell.w-width)/2;
            const int iconMid = cell.y+10;
            double last = iconMid - 5 * ToneLfo::waveValue(0.0, wave);
            for (int j=0; j<width; ++j)
            {
                const double y = iconMid - 5 * ToneLfo::waveValue(double(j)/width, wave);
                r.trace(iconLeft+j,last+1,y+1,selected ? 0xff5d53a4 : 0xff3c3156,16);
                r.trace(iconLeft+j,last,y,selected ? paper : steel,10);
                last = y;
            }
            if (selected)
                r.box(cell.x + (cell.w-14)/2,cell.y+19,14,1,ice);
        }
        r.box(x+236,223,1,15,grid);
        drawLfoLock(r,lfoLockCell(lane,0),"X",lfoLocks[lane].rate);
        drawLfoLock(r,lfoLockCell(lane,1),"Y",lfoLocks[lane].depth);
    }

    static void drawLfoLock(const Raster& r, ActionButton cell, const char* axis, bool locked)
    {
        const int x = cell.x + (cell.w-25)/2, y = cell.y+3;
        const Ink edge = locked ? paper : steel;
        const Ink shade = locked ? 0xff524789 : 0xff302641;

        // The raised shackle opens to the right. The underglow matches the selected waveform.
        const int openBy = locked ? 0 : 2;
        r.box(x+2,y+2,1,5,edge);
        r.box(x+3,y+1,1,1,edge);
        r.box(x+4,y,4,1,edge);
        r.box(x+8,y+1,1,1,edge);
        r.box(x+9,y+2,1,5-openBy,edge);
        r.plate(x,y+6,12,9,shade,0xff151023,edge);
        r.box(x+5,y+9,2,3,edge);
        r.text(x+17,y+2,axis,edge);
        if (locked)
            r.box(cell.x+(cell.w-19)/2,cell.y+19,19,1,ice);
    }

    int voiceGridTop() const { return 131-lift(); }
    int voiceGridHeight() const { return 113+lift(); }
    int voiceGridKind=-1;
    std::array<int16_t,5> voiceDbRow{};
    std::array<int16_t,14> voiceHzCol{};
    int voiceHzCount=0;

    double voiceDbY(double db) const
    {
        const int traceTop=plotTop()+4, traceBottom=plotBottom-4;
        return traceTop + (36-std::clamp(db,-36.,36.))*(traceBottom-traceTop)/72.;
    }
    static double voiceHzX(double hz, double minHz, double span)
    {
        return plotLeft+(plotRight-plotLeft)*FilterResponse::fastLog2(hz/minHz)/span;
    }

    // Paint the static plate, border, and axis labels once per layout or filter-kind change,
    // and cache the gridline coordinates so every drag frame renders only the interior row-by-row.
    void drawVoiceChrome(const Raster& r, int kind, double minHz, double span)
    {
        const int plotTop=this->plotTop(), voiceGridTop=this->voiceGridTop();
        const int w=plotRight-plotLeft, h=plotBottom-plotTop;
        r.plate(gridLeft,voiceGridTop,gridWidth,voiceGridHeight(),0xff241a32,0xff100c1a,0xff76678f,
                Raster::Join::none, true, plotLeft - 1, plotTop - 1, w + 3, h + 3);
        r.frame(plotLeft-1,plotTop-1,w+3,h+3,0xff514461);
        constexpr int dbTicks[5] = {36, 18, 0, -18, -36};
        static constexpr const char* dbLabels[5] = {"+36", "+18", "0 dB", "-18", "-36"};
        for (int idx=0; idx<5; ++idx)
        {
            const int y=int(std::lround(voiceDbY(dbTicks[idx])));
            voiceDbRow[idx] = int16_t(y);
            r.right(plotLeft-6,y-6,dbLabels[idx],muted);
        }
        static constexpr struct { int n; const char* text; } resTicks[3] = {{0,"0%"},{50,"50%"},{100,"100%"}};
        for (const auto& t : resTicks)
        {
            const int y=plotBottom-t.n*h/100;
            r.text(plotRight+6,std::clamp(y-6,plotTop-3,plotBottom-8),t.text,muted);
        }
        voiceHzCount = 0;
        static constexpr struct { int hz; const char* text; } hzTicks[14] = {
            {5,"5"},{10,"10"},{20,"20"},{50,"50"},{100,"100"},{200,"200"},{500,"500"},
            {1000,"1k"},{2000,"2k"},{5000,"5k"},{10000,"10k"},{20000,"20k"},{50000,"50k"},{100000,"100k"}
        };
        for (const auto& t : hzTicks)
        {
            const int x=int(std::lround(voiceHzX(t.hz,minHz,span)));
            if (x<plotLeft+8 || x>plotRight-8) continue;
            voiceHzCol[voiceHzCount++] = int16_t(x - plotLeft);
            r.text(x-Raster::measure(t.text,rave::small)/2,229,t.text,steel);
        }
        r.text(12,229,"Hz",steel);
        voiceGridKind = kind;
    }

    void drawVoice(const Raster& r, bool layoutChanged, uint64_t changes, bool cutoffMoved, bool resMoved)
    {
        const TextContext ctx {voiceRes, value(filter), value(peakSpread)};
        const FilterResponse response(voiceCutoff,ctx);
        const int kind = response.kind;
        const int plotTop=this->plotTop();
        const int w=plotRight-plotLeft, h=plotBottom-plotTop;
        const int traceTop=plotTop+4, traceBottom=plotBottom-4;
        const bool filterChanged = (changes & (uint64_t(1) << filter)) != 0;
        const bool spreadChanged = (changes & (uint64_t(1) << peakSpread)) != 0;
        const bool resChanged = resMoved || (changes & (uint64_t(1) << resonance)) != 0;
        const bool cutChanged = cutoffMoved || filterChanged || spreadChanged || resChanged
                              || (changes & (uint64_t(1) << cutoff)) != 0;
        char readout[48];
        for (int i=0; i<int(std::size(voiceControls)); ++i)
        {
            const auto id = voiceControls[i];
            if (!layoutChanged)
            {
                if (id == filter && !filterChanged) continue;
                if (id == peakSpread && !filterChanged && !spreadChanged) continue;
                if (id == cutoff && !cutChanged) continue;
                if (id == resonance && !resChanged) continue;
            }
            const auto [x,width] = ribbonCard(i);
            const bool enabled = id!=peakSpread || kind==filterTwinPeak;
            const auto& param = paramTable[paramIndex(id)];
            const float displayed = id==cutoff ? voiceCutoff : id==resonance ? voiceRes : value(id);
            formatParam(param,displayed,readout,sizeof(readout),ctx);
            const char* label = id==cutoff ? "X  Cutoff" : id==resonance ? "Y  Resonance" : param.name;
            const Ink ink = id==cutoff ? ice : id==resonance ? 0xffcfa7ff : muted;
            const int end = x+width-10;
            const int rx = end - Raster::readingWidth(readout);
            const int labelEnd = x + 10 + Raster::measure(label, rave::small) + 2;
            const auto face = enabled ? slink::keys::Face::control : slink::keys::Face::dormant;
            if (!layoutChanged && voiceCardPainted[i] && voiceCardEnabled[i] == enabled
                && rx >= labelEnd && int(voiceCardReadoutX[i]) >= labelEnd)
            {
                const int clearX = std::min(int(voiceCardReadoutX[i]), rx);
                r.keySlice(clearX, ribbonY(), end - clearX, ribbonHeight, 3, 3 + rave::normal.height, face);
                r.reading(rx, ribbonY() + 3, end, readout, enabled ? paper : inactive);
            }
            else
            {
                r.key(x,ribbonY(),width,ribbonHeight,face);
                r.text(x+10,ribbonY()+6,label,enabled ? ink : inactive);
                r.reading(rx,ribbonY()+3,end,readout,enabled ? paper : inactive);
                voiceCardPainted[i] = true;
                voiceCardEnabled[i] = enabled;
            }
            voiceCardReadoutX[i] = int16_t(rx);
        }

        if (layoutChanged || voiceGridKind != kind)
            drawVoiceChrome(r,kind,response.minHz,response.span);

        auto responseY = [&](double relativeHz) {
            return response.y(relativeHz,traceTop,traceBottom);
        };
        const double cutoffFrequency=cutoffHz(voiceCutoff,ctx);
        const double edgeX=std::clamp(voiceHzX(cutoffFrequency,response.minHz,response.span),double(plotLeft+3),double(plotRight-3));
        const double edgeY=responseY(cutoffFrequency/response.nominal);
        const double touchX=std::clamp(plotLeft+w*double(voiceCutoff),double(plotLeft+4),double(plotRight-4));
        const double touchY=plotBottom-h*double(voiceRes);
        const double railY=std::clamp(touchY,plotTop+.5,plotBottom-.5);
        const double reticleY=std::clamp(touchY,double(plotTop+5),double(plotBottom-5));

        constexpr int plotCols = plotRight - plotLeft + 1;
        constexpr int numWords = (plotCols + 31) / 32;
        constexpr int maxVoiceBands = 24;
        int16_t yTraceBuf[plotCols + 1];
        uint8_t fillTopBuf[plotCols];
        uint8_t fillEndBuf[plotCols];
        uint8_t floorSeg[plotCols];
        uint32_t bandBits[maxVoiceBands][numWords];
        const int numBands = ((plotBottom - plotTop + 1) + 7) >> 3;
        std::memset(bandBits, 0, sizeof(bandBits[0]) * size_t(numBands));
        int minFillTop = plotBottom;
        int fillColLo = plotCols, fillColHi = 0;

        double frequency=response.minHz/response.nominal;
        const double ratio=std::exp2(response.span/w);
        const double firstY = responseY(frequency);
        const int firstTrace = Raster::traceCoordinate(firstY);
        const bool firstAtFloor = (firstY == traceBottom);
        yTraceBuf[0] = int16_t(firstTrace);
        int prevT = firstTrace;
        bool prevFloor = firstAtFloor;
        for (int col=0; col<plotCols; ++col,frequency*=ratio)
        {
            const double y=responseY(frequency);
            const int iy=int(y);
            const int depth=plotBottom-iy;
            if (depth>6)
            {
                const int ft = iy + 3;
                const int fe = (col & 3) == 0 ? plotBottom : ft + depth / 2;
                fillTopBuf[col] = uint8_t(ft);
                fillEndBuf[col] = uint8_t(fe);
                if (ft < minFillTop) minFillTop = ft;
                if (col < fillColLo) fillColLo = col;
                fillColHi = col + 1;
            }
            else
            {
                fillTopBuf[col] = 255u;
                fillEndBuf[col] = 0u;
            }
            const int curT = Raster::traceCoordinate(y);
            const bool curFloor = (y == traceBottom);
            const bool isFloorSeg = curFloor && prevFloor;
            yTraceBuf[col + 1] = int16_t(curT);
            floorSeg[col] = isFloorSeg ? 1u : 0u;
            const int hw = isFloorSeg ? 8 : 26;
            const int cFirst = (std::min(prevT, curT) - hw) >> 4;
            const int cLast = (std::max(prevT, curT) + hw) >> 4;
            const int b0 = std::clamp((cFirst - plotTop) >> 3, 0, numBands - 1);
            const int b1 = std::clamp((cLast - plotTop) >> 3, 0, numBands - 1);
            const uint32_t bit = 1u << (col & 31);
            const int wIdx = col >> 5;
            for (int b = b0; b <= b1; ++b) bandBits[b][wIdx] |= bit;
            prevT = curT;
            prevFloor = curFloor;
        }
        const int fillAlignedLo = fillColLo < fillColHi ? (fillColLo & ~7) : 0;
        const int fillAlignedHi = fillColLo < fillColHi ? std::min(plotCols & ~7, (fillColHi + 7) & ~7) : 0;

        // 8-row L1D-resident horizontal bands (~22 KiB/band): fuse background, grid, touch rail,
        // under-curve fill, curve trace, dashed cutoff line, reticle, and cutoff marker per band.
        const int railCoord = Raster::traceCoordinate(railY);
        const int railUpper = railCoord - 5, railLower = railCoord + 5;
        const int railFirst = railUpper / 16, railLast = railLower / 16;
        const int railStartCol = (int(touchX) + 4) - plotLeft;
        const int lastHzTickRow = plotTop + 2 + ((plotBottom - 1 - (plotTop + 2)) & ~3) + 1;
        const int column = int(edgeX);
        const unsigned fraction = unsigned(std::lround((edgeX - column) * 15));
        const int dashStartY = int(edgeY) + 4;
        const int reticleMinY = (Raster::traceCoordinate(reticleY - 4.0) - 8) >> 4;
        const int reticleMaxY = (Raster::traceCoordinate(reticleY + 4.0) + 8) >> 4;
        const int markerMinY = (Raster::traceCoordinate(edgeY - 2.5) - 13) >> 4;
        const int markerMaxY = (Raster::traceCoordinate(edgeY + 2.5) + 13) >> 4;
#if defined(TBMPC_SP16) && defined(__ARM_NEON)
        static constexpr Ink fillPattern[4] = { 0xff38315c, 0xff232043, 0xff232043, 0xff232043 };
        const uint32x4_t vFill = vld1q_u32(fillPattern);
#endif
        for (int b = 0; b < numBands; ++b)
        {
            const int bandTop = plotTop + (b << 3);
            const int bandBot = std::min(plotBottom, bandTop + 7);
            const int clipMin = b == 0 ? -1000 : bandTop;
            const int clipMax = b == numBands - 1 ? 1000 : bandBot;

            for (int y = bandTop; y <= bandBot; ++y)
            {
                Ink rowBg = (y & 1) ? 0xff111020 : 0xff131123;
                if (y == voiceDbRow[2]) rowBg = 0xff584e77;
                else if (y == voiceDbRow[0] || y == voiceDbRow[1] || y == voiceDbRow[3] || y == voiceDbRow[4])
                    rowBg = 0xff2a243c;

                Ink* __restrict dst = r.px + y * r.w + plotLeft;
                const bool isTickRow = y >= plotTop + 2 && y <= lastHzTickRow && ((y - (plotTop + 2)) & 3) < 2;
                const bool isRailRow = y >= railFirst && y <= railLast;
                const bool hasFill = y >= minFillTop && y < plotBottom && fillColLo < fillColHi;

#if defined(TBMPC_SP16) && defined(__ARM_NEON)
                if (hasFill && !isRailRow)
                {
                    if (fillAlignedLo > 0) Raster::fillSpan(dst, fillAlignedLo, rowBg);
                    const uint32x4_t vRowBg = vdupq_n_u32(rowBg);
                    const uint8x8_t vY8 = vdup_n_u8(uint8_t(y));
                    int col = fillAlignedLo;
                    for (; col < fillAlignedHi; col += 8)
                    {
                        const uint8x8_t vTop = vld1_u8(fillTopBuf + col);
                        const uint8x8_t vEnd = vld1_u8(fillEndBuf + col);
                        const uint8x8_t m8 = vand_u8(vcge_u8(vY8, vTop), vclt_u8(vY8, vEnd));
                        const int16x8_t m16 = vmovl_s8(vreinterpret_s8_u8(m8));
                        const uint32x4_t mLo = vreinterpretq_u32_s32(vmovl_s16(vget_low_s16(m16)));
                        const uint32x4_t mHi = vreinterpretq_u32_s32(vmovl_s16(vget_high_s16(m16)));
                        vst1q_u32(dst + col, vbslq_u32(mLo, vFill, vRowBg));
                        vst1q_u32(dst + col + 4, vbslq_u32(mHi, vFill, vRowBg));
                    }
                    if (col < fillColHi)
                    {
                        for (; col < fillColHi; ++col)
                            dst[col] = (uint8_t(y) >= fillTopBuf[col] && uint8_t(y) < fillEndBuf[col])
                                     ? ((col & 3) == 0 ? 0xff38315c : 0xff232043) : rowBg;
                    }
                    if (col < plotCols) Raster::fillSpan(dst + col, plotCols - col, rowBg);
                    if (isTickRow)
                        for (int m=0; m<voiceHzCount; ++m)
                        {
                            const int hx = voiceHzCol[m];
                            if (!(uint8_t(y) >= fillTopBuf[hx] && uint8_t(y) < fillEndBuf[hx]))
                                dst[hx] = 0xff383052;
                        }
                    continue;
                }
                Raster::fillSpan(dst, plotCols, rowBg);
#else
                Raster::fillSpan(dst, plotCols, rowBg);
#endif
                if (isTickRow)
                    for (int m=0; m<voiceHzCount; ++m)
                        dst[voiceHzCol[m]] = 0xff383052;

                if (isRailRow)
                {
                    const int coverage = std::min(railLower, (y + 1) * 16) - std::max(railUpper, y * 16);
                    const unsigned alpha = (unsigned(coverage) * 15u + 8u) / 16u;
                    for (int c = railStartCol; c < plotCols; c += 4)
                    {
#if defined(TBMPC_SP16) && defined(__arm__)
                        asm ("" : "+r"(dst));
#endif
                        dst[c] = Raster::composite(dst[c], 0xff826ba9, alpha);
                    }
                }

                if (hasFill)
                {
#if defined(TBMPC_SP16) && defined(__ARM_NEON)
                    const uint8x8_t vY8 = vdup_n_u8(uint8_t(y));
                    int c = fillAlignedLo;
                    for (; c < fillAlignedHi; c += 8)
                    {
                        const uint8x8_t vTop = vld1_u8(fillTopBuf + c);
                        const uint8x8_t vEnd = vld1_u8(fillEndBuf + c);
                        const uint8x8_t m8 = vand_u8(vcge_u8(vY8, vTop), vclt_u8(vY8, vEnd));
                        const int16x8_t m16 = vmovl_s8(vreinterpret_s8_u8(m8));
                        const uint32x4_t mLo = vreinterpretq_u32_s32(vmovl_s16(vget_low_s16(m16)));
                        const uint32x4_t mHi = vreinterpretq_u32_s32(vmovl_s16(vget_high_s16(m16)));
                        vst1q_u32(dst + c, vbslq_u32(mLo, vFill, vld1q_u32(dst + c)));
                        vst1q_u32(dst + c + 4, vbslq_u32(mHi, vFill, vld1q_u32(dst + c + 4)));
                    }
                    for (; c < fillColHi; ++c)
                        if (uint8_t(y) >= fillTopBuf[c] && uint8_t(y) < fillEndBuf[c])
                            dst[c] = (c & 3) == 0 ? 0xff38315c : 0xff232043;
#else
                    for (int c = fillColLo; c < fillColHi; ++c)
                        if (uint8_t(y) >= fillTopBuf[c] && uint8_t(y) < fillEndBuf[c])
                            dst[c] = (c & 3) == 0 ? 0xff38315c : 0xff232043;
#endif
                }
            }

            Raster::traceVoiceBand(r, plotLeft, numWords, yTraceBuf, floorSeg,
                                   bandBits[b], clipMin, clipMax);

            if (bandBot >= dashStartY)
            {
                const int k0 = bandTop > dashStartY + 1 ? ((bandTop - 1 - dashStartY) >> 2) : 0;
                for (int y = dashStartY + (k0 << 2); y < plotBottom && y <= bandBot; y += 4)
                    for (int dy = 0; dy < 2; ++dy)
                        if (y + dy >= bandTop && y + dy <= bandBot)
                        {
                            r.blend(column, y + dy, 0xff566fa5, 15 - fraction);
                            r.blend(column + 1, y + dy, 0xff566fa5, fraction);
                        }
            }

            if (reticleMaxY >= clipMin && reticleMinY <= clipMax)
                for (int x = int(touchX) - 3; x <= int(touchX) + 4; ++x)
                {
                    const double d = 4 - std::abs(x - touchX);
                    if (d <= 0) continue;
                    const int yTop = Raster::traceCoordinate(reticleY - d);
                    const int yBot = Raster::traceCoordinate(reticleY + d);
                    r.traceSixteenthsClipOpaque(x, yTop, yTop, 0xffbb9ce5, 8, clipMin, clipMax);
                    r.traceSixteenthsClipOpaque(x, yBot, yBot, 0xffbb9ce5, 8, clipMin, clipMax);
                }

            if (markerMaxY >= clipMin && markerMinY <= clipMax)
                for (int x = column - 2; x <= column + 3; ++x)
                {
                    const double half = 2.5 - std::abs(x - edgeX);
                    if (half <= 0) continue;
                    r.traceSixteenthsClipOpaque(x, Raster::traceCoordinate(edgeY - half), Raster::traceCoordinate(edgeY + half), 0xff7598f2, 13, clipMin, clipMax);
                    r.traceSixteenthsClipOpaque(x, Raster::traceCoordinate(edgeY - half * .6), Raster::traceCoordinate(edgeY + half * .6), paper, 6, clipMin, clipMax);
                }
        }
    }

    float value(uint32_t id) const { return values[paramIndex(id)]; }
    static void accentMark(const Raster& r, int x, int y, Ink color)
    {
        for (int j=0; j<5; ++j) r.box(x+4-j, y+j, 1+2*j, 1, color);
    }
    static void slideMark(const Raster& r, int x, int y, Ink color)
    {
        for (int k=0; k<11; ++k) r.box(x+k, y-k/3, 1, 2, color);
        r.box(x+8, y-4, 4, 2, color);
    }
};
}
