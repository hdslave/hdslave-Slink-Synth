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
        for (; *s; ++s)
        {
            unsigned index = glyph(*s);
            int advance = font.widths[index];
            if (x+advance > end) break;
            const auto* ink = font.ink + index*font.height*font.stride;
            for (int dy=0; dy<font.height; ++dy)
            {
                if (y+dy < 0 || y+dy >= h) continue;
                for (int dx=0; dx<std::min(advance+1, end-x); ++dx)
                {
                    const int packed = ink[dy*font.stride+dx/2];
                    const unsigned a = dx%2 ? packed&15 : packed>>4;
                    if (!a) continue;
                    blend(x+dx, y+dy, fg, a);
                }
            }
            x += advance;
        }
    }
    static constexpr Ink composite(Ink dest, Ink fg, unsigned a)
    {
        const unsigned b = 15-a;
        const unsigned red = (((fg>>16)&255)*a+((dest>>16)&255)*b+7)/15;
        const unsigned green = (((fg>>8)&255)*a+((dest>>8)&255)*b+7)/15;
        const unsigned blue = ((fg&255)*a+(dest&255)*b+7)/15;
        return 0xff000000u | (red<<16) | (green<<8) | blue;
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
                    else if (alpha) dest[col] = composite(dest[col],color,(alpha+8)/17);
                }
            };
            if (clear) span(0,clear[row][0]);
            span(clear ? clear[row][1] : 0,tiles.w);
            source += tiles.w;
        }
    }

    // Quantize each trace endpoint once. Only the two edge pixels need coverage scaling.
    static int traceCoordinate(double y) { return int(std::lround(16*y)); }

    void trace(int x, double from, double to, Ink fg, int halfWidth=12, unsigned opacity=15) const
    {
        traceSixteenths(x,traceCoordinate(from),traceCoordinate(to),fg,halfWidth,opacity);
    }

    void traceSixteenths(int x, int from, int to, Ink fg, int halfWidth, unsigned opacity=15) const
    {
        const int upper=std::min(from,to)-halfWidth, lower=std::max(from,to)+halfWidth;
        const auto edge = [&](int y) {
            const int coverage=std::min(lower,(y+1)*16)-std::max(upper,y*16);
            blend(x,y,fg,(unsigned(coverage)*opacity+8)/16);
        };
        const int first=upper/16, last=lower/16;
        edge(first);
        if (first==last) return;
        if (opacity==15)
            for (int y=first+1;y<last;++y) px[y*w+x]=fg|0xff000000u;
        else
            for (int y=first+1;y<last;++y) blend(x,y,fg,opacity);
        edge(last);
    }
    static int readingWidth(const char* s, bool large=false) { return measure(s, large ? rave::large : rave::normal); }
    void reading(int x,int y,int end,const char* s,Ink fg,bool large=false) const
        { label(x,y,end,s,fg,large ? rave::large : rave::normal); }
    void text(int x,int y,const char* s,Ink fg) const { label(x,y,SIXTEEN_SCREEN_DEFAULT_WIDTH,s,fg,rave::small); }
    void right(int end,int y,const char* s,Ink fg) const { label(end-measure(s,rave::small),y,end,s,fg,rave::small); }
    enum class Join { none, left, right };

    void plate(int x,int y,int width,int height,Ink upper,Ink lower,Ink edge,Join join=Join::none) const
    {
        for (int row=0; row<height; ++row)
        {
            const int left = join==Join::left ? 0 : std::max(0,4-(height-1-row));
            const int right = join==Join::right ? 0 : std::max(0,4-row);
            const int span = width-left-right;
            box(x+left,y+row,span,1,edge);
            if (row==0 || row==height-1) continue;
            auto channel = [&](int shift) {
                const int a=(upper>>shift)&255, b=(lower>>shift)&255;
                return unsigned(a+(b-a)*row/(height-1))<<shift;
            };
            const Ink face = 0xff000000u|channel(16)|channel(8)|channel(0);
            // The right-hand panel owns the shared one-pixel rule.
            const int innerWidth = span-(join==Join::right ? 1 : 2);
            box(x+left+1,y+row,innerWidth,1,face);
        }
    }

    void key(int x,int y,int width,int height,slink::keys::Face face,Ink well=bg,int trim=slink::keys::windowInset,bool contact=true) const
    {
        if (face != slink::keys::Face::window) box(x,y,width,height,well);
        slink::keys::key(x,y,width,height,1,face,[&](int xx,int yy,int w,int h,Ink ink) {
            box(xx,yy,w,h,ink);
        }, trim, 0, 14, contact);
    }

    // Same swept-shoulder geometry as slink::keys::key, with a custom enamel and rim palette.
    void tintedKey(int x,int y,int width,int height,Ink top,Ink foot,Ink crown,Ink lip) const
    {
        box(x,y,width,height,bg);
        const int shoulder = std::max(1, std::min({14, width / 5, height / 2}));
        const int heel = std::max(1, shoulder / 3);
        const auto sweep = [](int radius, int depth) {
            const int d = std::max(0, radius - depth);
            return (d * d + radius / 2) / radius;
        };
        for (int j = 0; j < height; ++j)
        {
            const int fromFoot = height - 1 - j;
            const int left = std::max(sweep(heel, j), sweep(shoulder, fromFoot));
            const int right = width - std::max(sweep(shoulder, j), sweep(heel, fromFoot));
            const int t = 256 * j / (height - 1);
            const Ink rim = slink::keys::shade(crown, lip, t);
            if (j == 0 || fromFoot == 0)
                box(x + left, y + j, right - left, 1, rim);
            else
            {
                box(x + left, y + j, 1, 1, rim);
                const Ink enamel = slink::keys::shade(top, foot, std::min(256, t * 3 / 2));
                box(x + left + 1, y + j, right - left - 2, 1, enamel);
                box(x + right - 1, y + j, 1, 1, slink::keys::shade(rim, foot, 90));
            }
        }
        const int gleam = std::min(width / 4, 16);
        box(x + heel + 1, y, gleam, 1, slink::keys::shade(crown, 0xffffffffu, 64));
        const int contact = std::min(width / 5, 12);
        box(x + width - heel - contact - 2, y + height - 2, contact, 1, slink::keys::shade(lip, crown, 80));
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
        voiceGrid.reset();
        voiceGridKind=-1;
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
    int finger = -1;
    bool dirty = true;
    PatternView shown {};
    std::array<float, paramCount> values {};

    void select(int page)
    {
        release();
        voiceInitialized=false;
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
        Raster r{pixels, stride, height};
        const auto changed = [changes](std::initializer_list<uint32_t> ids) {
            for (const auto id : ids)
                if (changes & (uint64_t(1) << id)) return true;
            return false;
        };
        const bool footerChanged = layoutChanged || changed({root,scale});
        if (footerChanged) drawFooter(r);
        bool bodyChanged = layoutChanged;
        bool filterPadChanged = false, envelopePadChanged = false, performScoreChanged = false;
        ActionButton envelopeDamage{};
        uint32_t performCells = 0;
        std::array<bool,2> lfoChanged{};
        if (layoutChanged && bank!=patternPage) r.box(0,top(),780,tabTop-top(),bg);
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
            bodyChanged |= changed({cutoff,resonance,filter,peakSpread});
            bodyChanged |= track(voiceCutoff,value(cutoff));
            bodyChanged |= track(voiceRes,value(resonance));
            voiceInitialized=true;
            voiceMs=nowMs;
            if (bodyChanged) drawVoice(r);
        }
        if (bank==lfoPage)
        {
            for (int lane=0;lane<2;++lane)
            {
                lfoChanged[lane] = layoutChanged || changed({lfoDepthParam(lane),lfoRateParam(lane),lfoShapeParam(lane)});
                if (lfoChanged[lane]) drawLfo(r,lane);
            }
            bodyChanged |= lfoChanged[0] || lfoChanged[1];
        }
        if (bank==performPage)
        {
            filterPadChanged = layoutChanged || oldPerformColumns != performColumns() || changed({cutoff,resonance,filter,peakSpread});
            envelopePadChanged = layoutChanged || changed({envMod,decay});
            const auto glow = advanceEnvelope(nowMs,envelopeLevel);
            performScoreChanged = layoutChanged || notesChanged;
            if (filterPadChanged) drawPerformPad(r,0);
            if (envelopePadChanged) drawPerformPad(r,1,glow);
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
            bodyChanged |= sequenceChanged;
            if (bank==slidePage) bodyChanged |= changed({glide,slideTime,gate,octave,transpose,mode});
            if (bank==clockPage) bodyChanged |= changed({clockDiv,swing,reset,steps,mode});
            if (bodyChanged) drawPattern(r);
        }
        const int button=value(mode)>=.5f ? 3 : shown.running ? (localPlay?1:2) : 0;
        const bool headerChanged = layoutChanged || changed({seed,mode});
        const bool stepHeaderChanged = sequenceChanged || selectionChanged;
        ThornPage::DrawFlags tf{};
        const bool thornChanged = thorn.draw(r,shown,nowMs,full,headerChanged,stepHeaderChanged,bank==patternPage,
                                             layoutChanged || notesChanged,int(value(seed)),button,tf);
        if (headerChanged)
            drawPatternSetup(r);
        if (!thornChanged && !bodyChanged && !footerChanged)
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
            else if (tf.storm)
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
    int shownSelection = -1;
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

    void drawFooter(const Raster& r) const
    {
        r.box(0,tabTop,stormX,285-tabTop,bg);
        const int right = stormX + thorn::storm.w;
        r.box(right,tabTop,780-right,285-tabTop,bg);
        r.box(stormX,tabTop,thorn::storm.w,footerTop-tabTop,bg);
        r.box(stormX,footerBottom,thorn::storm.w,285-footerBottom,bg);
        static_assert(controls::scaleName.count == scaleCount);
        static_assert(controls::root.count == std::size(rootChoices));
        r.tile(controls::scaleKey,0,gridLeft,footerTop);
        const int rootIndex = int(value(root));
        const int slashX = rootChoices[rootIndex][1] ? 34 : 28;
        r.tile(controls::root,rootIndex,15,255);
        r.tile(controls::slash,0,slashX,255);
        r.tile(controls::scaleName,int(value(scale)),slashX+9,255);
        for (int i=0; i<int(std::size(banks)); ++i)
        {
            const int x = tabLeft+i*tabWidth;
            r.tile(controls::tab,i+(i==bank ? int(std::size(banks)) : 0),x,footerTop);
            if (i) r.box(x-2,footerTop+footerHeight/2+1,2,1,i==bank ? ice : 0xff524b69);
        }
    }
    void drawSlideSwitch(const Raster& r) const
    {
        r.text(gridLeft+9,ribbonY()+6,"Slide",muted);
        for (int i=0; i<2; ++i)
        {
            const int x = slideChoiceX+i*(slideChoiceWidth+slideChoiceGap);
            const bool active = i == int(value(glide));
            r.key(x,ribbonY()+2,slideChoiceWidth,ribbonHeight-4,active ? slink::keys::Face::lit : slink::keys::Face::control);
            const char* label = glideChoices[i];
            r.text(x+(slideChoiceWidth-Raster::measure(label,rave::small))/2,ribbonY()+6,label,active?paper:muted);
        }
    }

    void drawRibbonControls(const Raster& r) const
    {
        const TextContext ctx {value(resonance),value(filter),value(peakSpread)};
        for (int i=0; i<ribbonControls(); ++i)
        {
            const auto [x,width] = ribbonCard(i);
            const uint32_t id = banks[bank].ids[i];
            const bool enabled = controlEnabled(id,int(value(filter)),int(value(glide)),int(value(mode)));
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

    void drawClockRuler(const Raster& r, int row, int top, int bottom, int focus) const
    {
        const int count = std::min(16,int(shown.steps)-row*16);
        const int middle = (top+bottom)/2;
        const double beats = clockDivBeats[int(value(clockDiv))];
        const double swingShare = value(swing);
        for (int col=0; col<count; col+=2)
        {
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
    }

    void drawPattern(const Raster& r) const
    {
        r.box(0,top(),780,tabTop-top(),bg);
        drawRibbonControls(r);
        if (shown.steps <= 0) return;
        const int rows = shown.steps > 16 ? 2 : 1;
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
            const int focus = finger >= 0 ? finger : thorn.focusStep(shown);
            if (bank == clockPage) drawClockRuler(r,row,top,plotEnd,focus);
            else
            {
                r.box(gridLeft,top,gridWidth,plotEnd-top,cell);
                if (focus >= row*16 && focus < (row+1)*16)
                {
                    const int col = focus%16;
                    r.box(stepX(col),top,stepX(col+1)-stepX(col),plotEnd-top,0xff302c62);
                }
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
                char number[16];
                std::snprintf(number,sizeof(number),"%02d",i+1);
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
        const double spreadRatio;
        double minHz, span, reference, floorGain, ceilingGain;

        FilterResponse(float cutoff, const TextContext& context)
            : kind(int(context.filter)), nominal(nominalHz(kind,cutoff)),
              feedback(feedbackOf(kind,context.resonance)),
              spreadRatio(kind == filterTwinPeak ? std::exp2(double(context.spread)) : 1.0)
        {
            constexpr int lowerOctaves[] = {4, 2, 2};
            constexpr int upperOctaves[] = {2, 5, 3};
            minHz = std::ldexp(nominalHz(kind,0),-lowerOctaves[kind]);
            span = cutoffOctaves + lowerOctaves[kind] + upperOctaves[kind];
            reference = filterGain2AtRatio(kind,feedback,spreadRatio,kind == filterTwinPeak ? std::exp2(context.spread*.5) : 1e-3);
            floorGain = reference*std::pow(10.,-3.6);
            ceilingGain = reference*std::pow(10.,3.6);
        }
        double y(double relativeHz, int top, int bottom) const
        {
            const double gain = filterGain2AtRatio(kind,feedback,spreadRatio,relativeHz);
            if (gain<=floorGain) return bottom;
            if (gain>=ceilingGain) return top;
            const double db = std::clamp(10*std::log10(gain/reference),-36.,36.);
            return top + (36-db)*(bottom-top)/72.;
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
        std::array<Ink,16> ring{}, halo{};
        for (unsigned a=0; a<ring.size(); ++a)
        {
            ring[a] = Raster::composite(performPadBackground,0xffcfa7ff,a);
            halo[a] = Raster::composite(performPadBackground,0xffa46ee1,a);
        }

        // Every pixel at the same squared radius shares its blended colour.
        std::array<Ink,35*35> profile;
        const int size = (outer+15)/16;
        for (int d=0; d<size; ++d)
        {
            const int distance = 16*d;
            if (distance>=inner && distance<=rim)
                profile[d] = ring[strength-strength*std::abs(distance-edge)/(12*radius)];
            else
            {
                const int alpha = distance<inner ? fill*(edge-distance)/edge
                    : (strength/2)*(outer-distance)/(outer-rim);
                profile[d] = halo[alpha];
            }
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

    void drawPerformPad(const Raster& r, int pad, unsigned envelopeLevel=0) const
    {
        const TextContext context {value(resonance),value(filter),value(peakSpread)};
        const auto bounds = performPad(pad);
        const bool held = gesture == Gesture::performXY && performLane == pad;
        const Ink hue = pad ? 0xffcea6ef : ice;
        r.plate(padLeft(pad),top()+3,padWidth(pad),performScoreTop-top()-4,0xff21192f,0xff100d1a,
                held ? hue : 0xff706580,pad ? Raster::Join::left : Raster::Join::right);
        for (int axis=0; axis<2; ++axis)
        {
            const uint32_t id = performAxes[pad][axis];
            const auto& param = paramTable[paramIndex(id)];
            const int left = bounds.x + axis*bounds.w/2;
            char readout[32];
            formatParam(param,value(id),readout,sizeof(readout),context);
            r.text(left+2,top()+5,param.name,muted);
            r.right(left+bounds.w/2-5,top()+5,readout,paper);
        }
        const int right = bounds.x+bounds.w-1, bottom = bounds.y+bounds.h-1;
        const auto [cx,cy] = padPosition(pad,bounds);
        r.box(bounds.x,bounds.y,bounds.w,bounds.h,performPadBackground);
        if (pad)
        {
            drawEnvelopeGlow(r,glowArea(bounds,cx,cy,envelopeHalo(envelopeLevel)),cx,cy,envelopeLevel);
            return;
        }

        const int columns = performColumns();
        for (int col=1; col<columns; ++col)
        {
            const int x = stepX(col,columns);
            if (x>right) break;
            r.box(x,bounds.y,1,bounds.h,col%4 ? 0xff191525 : 0xff211a30);
        }
        for (int i=1; i<4; ++i)
            r.box(bounds.x,bounds.y+i*bounds.h/4,bounds.w,1,i==2 ? 0xff211a30 : 0xff191525);
        r.box(cx,bounds.y,1,bounds.h,0xff31273e);
        r.box(bounds.x,cy,bounds.w,1,0xff31273e);
        const FilterResponse response(value(cutoff),context);
        const double ratio = std::exp2(response.span/(bounds.w-1));
        double hz = response.minHz/response.nominal;
        double previous = response.y(hz,bounds.y+4,bottom-4);
        for (int x=bounds.x; x<=right; ++x,hz*=ratio)
        {
            const double y = response.y(hz,bounds.y+4,bottom-4);
            r.trace(x,previous,y,0xff62759d,6,9);
            previous = y;
        }
        const int tipX = std::clamp(cx,bounds.x+5,right-5), tipY = std::clamp(cy,bounds.y+5,bottom-5);
        for (int row=-4; row<=4; ++row)
        {
            const int half = 4 - std::abs(row);
            r.box(tipX-half,tipY+row,2*half+1,1,hue);
            if (half>0) r.box(tipX-half+1,tipY+row,2*half-1,1,held ? hue : cell);
        }
        r.box(tipX,tipY,1,1,paper);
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
        r.box(x,top,w,h,0xff110e1e);
        if (focus && !performPitchEdit) r.box(x+1,top,w-2,h,0xff302c62);
        r.box(x,top,1,h,step%4 ? grid : 0xff655975);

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
        r.box(gridLeft,performScoreTop,gridWidth,tabTop-performScoreTop,bg);
        const int selected = thorn.selectedStep(shown);
        for (int step=0; step<shown.steps; ++step)
            drawPerformCell(r,step,selected);
    }

    // One beat across each plot. Use the same detents and depth scales as the audio engine.
    void drawLfo(const Raster& r, int lane) const
    {
        const int x=padLeft(lane);
        const auto amount = value(lfoDepthParam(lane));
        const auto rate = value(lfoRateParam(lane));
        const auto shape = static_cast<LfoShape>(value(lfoShapeParam(lane)));
        const auto* detent = lfoDetent(rate);
        const double cycles = detent ? detent->cyclesPerBeat : rate;
        const Ink color = lane ? 0xffd1afff : steel;
        r.plate(x,top()+3,padWidth(lane),141+lift(),0xff20192d,0xff0d0c15,0xff706580,
                lane ? Raster::Join::left : Raster::Join::right);
        ThornPage::plotTitle(r,3+lane,x+12,top()+7);
        char depth[40];
        std::snprintf(depth, sizeof(depth), lane ? "%.2f oct" : "%.2f st",
                      amount * (lane ? cutoffLfoOctaves : 12 * pitchLfoOctaves));
        char speed[40];
        formatParam(paramTable[paramIndex(lfoRateParam(lane))],rate,speed,sizeof(speed),{});
        r.text(x+154,top()+14,speed,muted);
        r.reading(x+275, top()+11, x+367, depth, paper);
        const int left=plotStartX(lane), w=plotEndX(lane)-left;
        const int upper=lfoTop(), mid=(upper+lfoBottom)/2, amplitude=(lfoBottom-upper)/2-4;
        r.box(left,upper,w+1,lfoBottom-upper+1,0xff110e1e);
        for (int k=0; k<=4; ++k) r.box(left+k*w/4,upper,1,lfoBottom-upper+1,grid);
        r.box(left,mid,w,1,grid);
        double prev = mid - amplitude * amount * ToneLfo::waveValue(0.0, shape);
        for (int j=0; j<=w; ++j)
        {
            const double y = mid - amplitude * amount * ToneLfo::waveValue(cycles*j/w, shape);
            r.trace(left+j, prev+2, y+2, 0xff51448a);
            r.trace(left+j, prev, y, color);
            prev = y;
        }
        r.right(left+w-3,upper+1,"1 beat",muted);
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

    // The cached grid holds the tallest layout; without the artwork it starts compactLift rows higher.
    static constexpr int voiceGridWidth=SIXTEEN_SCREEN_DEFAULT_WIDTH, voiceGridCapacity=113+compactLift;
    int voiceGridTop() const { return 131-lift(); }
    int voiceGridHeight() const { return 113+lift(); }
    std::unique_ptr<Ink[]> voiceGrid;
    int voiceGridKind=-1;

    double voiceDbY(double db) const
    {
        const int traceTop=plotTop()+4, traceBottom=plotBottom-4;
        return traceTop + (36-std::clamp(db,-36.,36.))*(traceBottom-traceTop)/72.;
    }
    static double voiceHzX(double hz, double minHz, double span)
    {
        return plotLeft+(plotRight-plotLeft)*std::log2(hz/minHz)/span;
    }

    void drawVoiceGrid(const Raster& r, double minHz, double span) const
    {
        const int plotTop=this->plotTop(), voiceGridTop=this->voiceGridTop();
        const int w=plotRight-plotLeft, h=plotBottom-plotTop;
        char readout[48];
        r.plate(gridLeft,0,gridWidth,voiceGridHeight(),0xff241a32,0xff100c1a,0xff76678f);
        r.box(plotLeft-1,plotTop-1-voiceGridTop,w+3,h+3,0xff514461);
        for (int y=plotTop; y<=plotBottom; ++y)
            r.box(plotLeft,y-voiceGridTop,w+1,1,y%2 ? 0xff111020 : 0xff131123);
        for (int db : {36, 18, 0, -18, -36})
        {
            const int y=int(std::lround(voiceDbY(db)));
            r.box(plotLeft,y-voiceGridTop,w+1,1,db==0?0xff584e77:0xff2a243c);
            std::snprintf(readout,sizeof(readout),"%+d",db);
            r.right(plotLeft-6,y-6-voiceGridTop,db==0 ? "0 dB" : readout,muted);
        }
        for (int n : {0,50,100})
        {
            const int y=plotBottom-n*h/100;
            std::snprintf(readout,sizeof(readout),"%d%%",n);
            r.text(plotRight+6,std::clamp(y-6,plotTop-3,plotBottom-8)-voiceGridTop,readout,muted);
        }
        for (int hz : {5,10,20,50,100,200,500,1000,2000,5000,10000,20000,50000,100000})
        {
            const int x=int(std::lround(voiceHzX(hz,minHz,span)));
            if (x<plotLeft+8 || x>plotRight-8) continue;
            for (int y=plotTop+2; y<plotBottom; y+=4) r.box(x,y-voiceGridTop,1,2,0xff383052);
            if (hz>=1000) std::snprintf(readout,sizeof(readout),"%dk",hz/1000);
            else std::snprintf(readout,sizeof(readout),"%d",hz);
            r.text(x-Raster::measure(readout,rave::small)/2,229-voiceGridTop,readout,steel);
        }
        r.text(12,229-voiceGridTop,"Hz",steel);
    }

    void paintVoiceGrid(const Raster& r, int kind, double minHz, double span)
    {
        const int height=voiceGridHeight();
        if (!voiceGrid)
            voiceGrid.reset(new (std::nothrow) Ink[voiceGridWidth*voiceGridCapacity]);
        auto* dest=r.px+voiceGridTop()*r.w;
        if (!voiceGrid)
        {
            drawVoiceGrid(Raster{dest,r.w,height},minHz,span);
            return;
        }
        if (voiceGridKind!=kind)
        {
            // The plate corners are the same flat background as the rest of the Voice page.
            std::fill_n(voiceGrid.get(),voiceGridWidth*height,bg);
            drawVoiceGrid(Raster{voiceGrid.get(),voiceGridWidth,height},minHz,span);
            voiceGridKind=kind;
        }
        for (int y=0; y<height; ++y)
            std::copy_n(voiceGrid.get()+y*voiceGridWidth,voiceGridWidth,dest+y*r.w);
    }

    void drawVoice(const Raster& r)
    {
        const TextContext ctx {voiceRes, value(filter), value(peakSpread)};
        const FilterResponse response(voiceCutoff,ctx);
        const int kind = response.kind;
        const int plotTop=this->plotTop();
        const int w=plotRight-plotLeft, h=plotBottom-plotTop;
        const int traceTop=plotTop+4, traceBottom=plotBottom-4;
        char readout[48];
        for (int i=0; i<int(std::size(voiceControls)); ++i)
        {
            const auto [x,width] = ribbonCard(i);
            const auto id = voiceControls[i];
            const bool enabled = id!=peakSpread || kind==filterTwinPeak;
            const auto& param = paramTable[paramIndex(id)];
            const float displayed = id==cutoff ? voiceCutoff : id==resonance ? voiceRes : value(id);
            formatParam(param,displayed,readout,sizeof(readout),ctx);
            r.key(x,ribbonY(),width,ribbonHeight,enabled ? slink::keys::Face::control : slink::keys::Face::dormant);
            const char* label = id==cutoff ? "X  Cutoff" : id==resonance ? "Y  Resonance" : param.name;
            const Ink ink = id==cutoff ? ice : id==resonance ? 0xffcfa7ff : muted;
            const int end = x+width-10;
            r.text(x+10,ribbonY()+6,label,enabled ? ink : inactive);
            r.reading(end-Raster::readingWidth(readout),ribbonY()+3,end,readout,enabled ? paper : inactive);
        }

        paintVoiceGrid(r,kind,response.minHz,response.span);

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
        for (int x=int(touchX)+4; x<=plotRight; x+=4)
            r.trace(x,railY,railY,0xff826ba9,5);

        double frequency=response.minHz/response.nominal;
        const double ratio=std::exp2(response.span/w);
        double previous=responseY(frequency);
        int previousTrace=Raster::traceCoordinate(previous);
        for (int x=plotLeft; x<=plotRight; ++x,frequency*=ratio)
        {
            const double y=responseY(frequency);
            const int depth=plotBottom-int(y);
            if (depth>6)
            {
                r.box(x,int(y)+3,1,depth/2,0xff232043);
                if ((x-plotLeft)%4==0) r.box(x,int(y)+3,1,depth-3,0xff38315c);
            }
            const int yTrace=Raster::traceCoordinate(y);
            if (y==traceBottom && previous==traceBottom)
                r.traceSixteenths(x,yTrace,yTrace,0xff555578,8);
            else
            {
                r.traceSixteenths(x,previousTrace,yTrace,0xff5156a0,26);
                r.traceSixteenths(x,previousTrace,yTrace,0xffdce8ff,11);
            }
            previous=y;
            previousTrace=yTrace;
        }

        const int column=int(edgeX);
        const unsigned fraction=unsigned(std::lround((edgeX-column)*15));
        for (int y=int(edgeY)+4; y<plotBottom; y+=4)
            for (int dy=0; dy<2; ++dy)
            {
                r.blend(column,y+dy,0xff566fa5,15-fraction);
                r.blend(column+1,y+dy,0xff566fa5,fraction);
            }

        // The hollow reticle follows the pad. The brighter marker marks the cutoff on the response.
        for (int x=int(touchX)-3; x<=int(touchX)+4; ++x)
        {
            const double d=4-std::abs(x-touchX);
            if (d<=0) continue;
            r.trace(x,reticleY-d,reticleY-d,0xffbb9ce5,8);
            r.trace(x,reticleY+d,reticleY+d,0xffbb9ce5,8);
        }
        for (int x=column-2; x<=column+3; ++x)
        {
            const double half=2.5-std::abs(x-edgeX);
            if (half<=0) continue;
            r.trace(x,edgeY-half,edgeY+half,0xff7598f2,13);
            r.trace(x,edgeY-half*.6,edgeY+half*.6,paper,6);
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
