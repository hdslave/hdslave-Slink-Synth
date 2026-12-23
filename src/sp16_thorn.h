// Shared Thorn Crown panel artwork. The sequencer owns all musical state.
#pragma once
#include "animation_phase.h"
#if defined(TBMPC_SP16) && defined(__ARM_NEON)
#include <arm_neon.h>
#endif

extern "C" const unsigned char slink_sp16_thorn_bank[];
namespace tbmpc::sp16
{
class ThornPage
{
public:
    // The first three baked rows are padding above the animated face.
    static constexpr int faceX = 717, faceY = -3, faceBottom = faceY+thorn::face.h;

    int selected = 0, capturedBank = -1;
    bool heldCamera = false;
    // Why the pattern, or the control in hand, is not heard: a plate over the pitch rail (null: none).
    const char* notice = nullptr;
    // Without the artwork the header is one strip and the score moves up; the pitch rail takes the rows.
    bool compact = false;
    int lift() const { return compact ? compactLift : 0; }
    const HeaderLayout& header() const { return compact ? compactHeader : fullHeader; }
    int stepTop() const { return thorn::scoreRow::step-lift(); }
    int pitchTop() const { return thorn::scoreRow::pitch-lift(); }

    // The baked score starts one pixel to the left of the header title card.
    static constexpr int scoreShift = gridLeft-5;
    static int columnX(int i) { return 65+scoreShift + (i*693+8)/16 + (i/4)*5; }

    int selectedStep(const PatternView& v) const { return std::clamp(selected, 0, std::max(0,int(v.steps)-1)); }
    int focusStep(const PatternView& v) const { return v.running ? v.current : selectedStep(v); }

    int first(const PatternView& v) const
    {
        if (capturedBank>=0) return capturedBank;
        return v.steps>16 && selectedStep(v)>=16 ? 16 : 0;
    }
    int stepAt(const PatternView& v,int x,int y) const
    {
        if (y<stepTop() || y>=thorn::scoreRow::end) return -1;
        for (int i=0; i<16; ++i)
        {
            const int step=first(v)+i;
            if (x>=columnX(i) && x<columnX(i)+42 && step<v.steps) return step;
        }
        return -1;
    }
    static constexpr int markerWidth = 32, markerHeight = 2;
    ActionButton markerRect(int col) const
    {
        return {columnX(col)+5,pitchTop()-markerHeight,markerWidth,markerHeight};
    }
    static void pitchLabel(const Raster& r, int cv, int x, int y, int rowEnd=-1)
    {
        image(r,thorn::pitch,pitchFrame(cv),x,y,0,rowEnd);
    }

    static void bankLabel(const Raster& r, int bank, int x, int y)
    {
        image(r, thorn::bankLabel, bank, x, y);
    }

    static void plotTitle(const Raster& r, int index, int x, int y)
    {
        image(r, thorn::plotTitle, index, x, y);
    }

    struct DrawFlags
    {
        bool header = false, stepHeader = false, score = false, crest = false, face = false, storm = false;
        uint16_t columns = 0, markers = 0;
    };

    bool draw(const Raster& r,const PatternView& v,uint32_t now,bool full,bool updateHeader,bool updateStepHeader,
              bool scoreVisible,bool fullScore,int seed,int button,DrawFlags& flags)
    {
        const uint32_t elapsed = initialized ? now-lastMs : 0;
        initialized = true;
        lastMs = now;
        if (!heldCamera) cameraMs += elapsed;
        // The bank contains one native-size image for each 60 Hz sample.
        const auto wallTick=slink::motion::tick(now);
        const auto cameraTick=slink::motion::tick(cameraMs);
        const auto modCount = [](uint64_t t, unsigned n) -> int {
#if defined(TBMPC_SP16) && defined(__arm__)
            if (t <= UINT32_MAX) return int(uint32_t(t) % n);
#endif
            return int(t % n);
        };
        const int camera=modCount(cameraTick,unsigned(thorn::crest.count));
        const int storm=modCount(wallTick,unsigned(thorn::storm.count));
        const int face=modCount(wallTick,unsigned(thorn::face.count));

        if (updateHeader && compact) drawCompactHeader(r,seed);
        else if (updateHeader)
        {
            // Leave the opaque crest and smiley rectangles untouched (either persistent or redrawn below).
            restore(r,0,0,186,bodyTop);
            restore(r,186,0,332,6);
            restore(r,186,96,332,bodyTop-96);
            restore(r,518,0,199,bodyTop);
            restore(r,faceX,faceBottom,780-faceX,bodyTop-faceBottom);
            restore(r,faceX+thorn::face.w,0,780-faceX-thorn::face.w,faceBottom);
            r.tile(controls::regen,0,regenButton.x,regenButton.y);
            r.tile(controls::seedTitle,0,14,55);
            for (int i=0; i<4; ++i)
                r.tile(controls::hexDigit,(unsigned(seed) >> ((3-i)*4)) & 15,14+11*i,70);
            for (int i=0; i<20; ++i)
                r.box(72+i*98/20,59,((seed>>(i%16))&1)?4:1,26,i%6?0xff919fbe:0xffced7ff);
        }
        else if (updateStepHeader && !compact)
        {
            // The counter and title are opaque. Only the overlaid length and trace need their plate.
            restore(r,599,78,controls::length.w,controls::length.h);
            restore(r,624,15,80,26);
        }
        if ((updateHeader || updateStepHeader) && compact)
            drawCompactStep(r,v,button,updateHeader);
        else if (updateHeader || updateStepHeader)
        {
            const int focus=focusStep(v);
            r.tile(controls::counter,std::clamp(focus,0,31),528,20);
            r.tile(controls::stepTitle,0,533,10);
            r.tile(controls::length,std::clamp(int(v.steps)-1,0,31),599,78);
            drawTransport(r,transportButton,button,focus,v.steps,updateHeader);
            drawTrace(r,v,625,17,77,23);
        }
        uint16_t columns = 0, markers = 0;
        if (scoreVisible)
        {
            const int offset = first(v), count = std::clamp(int(v.steps)-offset,0,16);
            const int selection = selectedStep(v), playhead = v.running ? v.current : -1;
            fullScore |= offset != lastScoreOffset || notice != lastNotice || (notice && lastSelection != selection);
            const auto visibleBit = [offset,count](int step) -> uint16_t {
                return step >= offset && step < offset+count ? uint16_t(1u << (step-offset)) : 0;
            };
            const auto oldMark = visibleBit(lastPlayhead), newMark = visibleBit(playhead);
            if (!fullScore && lastSelection != selection)
                columns = visibleBit(lastSelection) | visibleBit(selection);
            const bool paintMarker = fullScore || playhead != lastPlayhead || (columns & newMark);
            if (!fullScore && paintMarker && oldMark)
            {
                const auto area = markerRect(lastPlayhead-offset);
                for (int y=0; y<area.h; ++y)
                    std::copy_n(markerUnderlay[y].begin(),area.w,r.px+(area.y+y)*r.w+area.x);
            }
            if (fullScore)
            {
                const int top=bodyTop-lift();
                r.box(0,top,scoreShift,tabTop-top,bg);
                restoreScoreFull(r);
                drawLane(r);
                drawScore(r,v,offset,count,selection-offset,0,16);
                if (notice) drawNotice(r);
            }
            else
            {
                for (int col=0; col<16; ++col)
                    if (columns & (1u<<col))
                    {
                        restoreScoreCol(r,columnX(col),42);
                        drawScore(r,v,offset,count,selection-offset,col,col+1);
                    }
            }
            if (paintMarker && newMark)
            {
                const auto area = markerRect(playhead-offset);
                for (int y=0; y<area.h; ++y)
                    std::copy_n(r.px+(area.y+y)*r.w+area.x,area.w,markerUnderlay[y].begin());
                r.box(area.x,area.y,area.w,area.h,paper);
            }
            if (!fullScore && playhead != lastPlayhead)
                markers = (oldMark | newMark) & ~columns;
            lastScoreOffset=offset;
            lastNotice=notice;
            lastSelection=selection;
            lastPlayhead=playhead;
        }
        // Without the artwork the crown plays framed between Seed and Step, and the smiley at half size is the
        // key that brings the art back. The strip repaints both when it is drawn again.
        const bool crestChanged = full || camera!=lastCamera || (compact && updateHeader);
        const bool faceChanged = full || face!=lastFace || (compact && updateHeader);
        const bool stormChanged = full || storm!=lastStorm;
        if (crestChanged && compact)
            drawCompactCrest(r,camera);
        else if (crestChanged) image(r,thorn::crest,camera,186,6);
        if (faceChanged && compact) drawReduced2(r,thorn::face,face,compactStrip::face);
        else if (faceChanged) image(r,thorn::face,face,faceX,faceY);
        if (stormChanged)
        {
            const bool paintBorder = full || r.px != lastStormPx;
            if (paintBorder)
            {
                r.box(stormX,footerTop,thorn::storm.w,1,bg);
                r.box(stormX,footerBottom-1,thorn::storm.w,1,bg);
            }
            drawStormAndRim(r,storm,paintBorder);
            lastStormPx = r.px;
        }
        lastCamera=camera; lastFace=face; lastStorm=storm;
        flags = { updateHeader, updateStepHeader, scoreVisible && fullScore, crestChanged, faceChanged, stormChanged, columns, markers };
        return updateHeader || updateStepHeader || flags.score || columns != 0 || markers != 0 || crestChanged || faceChanged || stormChanged;
    }

private:
    static int pitchFrame(int cv)
    {
        return std::clamp(pitchSemitone(cv) + 256, 0, thorn::pitch.count-1);
    }

    uint32_t lastMs = 0;
    uint64_t cameraMs = 0;
    bool initialized = false;
    int lastCamera=-1, lastFace=-1, lastStorm=-1;
    const Ink* lastStormPx = nullptr;
    std::array<std::array<Ink,markerWidth>,markerHeight> markerUnderlay{};
    int lastScoreOffset=-1, lastSelection=-1, lastPlayhead=-1;
    const char* lastNotice = nullptr;

    int lastTransport = -1;
    std::array<std::array<Ink,transportButton.w>,2> transportUnderlay{};
    static_assert(compactHeader.transport.w == transportButton.w && compactHeader.transport.h == transportButton.h);

    // The pitch outline of the visible bank, as on the step counter's plate.
    void drawTrace(const Raster& r,const PatternView& v,int x,int y,int w,int h) const
    {
        const int offset=first(v), count=std::clamp(int(v.steps)-offset,0,16);
        if (!count) return;
        const int col=selectedStep(v)-offset;
        const auto limits=std::minmax_element(v.pitch+offset,v.pitch+offset+count);
        const int span=std::max(128,int(*limits.second)-*limits.first);
        int prev=0;
        for(int i=0;i<count;++i){
            int xx=x+i*w/16, yy=y+h-2-(v.pitch[offset+i]-*limits.first)*(h-4)/span;
            if(i && ((v.slides>>(offset+i-1))&1u)) r.trace(xx-1,prev,yy,0xff7689c0);
            r.box(xx,yy,std::max(2,w/16-1),2,i==col?0xffcabaff:0xff7c8cc6);
            prev=yy;
        }
    }

    // The 30 px strip that replaces the artwork: SLINK and Seed on one key, framed crown, Step, Play, Regen, Edit, smiley.
    void drawCompactHeader(const Raster& r,int seed) const
    {
        namespace s=compactStrip;
        r.box(0,0,780,compactTop,bg);
        const auto& plate=s::identity;
        r.tintedKey(plate.x,plate.y,plate.w,plate.h,0xff141420,0xff0d0d18,0xff696579,0xff393447);
        // The baked wordmark sits on the card fill. Leave that fill out so the letters share this key.
        drawAreaBytes(r,slink_sp16_thorn_bank+thorn::backdropOffsets[0],thorn::backdrop.w,
                      s::logoSourceX,s::logoSourceY,s::logoSourceW,s::logoSourceH,
                      s::logoDrawX,s::logoDrawY,s::logoDrawW,s::logoDrawH,28);
        const auto* seedSrc=slink_sp16_controls+controls::seedTitle.offset;
        const int seedTitleY=s::stripY+(s::stripH-controls::seedTitle.h)/2;
        for (int row=0; row<controls::seedTitle.h; ++row)
            for (int col=0; col<controls::seedTitle.w; ++col)
            {
                const Ink c=seedSrc[row*controls::seedTitle.w+col];
                const int rr=int((c>>16)&255), gg=int((c>>8)&255), bb=int(c&255);
                if (std::abs(rr-16)+std::abs(gg-16)+std::abs(bb-27)>8)
                    r.px[(seedTitleY+row)*r.w+s::seedTitleX+col]=c;
            }
        const int digitsY=s::stripY+(s::stripH-controls::hexDigit.h)/2;
        for (int i=0; i<4; ++i)
            r.tile(controls::hexDigit,(unsigned(seed) >> ((3-i)*4)) & 15,s::seedDigitsX+11*i,digitsY);
        for (int i=0; i<16; ++i)
            r.box(s::seedBarsX+i*3,s::stripY+5,((seed>>i)&1)?2:1,s::stripH-10,i%6?0xff919fbe:0xffced7ff);

        const auto& regen=compactHeader.regen;
        r.key(regen.x,regen.y,regen.w,regen.h,slink::keys::Face::control);
        const auto* regenSrc=slink_sp16_controls+controls::regen.offset;
        // The reload mark sits in rows 7..18 of the baked 26 px tile. Centre those 12 rows in the strip key.
        constexpr int iconTop=7, iconRows=12;
        const int destTop=regen.y+(regen.h-iconRows)/2;
        for (int row=0; row<iconRows; ++row)
            std::memcpy(r.px+(destTop+row)*r.w+regen.x+5,regenSrc+(iconTop+row)*controls::regen.w+5,43*sizeof(Ink));
    }

    void drawCompactStep(const Raster& r,const PatternView& v,int button,bool freshPlate)
    {
        namespace s=compactStrip;
        const auto& plate=s::stepPlate;
        r.tintedKey(plate.x,plate.y,plate.w,plate.h,0xff1d1838,0xff100e26,0xff766c92,0xff423a5c);
        const int focus=focusStep(v);
        const auto* titleSrc=slink_sp16_controls+controls::stepTitle.offset;
        const int titleY=s::stripY+(s::stripH-controls::stepTitle.h)/2;
        for (int row=0; row<controls::stepTitle.h; ++row)
            for (int col=0; col<controls::stepTitle.w; ++col)
            {
                const Ink c=titleSrc[row*controls::stepTitle.w+col];
                const int rr=int((c>>16)&255), gg=int((c>>8)&255), bb=int(c&255);
                const int lum=std::max({std::max(0,rr-24),std::max(0,gg-20),std::max(0,bb-48)});
                if (lum>12)
                {
                    const unsigned a=unsigned(std::min(255,lum*255/70));
                    auto& dst=r.px[(titleY+row)*r.w+s::stepTitleX+col];
                    const unsigned dr=(dst>>16)&255, dg=(dst>>8)&255, db=dst&255;
                    dst=0xff000000u|((unsigned(rr)*a+dr*(255-a))/255)<<16
                        |((unsigned(gg)*a+dg*(255-a))/255)<<8|((unsigned(bb)*a+db*(255-a))/255);
                }
            }
        r.tile(controls::stepNumber,std::clamp(focus,0,31),s::stepNumberX,
               s::stripY+(s::stripH-controls::stepNumber.h)/2);
        r.tile(controls::length,std::clamp(int(v.steps)-1,0,31),s::lengthX,
               s::stripY+(s::stripH-controls::length.h)/2);
        drawTrace(r,v,s::traceX,s::traceY,s::traceW,s::traceH);
        drawTransport(r,compactHeader.transport,button,focus,v.steps,freshPlate);
    }

    // Compact palette-indexed sparse representation of stormRim rows 1..31 (the 31 rows overlapping thorn::storm).
    // Rows 0 (footerTop) and 32 (footerBottom-1) sit on constant bg and are painted only on full/surface-change frames.
    struct StormRimCache
    {
        struct BlendEntry { uint32_t preRB; uint16_t preG; uint8_t b, pad; };
        struct PxRef { uint8_t col, pal; };
        static constexpr int innerRows = controls::stormRim.h - 2;
        static_assert(innerRows == thorn::storm.h);

        bool overflow = false;
        uint8_t opqPalCount = 0;
        uint8_t bldPalCount = 0;
        uint16_t opqRowEnd[innerRows] {};
        uint16_t bldRowEnd[innerRows] {};
        Ink opqPal[80] {};
        BlendEntry bldPal[128] {};
        PxRef opqPx[128] {};
        PxRef bldPx[512] {};

        StormRimCache()
        {
            const auto* src = slink_sp16_controls + controls::stormRim.offset + controls::stormRim.w;
            uint16_t oCount = 0, bCount = 0;
            for (int r = 0; r < innerRows; ++r)
            {
                const int row = r + 1;
                const int c0 = controls::stormRimClear[row][0];
                const int c1 = controls::stormRimClear[row][1];
                auto addRange = [&](int first, int end) {
                    for (int col = first; col < end; ++col)
                    {
                        const Ink color = src[col];
                        const unsigned alpha = color >> 24;
                        if (alpha == 0) continue;
                        if (alpha == 255)
                        {
                            addOpaque(uint8_t(col), color, oCount);
                            continue;
                        }
                        const unsigned a = ((alpha + 8u) * 241u) >> 12;
                        if (a == 0) continue;
                        if (a == 15)
                        {
                            addOpaque(uint8_t(col), color | 0xff000000u, oCount);
                            continue;
                        }
                        const uint32_t preRB = (color & 0x00ff00ffu) * a + 0x00080008u;
                        const uint16_t preG = uint16_t(((color >> 8) & 255u) * a + 8u);
                        const uint8_t b = uint8_t(15u - a);
                        int idx = -1;
                        for (int i = 0; i < bldPalCount; ++i)
                            if (bldPal[i].preRB == preRB && bldPal[i].preG == preG && bldPal[i].b == b)
                            { idx = i; break; }
                        if (idx < 0)
                        {
                            if (bldPalCount < std::size(bldPal))
                            {
                                idx = bldPalCount++;
                                bldPal[idx] = {preRB, preG, b, 0};
                            }
                            else { overflow = true; continue; }
                        }
                        if (bCount < std::size(bldPx))
                            bldPx[bCount++] = {uint8_t(col), uint8_t(idx)};
                        else
                            overflow = true;
                    }
                };
                addRange(0, c0);
                addRange(c1, controls::stormRim.w);
                opqRowEnd[r] = oCount;
                bldRowEnd[r] = bCount;
                src += controls::stormRim.w;
            }
        }

    private:
        void addOpaque(uint8_t col, Ink color, uint16_t& oCount)
        {
            int idx = -1;
            for (int i = 0; i < opqPalCount; ++i)
                if (opqPal[i] == color) { idx = i; break; }
            if (idx < 0)
            {
                if (opqPalCount < std::size(opqPal))
                {
                    idx = opqPalCount++;
                    opqPal[idx] = color;
                }
                else { overflow = true; return; }
            }
            if (oCount < std::size(opqPx))
                opqPx[oCount++] = {col, uint8_t(idx)};
            else
                overflow = true;
        }
    };

    static void drawStormBorderRow(Ink* __restrict dst, int rimRow)
    {
        const auto* src = slink_sp16_controls + controls::stormRim.offset + rimRow * controls::stormRim.w;
        const int c0 = controls::stormRimClear[rimRow][0];
        const int c1 = controls::stormRimClear[rimRow][1];
        auto paint = [&](int first, int end) {
            for (int col = first; col < end; ++col)
            {
                const Ink color = src[col];
                const unsigned alpha = color >> 24;
                if (alpha == 0) continue;
                if (alpha == 255) { dst[col] = color; continue; }
                const unsigned a = ((alpha + 8u) * 241u) >> 12;
                if (a == 0) continue;
                if (a == 15) { dst[col] = color | 0xff000000u; continue; }
                const uint32_t b = 15u - a;
                const Ink d = dst[col];
                const uint32_t rb = (color & 0x00ff00ffu) * a + 0x00080008u + (d & 0x00ff00ffu) * b;
                const uint32_t g  = ((color >> 8) & 255u) * a + 8u + ((d >> 8) & 255u) * b;
                dst[col] = 0xff000000u
                         | (((rb * 17u + ((rb >> 4) & 0x00ff00ffu)) >> 8) & 0x00ff00ffu)
                         | ((g * 17u + (g >> 4)) & 0xff00u);
            }
        };
        paint(0, c0);
        paint(c1, controls::stormRim.w);
    }

    // Fast RLE repeat-run fill: 8px/4px NEON + explicit 0..3 scalar tail so GCC never auto-vectorizes the tail.
    [[gnu::always_inline]] static inline Ink* fillRepeat(Ink* __restrict dst, uint32_t len, Ink color)
    {
#if defined(TBMPC_SP16) && defined(__ARM_NEON)
        if (len >= 4u)
        {
            const uint32x4_t v = vdupq_n_u32(color);
            Ink* const end8 = dst + (len & ~7u);
            while (dst < end8)
            {
                vst1q_u32(dst, v);
                vst1q_u32(dst + 4, v);
                dst += 8;
            }
            if (len & 4u)
            {
                vst1q_u32(dst, v);
                dst += 4;
            }
            len &= 3u;
        }
        if (len)
        {
            dst[0] = color;
            if (len > 1u) dst[1] = color;
            if (len > 2u) dst[2] = color;
            dst += len;
        }
        return dst;
#else
        for (uint32_t i = 0; i < len; ++i) dst[i] = color;
        return dst + len;
#endif
    }

    // Fast RLE literal-run decode: 12-insn Thumb-2 strd 4px loop + explicit 0..3 tail.
    [[gnu::always_inline]] static inline Ink* decodeLiteral(Ink* __restrict dst, const unsigned char* __restrict src,
                                                            const uint32_t* __restrict palette, uint32_t len)
    {
        if (len >= 4u)
        {
            uint32_t blocks = len >> 2;
#if defined(TBMPC_SP16) && defined(__thumb2__)
            uint32_t t0, t1, t2, t3;
            asm volatile (
                "1:\n\t"
                "ldrb %[t0], [%[src]], #4\n\t"
                "ldrb %[t1], [%[src], #-3]\n\t"
                "ldrb %[t2], [%[src], #-2]\n\t"
                "ldrb %[t3], [%[src], #-1]\n\t"
                "ldr  %[t0], [%[pal], %[t0], lsl #2]\n\t"
                "ldr  %[t1], [%[pal], %[t1], lsl #2]\n\t"
                "ldr  %[t2], [%[pal], %[t2], lsl #2]\n\t"
                "ldr  %[t3], [%[pal], %[t3], lsl #2]\n\t"
                "strd %[t0], %[t1], [%[dst]], #8\n\t"
                "strd %[t2], %[t3], [%[dst]], #8\n\t"
                "subs %[cnt], %[cnt], #1\n\t"
                "bne  1b\n\t"
                : [dst] "+r" (dst), [src] "+r" (src), [cnt] "+r" (blocks),
                  [t0] "=&r" (t0), [t1] "=&r" (t1), [t2] "=&r" (t2), [t3] "=&r" (t3)
                : [pal] "r" (palette)
                : "cc", "memory"
            );
#else
            do
            {
                const Ink p0 = palette[src[0]];
                const Ink p1 = palette[src[1]];
                const Ink p2 = palette[src[2]];
                const Ink p3 = palette[src[3]];
                dst[0] = p0;
                dst[1] = p1;
                dst[2] = p2;
                dst[3] = p3;
                src += 4;
                dst += 4;
            } while (--blocks);
#endif
        }
        const uint32_t rem = len & 3u;
        if (rem)
        {
            dst[0] = palette[src[0]];
            if (rem > 1u) dst[1] = palette[src[1]];
            if (rem > 2u) dst[2] = palette[src[2]];
            dst += rem;
        }
        return dst;
    }

    // Decode thorn::storm and fuse stormRim rows 1..31 onto each framebuffer row while hot in L1D.
    [[gnu::noinline]] static void drawStormAndRim(const Raster& r, int frame, bool paintBorder)
    {
        static const StormRimCache cache;
        if (cache.overflow)
        {
            image(r, thorn::storm, frame, stormX, footerTop + 1);
            r.tile(controls::stormRim, 0, stormX, footerTop, controls::stormRimClear);
            return;
        }
        if (paintBorder)
        {
            drawStormBorderRow(r.px + footerTop * r.w + stormX, 0);
            drawStormBorderRow(r.px + (footerBottom - 1) * r.w + stormX, controls::stormRim.h - 1);
        }
        const auto* data = slink_sp16_thorn_bank + thorn::storm.offsets[frame];
        const auto* palette = reinterpret_cast<const uint32_t*>(
            thorn::storm.paletteOffset ? slink_sp16_thorn_bank + thorn::storm.paletteOffset : data);
        if (!thorn::storm.paletteOffset) data += 1024;
        const int w = thorn::storm.w;
        const int stride = r.w;
        Ink* rowDest = r.px + (footerTop + 1) * stride + stormX;
        uint16_t oIdx = 0, bIdx = 0;
        for (int row = 0; row < thorn::storm.h; ++row, rowDest += stride)
        {
            Ink* __restrict dst = rowDest;
            Ink* const rowEndPtr = dst + w;
            while (dst < rowEndPtr)
            {
                const uint32_t code = *data++;
                const uint32_t len = (code & 127u) + 1u;
                if (code & 128u)
                {
                    dst = fillRepeat(dst, len, palette[*data++]);
                }
                else
                {
                    dst = decodeLiteral(dst, data, palette, len);
                    data += len;
                }
            }
            const uint16_t oEnd = cache.opqRowEnd[row];
            for (; oIdx < oEnd; ++oIdx)
            {
                const auto p = cache.opqPx[oIdx];
                rowDest[p.col] = cache.opqPal[p.pal];
            }
            const uint16_t bEnd = cache.bldRowEnd[row];
            for (; bIdx < bEnd; ++bIdx)
            {
                const auto ref = cache.bldPx[bIdx];
                const auto& e = cache.bldPal[ref.pal];
                const Ink d = rowDest[ref.col];
                const uint32_t b = e.b;
                const uint32_t rb = e.preRB + (d & 0x00ff00ffu) * b;
                const uint32_t g  = uint32_t(e.preG) + ((d >> 8) & 255u) * b;
                rowDest[ref.col] = 0xff000000u
                                 | (((rb * 17u + ((rb >> 4) & 0x00ff00ffu)) >> 8) & 0x00ff00ffu)
                                 | ((g * 17u + (g >> 4)) & 0xff00u);
            }
        }
    }

    // Decode one opaque RLE row of width `imgW`, writing only columns [cropX, cropX + cropW) into `out[0..cropW-1]`.
    [[gnu::noinline]] static const unsigned char* decodeOpaqueRowSlice(const unsigned char* __restrict data,
                                                                       const uint32_t* __restrict palette,
                                                                       int imgW, int cropX, int cropW, Ink* __restrict out)
    {
        const int cropEnd = cropX + cropW;
        for (int col = 0; col < imgW;)
        {
            const uint32_t code = *data++;
            const int len = int(code & 127u) + 1;
            const bool repeat = (code & 128u) != 0;
            const int end = col + len;
            if (end > cropX)
            {
                const int lo = col > cropX ? col : cropX;
                const int hi = end < cropEnd ? end : cropEnd;
                const uint32_t n = uint32_t(hi - lo);
                Ink* __restrict dst = out + (lo - cropX);
                if (repeat)
                    fillRepeat(dst, n, palette[*data]);
                else
                    decodeLiteral(dst, data + (lo - col), palette, n);
            }
            data += repeat ? 1 : len;
            col = end;
            if (col >= cropEnd)
            {
                while (col < imgW)
                {
                    const uint32_t c = *data++;
                    const int l = int(c & 127u) + 1;
                    data += (c & 128u) ? 1 : l;
                    col += l;
                }
                break;
            }
        }
        return data;
    }

    [[gnu::noinline]] void drawCompactCrest(const Raster& r,int frame)
    {
        namespace s=compactStrip;
        static_assert(!thorn::crest.alpha && s::crestSourceW == 3 * s::crest.w && thorn::crest.h == 3 * s::crest.h);
        const auto* data = slink_sp16_thorn_bank + thorn::crest.offsets[frame];
        const auto* palette = reinterpret_cast<const uint32_t*>(
            thorn::crest.paletteOffset ? slink_sp16_thorn_bank + thorn::crest.paletteOffset : data);
        if (!thorn::crest.paletteOffset) data += 1024;
        // Stream 3 cropped rows at a time (2,988 B in L1D instead of a 119.5 KiB full-frame buffer)
        // and reduce each exact 3x3 block using ((sum + 4) * 3641) >> 15 == (sum + 4) / 9 for 0..2295.
        Ink strip[3][s::crestSourceW];
#if defined(TBMPC_SP16) && defined(__ARM_NEON)
        const uint16x8_t vFour = vdupq_n_u16(4);
        const uint32x2_t vAlpha = vdup_n_u32(0xff000000u);
#endif
        for (int y = 0; y < s::crest.h; ++y)
        {
            data = decodeOpaqueRowSlice(data, palette, thorn::crest.w, s::crestSourceX, s::crestSourceW, strip[0]);
            data = decodeOpaqueRowSlice(data, palette, thorn::crest.w, s::crestSourceX, s::crestSourceW, strip[1]);
            data = decodeOpaqueRowSlice(data, palette, thorn::crest.w, s::crestSourceX, s::crestSourceW, strip[2]);
            Ink* dest = r.px + (s::crest.y + y) * r.w + s::crest.x;
            int x = 0;
#if defined(TBMPC_SP16) && defined(__ARM_NEON)
            for (; x + 2 <= s::crest.w; x += 2)
            {
                const int sx = 3 * x;
                const uint32x2x3_t a0 = vld3_u32(strip[0] + sx);
                const uint32x2x3_t a1 = vld3_u32(strip[1] + sx);
                const uint32x2x3_t a2 = vld3_u32(strip[2] + sx);
                uint16x8_t sum = vaddl_u8(vreinterpret_u8_u32(a0.val[0]), vreinterpret_u8_u32(a0.val[1]));
                sum = vaddw_u8(sum, vreinterpret_u8_u32(a0.val[2]));
                sum = vaddw_u8(sum, vreinterpret_u8_u32(a1.val[0]));
                sum = vaddw_u8(sum, vreinterpret_u8_u32(a1.val[1]));
                sum = vaddw_u8(sum, vreinterpret_u8_u32(a1.val[2]));
                sum = vaddw_u8(sum, vreinterpret_u8_u32(a2.val[0]));
                sum = vaddw_u8(sum, vreinterpret_u8_u32(a2.val[1]));
                sum = vaddw_u8(sum, vreinterpret_u8_u32(a2.val[2]));
                const int16x8_t rounded = vreinterpretq_s16_u16(vaddq_u16(sum, vFour));
                const int16x8_t quot = vqdmulhq_n_s16(rounded, 3641);
                const uint32x2_t packed = vorr_u32(vreinterpret_u32_u8(vmovn_u16(vreinterpretq_u16_s16(quot))), vAlpha);
                vst1_u32(dest + x, packed);
            }
#endif
            for (; x < s::crest.w; ++x)
            {
                const int sx = 3 * x;
                const Ink* r0 = strip[0] + sx;
                const Ink* r1 = strip[1] + sx;
                const Ink* r2 = strip[2] + sx;
                const uint32_t rb = (r0[0] & 0x00ff00ffu) + (r0[1] & 0x00ff00ffu) + (r0[2] & 0x00ff00ffu)
                                  + (r1[0] & 0x00ff00ffu) + (r1[1] & 0x00ff00ffu) + (r1[2] & 0x00ff00ffu)
                                  + (r2[0] & 0x00ff00ffu) + (r2[1] & 0x00ff00ffu) + (r2[2] & 0x00ff00ffu);
                const uint32_t g  = (r0[0] & 0x0000ff00u) + (r0[1] & 0x0000ff00u) + (r0[2] & 0x0000ff00u)
                                  + (r1[0] & 0x0000ff00u) + (r1[1] & 0x0000ff00u) + (r1[2] & 0x0000ff00u)
                                  + (r2[0] & 0x0000ff00u) + (r2[1] & 0x0000ff00u) + (r2[2] & 0x0000ff00u);
                const unsigned rr = (((rb >> 16) + 4u) * 3641u) >> 15;
                const unsigned gg = (((g >> 8)   + 4u) * 3641u) >> 15;
                const unsigned bb = (((rb & 0xffffu) + 4u) * 3641u) >> 15;
                dest[x] = 0xff000000u | (rr << 16) | (gg << 8) | bb;
            }
        }
        // A one-pixel swept bezel trims the corners, the way the footer storm fills its aperture.
        r.key(s::crest.x,s::crest.y,s::crest.w,s::crest.h,slink::keys::Face::window,bg,1,false);
    }

    // clearDistance drops resampled pixels still near the card fill (16,16,27), so a mark can sit on a key.
    static void drawAreaBytes(const Raster& r,const unsigned char* srcBytes,int srcStride,int sx,int sy,int sw,int sh,
                              int dx,int dy,int dw,int dh,int clearDistance=0)
    {
        const unsigned weightTotal=unsigned(sw)*unsigned(sh);
        for (int y=0; y<dh; ++y)
        {
            const int yLo=y*sh, yHi=(y+1)*sh;
            const int iy0=yLo/dh, iy1=std::min(sh,(yHi+dh-1)/dh);
            Ink* dest=r.px+(dy+y)*r.w+dx;
            for (int x=0; x<dw; ++x)
            {
                const int xLo=x*sw, xHi=(x+1)*sw;
                const int ix0=xLo/dw, ix1=std::min(sw,(xHi+dw-1)/dw);
                unsigned red=0, green=0, blue=0;
                for (int iy=iy0; iy<iy1; ++iy)
                {
                    const unsigned wy=unsigned(std::min((iy+1)*dh,yHi)-std::max(iy*dh,yLo));
                    const unsigned char* row=srcBytes+4*((sy+iy)*srcStride+sx);
                    for (int ix=ix0; ix<ix1; ++ix)
                    {
                        const unsigned wx=unsigned(std::min((ix+1)*dw,xHi)-std::max(ix*dw,xLo));
                        const unsigned wt=wx*wy;
                        Ink c=0;
                        std::memcpy(&c,row+4*ix,sizeof(c));
                        red+=((c>>16)&255)*wt; green+=((c>>8)&255)*wt; blue+=(c&255)*wt;
                    }
                }
                const unsigned rr=(red+weightTotal/2)/weightTotal;
                const unsigned gg=(green+weightTotal/2)/weightTotal;
                const unsigned bb=(blue+weightTotal/2)/weightTotal;
                if (clearDistance && std::abs(int(rr)-16)+std::abs(int(gg)-16)+std::abs(int(bb)-27) <= clearDistance)
                    continue;
                dest[x]=0xff000000u|(rr<<16)|(gg<<8)|bb;
            }
        }
    }

    // An opaque baked frame at 1/2 size: stream two rows at a time in L1D and average each 2x2 block, rounded.
    [[gnu::noinline]] static void drawReduced2(const Raster& r,const thorn::Images& img,int frame,const ActionButton& to)
    {
        const auto* data = slink_sp16_thorn_bank + img.offsets[frame];
        const auto* palette = reinterpret_cast<const uint32_t*>(
            img.paletteOffset ? slink_sp16_thorn_bank + img.paletteOffset : data);
        if (!img.paletteOffset) data += 1024;
        Ink strip[2][2 * compactStrip::face.w];
#if defined(TBMPC_SP16) && defined(__ARM_NEON)
        const uint32x2_t vAlpha = vdup_n_u32(0xff000000u);
#endif
        for (int y = 0; y < to.h; ++y)
        {
            data = decodeOpaqueRowSlice(data, palette, img.w, 0, 2 * to.w, strip[0]);
            data = decodeOpaqueRowSlice(data, palette, img.w, 0, 2 * to.w, strip[1]);
            Ink* dest = r.px + (to.y + y) * r.w + to.x;
            int x = 0;
#if defined(TBMPC_SP16) && defined(__ARM_NEON)
            for (; x + 2 <= to.w; x += 2)
            {
                const uint32x2x2_t a0 = vld2_u32(strip[0] + 2 * x);
                const uint32x2x2_t a1 = vld2_u32(strip[1] + 2 * x);
                uint16x8_t sum = vaddl_u8(vreinterpret_u8_u32(a0.val[0]), vreinterpret_u8_u32(a0.val[1]));
                sum = vaddw_u8(sum, vreinterpret_u8_u32(a1.val[0]));
                sum = vaddw_u8(sum, vreinterpret_u8_u32(a1.val[1]));
                const uint32x2_t packed = vorr_u32(vreinterpret_u32_u8(vrshrn_n_u16(sum, 2)), vAlpha);
                vst1_u32(dest + x, packed);
            }
#endif
            for (; x < to.w; ++x)
            {
                const Ink c0 = strip[0][2 * x], c1 = strip[0][2 * x + 1];
                const Ink c2 = strip[1][2 * x], c3 = strip[1][2 * x + 1];
                const uint32_t rb = (c0 & 0x00ff00ffu) + (c1 & 0x00ff00ffu)
                                  + (c2 & 0x00ff00ffu) + (c3 & 0x00ff00ffu) + 0x00020002u;
                const uint32_t g  = (c0 & 0x0000ff00u) + (c1 & 0x0000ff00u)
                                  + (c2 & 0x0000ff00u) + (c3 & 0x0000ff00u) + 0x00000200u;
                dest[x] = 0xff000000u | ((rb >> 2) & 0x00ff00ffu) | ((g >> 2) & 0x0000ff00u);
            }
        }
    }
    static_assert(!thorn::face.alpha && 2*compactStrip::face.w <= thorn::face.w && 2*compactStrip::face.h <= thorn::face.h);
    static_assert(!thorn::crest.alpha && compactStrip::crestSourceX+compactStrip::crestSourceW <= thorn::crest.w);
    static_assert(compactStrip::stepPlate.y <= compactHeader.transport.y &&
                  compactStrip::stepPlate.y + compactStrip::stepPlate.h ==
                      compactHeader.transport.y + compactHeader.transport.h);

    // The baked plate row under a score row. Without the artwork the rows above the pitch rail move up
    // and the rail's rows stretch over the height the header gave up.
    int scoreSource(int y) const
    {
        namespace row=thorn::scoreRow;
        if (y<pitchTop()) return y+lift();
        if (y>=row::note) return y;
        return row::pitch+(y-pitchTop())*(row::note-row::pitch)/(row::note-pitchTop());
    }
    // Restore only score backdrop regions NOT overwritten by drawLane, drawPitchRail, noteKey, or drawSwitches.
    void restoreScoreFull(const Raster& r) const
    {
        namespace row = thorn::scoreRow;
        const auto* plate = slink_sp16_thorn_bank + thorn::backdropOffsets[0];
        const int laneTop = 102 - lift();
        const int laneEndX = gridLeft + controls::lane.w;
        const int pTop = pitchTop();
        const int railEndX = columnX(15) + 42;
        auto copySpan = [&](int y, int srcY, int x, int w) {
            std::memcpy(r.px + y * r.w + x, plate + 4 * (srcY * thorn::backdrop.w + x - scoreShift), 4 * w);
        };
        for (int y = bodyTop - lift(); y < tabTop; ++y)
        {
            const int srcY = scoreSource(y);
            if (y < laneTop || y >= 102 + controls::lane.h)
            {
                copySpan(y, srcY, scoreShift, 780 - scoreShift);
                continue;
            }
            copySpan(y, srcY, scoreShift, gridLeft - scoreShift);
            if (y < pTop || y == row::gate - 1 || y >= row::end)
            {
                copySpan(y, srcY, laneEndX, 780 - laneEndX);
            }
            else if (y < row::note)
            {
                copySpan(y, srcY, railEndX, 780 - railEndX);
            }
            else
            {
                for (int i = 0; i < 15; ++i)
                {
                    const int gx = columnX(i) + 42;
                    const int gw = columnX(i + 1) - gx;
                    if (gw > 0) copySpan(y, srcY, gx, gw);
                }
                copySpan(y, srcY, railEndX, 780 - railEndX);
            }
        }
    }

    void restoreScoreCol(const Raster& r, int x, int w) const
    {
        namespace row = thorn::scoreRow;
        const auto* plate = slink_sp16_thorn_bank + thorn::backdropOffsets[0];
        auto copyRow = [&](int y) {
            std::memcpy(r.px + y * r.w + x, plate + 4 * (scoreSource(y) * thorn::backdrop.w + x - scoreShift), 4 * w);
        };
        for (int y = bodyTop - lift(); y < pitchTop(); ++y) copyRow(y);
        copyRow(row::gate - 1);
        for (int y = row::end; y < tabTop; ++y) copyRow(y);
    }

    // The lane captions. Without the artwork the STEP caption moves up and the PITCH cell grows,
    // its caption centred and its plain rows repeated.
    void drawLane(const Raster& r) const
    {
        constexpr auto& lane=controls::lane;
        static_assert(lane.opaque, "the lane rows are copied");
        constexpr int top=102, pitchRow=21, captionRows=16, noteRow=41;
        static_assert(top+pitchRow==thorn::scoreRow::pitch && top+noteRow==thorn::scoreRow::note);
        if (!compact)
        {
            r.tile(lane,0,gridLeft,top);
            return;
        }
        const auto* source=slink_sp16_controls+lane.offset;
        const auto row=[&](int from,int y) {
            std::memcpy(r.px+y*r.w+gridLeft,source+from*lane.w,lane.w*sizeof(Ink));
        };
        for (int i=0; i<pitchRow; ++i) row(i,top-lift()+i);
        const int before=lift()/2, after=lift()-before;
        for (int o=0; o<noteRow-pitchRow+lift(); ++o)
        {
            int from=pitchRow+16+(o-before-captionRows-after);
            if (o<before) from=pitchRow;
            else if (o<before+captionRows) from=pitchRow+o-before;
            else if (o<before+captionRows+after) from=pitchRow+3;
            row(from,top+pitchRow-lift()+o);
        }
        for (int i=noteRow; i<lane.h; ++i) row(i,top+i);
    }

    void drawTransport(const Raster& r,const ActionButton& t,int mode,int focus,int steps,bool freshPlate)
    {
        if (freshPlate || lastTransport != mode)
        {
            if (!freshPlate && compact) r.box(t.x,t.y,t.w,t.h,bg);
            else if (!freshPlate) restore(r,t.x,t.y,t.w,t.h);
            r.tile(controls::transport,mode,t.x,t.y);
            if (compact)
            {
                // The baked transport tile sits on the full-art Step card; trim its outer purple corners on bg.
                static constexpr uint8_t trim[29][2] = {
                    {6,14},{4,12},{2,10},{2,9},{1,7},{1,6},{0,4},{0,3},{0,2},{0,1},{0,1},{0,1},
                    {0,0},{0,0},{0,0},{0,0},{0,0},{0,0},
                    {1,0},{1,0},{2,0},{3,0},{4,0},{6,1},{7,1},{8,1},{10,2},{12,3},{14,5}
                };
                for (int j=0; j<t.h; ++j)
                {
                    if (trim[j][0]) r.box(t.x,t.y+j,trim[j][0],1,bg);
                    if (trim[j][1]) r.box(t.x+t.w-trim[j][1],t.y+j,trim[j][1],1,bg);
                }
            }
            for (int y=0; y<2; ++y)
                std::copy_n(r.px+(t.y+22+y)*r.w+t.x,t.w,transportUnderlay[y].begin());
            lastTransport = mode;
        }
        else
            for (int y=0; y<2; ++y)
                std::copy_n(transportUnderlay[y].begin(),t.w,r.px+(t.y+22+y)*r.w+t.x);
        const int slot=focus%16;
        const int visible=std::min(16,steps-(focus/16)*16);
        for (int i=0; i<visible; ++i)
        {
            const int x=t.x+14+(i*372+(i/4)*92+50)/100;
            if (i==slot) r.box(x,t.y+22,3,2,0xffd6ddff);
            else if (i<slot && (mode==1 || mode==2)) r.box(x,t.y+23,3,1,0xff8f9edc);
        }
    }

    static void restore(const Raster& r,int x,int y,int w,int h,int shiftX=0)
    {
        const auto* plate = slink_sp16_thorn_bank+thorn::backdropOffsets[0];
        for (int row=y; row<y+h; ++row)
            std::memcpy(r.px+row*r.w+x,plate+4*(row*thorn::backdrop.w+x-shiftX),4*w);
    }

    void drawPitchRail(const Raster& r,const PatternView& v,int offset,int count,int col,int first,int last) const
    {
        const int top=pitchTop(), bottom=thorn::scoreRow::note;
        const int clipLeft=columnX(first), clipRight=columnX(last-1)+41;
        r.box(clipLeft,top,clipRight-clipLeft+1,bottom-top,0xff0b0b19);
        const int end = std::min(count,last);
        if (first>=end) return;
        const auto limits=std::minmax_element(v.pitch,v.pitch+v.steps);
        const int span=std::max(128,int(*limits.second)-int(*limits.first));
        const int mid=(top+bottom)/2;
        const auto pitchY = [&](int i) {
            return bottom-4-(int(v.pitch[offset+i])-*limits.first)*(bottom-top-8)/span;
        };
        const auto link = [&](int from) {
            if (((v.slides>>(offset+from))&1u)==0) return;
            const int x0=columnX(from)+37, x1=columnX(from+1)+4;
            const int y0=pitchY(from), y1=pitchY(from+1);
            const auto at = [&](int x) {
                const double t=double(x-x0)/(x1-x0);
                return y0+(y1-y0)*t*t*(3-2*t);
            };
            const int start=std::max(x0,clipLeft), stop=std::min(x1,clipRight);
            double previous=at(std::max(x0,start-1));
            for (int x=start; x<=stop; ++x)
            {
                const double y=at(x);
                r.trace(x,previous,y,0xffb69ce8,10);
                previous=y;
            }
        };
        for (int i=first; i<end; ++i)
        {
            const int step=offset+i, x=columnX(i), y=pitchY(i), left=x+4, right=x+37;
            const bool focus=i==col, gated=(v.gates>>step)&1u;
            const Ink edge=focus ? 0xffe1edff : 0xffb0c8ff;
            if (focus) r.box(x,top,42,bottom-top-1,0xff22223f);
            r.box(x,mid,42,1,focus ? 0xff3a3658 : 0xff211e36);
            r.box(x,mid-1,1,3,0xff49415e);
            if (i%4==0) r.box(x,top,1,bottom-top-1,0xff514760);
            if (i>0) link(i-1);
            if (gated)
            {
                r.box(left,y+1,right-left-2,1,0xff51549a);
                r.box(left+1,y,right-left,1,edge);
                r.box(left+2,y-1,((v.accents>>step)&1u) ? 12 : 4,1,edge);
            }
            else
                for (int px=left; px<right; px+=5) r.box(px,y,3,1,0xff8886b0);
        }
        // Repaint the part of the next connector inside a dirty column.
        if (end < count) link(end-1);
    }

    void drawNotice(const Raster& r) const
    {
        constexpr int height=19;
        const int width=Raster::measure(notice,rave::small)+28;
        const int left=(columnX(0)+columnX(15)+42-width)/2;
        const int top=(pitchTop()+thorn::scoreRow::note-1-height)/2;
        r.key(left,top,width,height,slink::keys::Face::control);
        r.text(left+14,top+(height-rave::small.height)/2,notice,paper);
    }

    static void drawSwitches(const Raster& r,int x,uint32_t stepBit,const PatternView& v,bool focus)
    {
        namespace row=thorn::scoreRow;
        const int cx=x+21;
        const int gateY=(row::gate+row::accent)/2;
        // The three switches share one dark strip per step. Separators register across each beat.
        const Ink base=focus ? 0xff20203c : 0xff100e1c;
        r.box(x,row::gate,42,row::end-row::gate,base);
        for (int y : {row::gate,row::accent,row::slide})
        {
            r.box(x,y,42,1,focus ? 0xff695d94 : 0xff342c46);
            r.box(x,y,1,3,focus ? steel : 0xff574d6d);
        }
        if (!stepBit) return;

        // The gate is a square wave, low for rests and high between its two contacts.
        const Ink gateInk=focus ? paper : steel;
        r.box(cx-15,gateY+3,30,1,(v.gates&stepBit) ? 0xff484361 : 0xff696078);
        if (v.gates&stepBit)
        {
            r.box(cx-9,gateY-4,1,8,gateInk);
            r.box(cx-8,gateY-4,16,2,gateInk);
            r.box(cx+8,gateY-4,1,8,gateInk);
        }
        else
            r.box(cx-1,gateY+2,3,2,0xff9b92b4);

        const int state=focus ? 2 : 0;
        r.tile(controls::accentMark,state+bool(v.accents&stepBit),x+6,row::accent+4);
        r.tile(controls::slideMark,state+bool(v.slides&stepBit),x+6,row::slide+3);
    }

    void drawScore(const Raster& r,const PatternView& v,int offset,int count,int col,int first,int last) const
    {
        namespace row=thorn::scoreRow;
        if (col>=first && col<last && col<count)
        {
            // The selected cap moves up with the score; only the cap rows and the 1px gap above switches survive.
            image(r,thorn::selected,0,columnX(col),stepTop(),0,row::pitch-row::step);
            image(r,thorn::selected,0,columnX(col),row::step,row::gate-1-row::step,row::gate-row::step);
        }
        drawPitchRail(r,v,offset,count,col,first,last);
        for (int i=first; i<last; ++i)
        {
            const int index=offset+i, x=columnX(i);
            const bool active=i==col && i<count;
            // The original numbered cap and its downbeat slash come from the restored plate.
            r.tile(controls::noteKey,active ? 1 : 0,x,row::note);
            drawSwitches(r,x,i<count ? (1u<<index) : 0u,v,active);
            if (i>=count) continue;
            r.tile(controls::stepNumber,index,x,stepTop());
            pitchLabel(r,v.pitch[index],x,(row::note+row::gate-thorn::pitch.h)/2);
        }
    }

    // Each scanline is packet encoded. A group may share a palette across its frames.
    // Rows [rowBegin, rowEnd) of a frame, each at y plus its row.
    [[gnu::noinline]] static void decodeOpaque(const Raster& r,const thorn::Images& img,int frame,int x,int y,int rowBegin,int rowEnd)
    {
        const auto* data = slink_sp16_thorn_bank + img.offsets[frame];
        const auto* palette = reinterpret_cast<const uint32_t*>(
            img.paletteOffset ? slink_sp16_thorn_bank + img.paletteOffset : data);
        if (!img.paletteOffset) data += 1024;
        const int firstRow = std::max(rowBegin, -y);
        for (int row = 0; row < firstRow; ++row)
            for (int col = 0; col < img.w;)
            {
                const int code = *data++, len = (code & 127) + 1;
                data += (code & 128) ? 1 : len;
                col += len;
            }
        const int w = img.w;
        const int stride = r.w;
        Ink* rowDest = r.px + (firstRow + y) * stride + x;
        for (int row = firstRow; row < rowEnd; ++row, rowDest += stride)
        {
            Ink* __restrict dst = rowDest;
            Ink* const rowEndPtr = dst + w;
            while (dst < rowEndPtr)
            {
                const uint32_t code = *data++;
                const uint32_t len = (code & 127u) + 1u;
                if (code & 128u)
                {
                    dst = fillRepeat(dst, len, palette[*data++]);
                }
                else
                {
                    dst = decodeLiteral(dst, data, palette, len);
                    data += len;
                }
            }
        }
    }

    [[gnu::noinline]] static void decodeAlpha(const Raster& r,const thorn::Images& img,int frame,int x,int y,int rowBegin,int rowEnd)
    {
        const auto* data = slink_sp16_thorn_bank + img.offsets[frame];
        const auto* palette = reinterpret_cast<const uint32_t*>(
            img.paletteOffset ? slink_sp16_thorn_bank + img.paletteOffset : data);
        if (!img.paletteOffset) data += 1024;
        const int firstRow = std::max(rowBegin, -y);
        for (int row = 0; row < firstRow; ++row)
            for (int col = 0; col < img.w;)
            {
                const int code = *data++, len = (code & 127) + 1;
                data += (code & 128) ? 1 : len;
                col += len;
            }
        const int w = img.w;
        const int stride = r.w;
        Ink* rowDest = r.px + (firstRow + y) * stride + x;
        for (int row = firstRow; row < rowEnd; ++row, rowDest += stride)
        {
            Ink* __restrict dst = rowDest;
            Ink* const rowEndPtr = dst + w;
            while (dst < rowEndPtr)
            {
                const uint32_t code = *data++;
                const uint32_t len = (code & 127u) + 1u;
                if (code & 128u)
                {
                    const Ink color = palette[*data++];
                    const unsigned alpha = color >> 24;
                    if (alpha == 0u)
                    {
                        dst += len;
                    }
                    else if (alpha == 255u)
                    {
                        dst = fillRepeat(dst, len, color);
                    }
                    else
                    {
                        const unsigned a4 = ((alpha + 8u) * 241u) >> 12;
                        const unsigned b = 15u - a4;
                        const uint32_t preRB = (color & 0x00ff00ffu) * a4 + 0x00080008u;
                        const uint32_t preG  = ((color >> 8) & 255u) * a4 + 8u;
                        Ink* const runEnd = dst + len;
                        do
                        {
                            const Ink d = *dst;
                            const uint32_t rb = preRB + (d & 0x00ff00ffu) * b;
                            const uint32_t g  = preG  + ((d >> 8) & 255u) * b;
                            *dst++ = 0xff000000u
                                   | (((rb * 17u + ((rb >> 4) & 0x00ff00ffu)) >> 8) & 0x00ff00ffu)
                                   | ((g * 17u + (g >> 4)) & 0xff00u);
                        } while (dst < runEnd);
                    }
                }
                else
                {
                    const unsigned char* __restrict src = data;
                    data += len;
                    Ink* const runEnd = dst + len;
                    do
                    {
                        const Ink color = palette[*src++];
                        const unsigned alpha = color >> 24;
                        if (alpha == 255u)
                            *dst = color;
                        else if (alpha)
                        {
                            const unsigned a4 = ((alpha + 8u) * 241u) >> 12;
                            const unsigned b = 15u - a4;
                            const Ink d = *dst;
                            const uint32_t rb = (color & 0x00ff00ffu) * a4 + (d & 0x00ff00ffu) * b + 0x00080008u;
                            const uint32_t g  = ((color >> 8) & 255u) * a4 + ((d >> 8) & 255u) * b + 8u;
                            *dst = 0xff000000u
                                 | (((rb * 17u + ((rb >> 4) & 0x00ff00ffu)) >> 8) & 0x00ff00ffu)
                                 | ((g * 17u + (g >> 4)) & 0xff00u);
                        }
                        ++dst;
                    } while (dst < runEnd);
                }
            }
        }
    }

    static void image(const Raster& r,const thorn::Images& img,int frame,int x,int y,int rowBegin=0,int rowEnd=-1)
    {
        if (rowEnd<0) rowEnd=img.h;
        if (img.alpha) decodeAlpha(r,img,frame,x,y,rowBegin,rowEnd);
        else decodeOpaque(r,img,frame,x,y,rowBegin,rowEnd);
    }
};
}
