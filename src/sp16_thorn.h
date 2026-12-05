// Shared Thorn Crown panel artwork. The sequencer owns all musical state.
#pragma once
#include "animation_phase.h"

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
    static void pitchLabel(const Raster& r, int cv, int x, int y)
    {
        image(r,thorn::pitch,pitchFrame(cv),x,y);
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
        const int camera=int(slink::motion::tick(cameraMs)%thorn::crest.count);
        const int storm=int(wallTick%thorn::storm.count);
        const int face=int(wallTick%thorn::face.count);

        if (updateHeader && compact) drawCompactHeader(r,seed);
        else if (updateHeader)
        {
            if (full) restore(r,0,0,780,bodyTop);
            else
            {
                // Leave the crest and smiley on the persistent surface.
                restore(r,0,0,186,bodyTop);
                restore(r,186,0,332,6);
                restore(r,186,96,332,bodyTop-96);
                restore(r,518,0,199,bodyTop);
                restore(r,faceX,faceBottom,780-faceX,bodyTop-faceBottom);
                restore(r,faceX+thorn::face.w,0,780-faceX-thorn::face.w,faceBottom);
            }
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
            fullScore |= offset != lastScoreOffset;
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
                restoreScore(r,scoreShift,780-scoreShift);
                drawLane(r);
                drawScore(r,v,offset,count,selection-offset,0,16);
            }
            else
            {
                for (int col=0; col<16; ++col)
                    if (columns & (1u<<col))
                    {
                        restoreScore(r,columnX(col),42);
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
            lastSelection=selection;
            lastPlayhead=playhead;
        }
        // Without the artwork the crown plays at a third of its size between the plates, and the smiley at half
        // size is the key that brings the art back. The strip repaints both when it is drawn again.
        const bool crestChanged = full || camera!=lastCamera || (compact && updateHeader);
        const bool faceChanged = full || face!=lastFace || (compact && updateHeader);
        const bool stormChanged = full || storm!=lastStorm;
        if (crestChanged && compact)
            drawReduced<compactStrip::crestReduction>(r,thorn::crest,camera,crestScratch.data(),compactStrip::crest);
        else if (crestChanged) image(r,thorn::crest,camera,186,6);
        if (faceChanged && compact) drawReduced<2>(r,thorn::face,face,faceScratch.data(),compactStrip::face);
        else if (faceChanged) image(r,thorn::face,face,faceX,faceY);
        if (stormChanged)
        {
            r.box(stormX,footerTop,thorn::storm.w,1,bg);
            r.box(stormX,footerBottom-1,thorn::storm.w,1,bg);
            image(r,thorn::storm,storm,stormX,footerTop+1);
            r.tile(controls::stormRim,0,stormX,footerTop,controls::stormRimClear);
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
    std::array<std::array<Ink,markerWidth>,markerHeight> markerUnderlay{};
    int lastScoreOffset=-1, lastSelection=-1, lastPlayhead=-1;

    int lastTransport = -1;
    std::array<std::array<Ink,transportButton.w>,2> transportUnderlay{};
    static_assert(compactHeader.transport.w == transportButton.w && compactHeader.transport.h == transportButton.h);
    std::array<Ink,thorn::face.w*thorn::face.h> faceScratch{};
    std::array<Ink,thorn::crest.w*thorn::crest.h> crestScratch{};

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

    // The strip that replaces the artwork: the seed, then the step, the transport, Regen and Edit.
    void drawCompactHeader(const Raster& r,int seed) const
    {
        namespace s=compactStrip;
        r.box(0,0,780,compactTop,bg);
        const auto& plate=s::seedPlate;
        r.plate(plate.x,plate.y,plate.w,plate.h,0xff15151f,0xff0d0d17,0xff8d97b2);
        r.tile(controls::seedTitle,0,14,11);
        for (int i=0; i<4; ++i)
            r.tile(controls::hexDigit,(unsigned(seed) >> ((3-i)*4)) & 15,s::seedDigitsX+11*i,6);
        for (int i=0; i<16; ++i)
            r.box(s::seedBarsX+i*9/2,7,((seed>>i)&1)?3:1,20,i%6?0xff919fbe:0xffced7ff);
        r.tile(controls::regen,0,compactHeader.regen.x,compactHeader.regen.y);
    }

    void drawCompactStep(const Raster& r,const PatternView& v,int button,bool freshPlate)
    {
        namespace s=compactStrip;
        const auto& plate=s::stepPlate;
        r.plate(plate.x,plate.y,plate.w,plate.h,0xff24193a,0xff1b142a,0xff7a6d95);
        const int focus=focusStep(v);
        r.tile(controls::stepTitle,0,s::stepTitleX,11);
        r.tile(controls::stepNumber,std::clamp(focus,0,31),s::stepNumberX,7);
        r.tile(controls::length,std::clamp(int(v.steps)-1,0,31),s::lengthX,14);
        drawTrace(r,v,s::traceX,s::traceY,s::traceW,s::traceH);
        drawTransport(r,compactHeader.transport,button,focus,v.steps,freshPlate);
    }

    // An opaque baked frame at 1/n size: each output pixel averages an n x n block, rounded. The frame is
    // decoded whole into scratch (img.w x img.h) first; n is a constant, so the division is a multiply.
    template <int n>
    static void drawReduced(const Raster& r,const thorn::Images& img,int frame,Ink* scratch,const ActionButton& to)
    {
        image(Raster{scratch,img.w,img.h},img,frame,0,0);
        for (int y=0; y<to.h; ++y)
        {
            const Ink* source=scratch+n*y*img.w;
            Ink* dest=r.px+(to.y+y)*r.w+to.x;
            for (int x=0; x<to.w; ++x)
            {
                unsigned red=0, green=0, blue=0;
                for (int j=0; j<n; ++j)
                    for (int i=0; i<n; ++i)
                    {
                        const Ink c=source[j*img.w+n*x+i];
                        red+=(c>>16)&255; green+=(c>>8)&255; blue+=c&255;
                    }
                constexpr unsigned area=n*n;
                dest[x]=0xff000000u|((red+area/2)/area)<<16|((green+area/2)/area)<<8|((blue+area/2)/area);
            }
        }
    }
    static_assert(!thorn::face.alpha && 2*compactStrip::face.w <= thorn::face.w && 2*compactStrip::face.h <= thorn::face.h);
    static_assert(!thorn::crest.alpha && compactStrip::crestReduction*compactStrip::crest.w <= thorn::crest.w &&
                  compactStrip::crestReduction*compactStrip::crest.h <= thorn::crest.h);

    // The baked plate row under a score row. Without the artwork the rows above the pitch rail move up
    // and the rail's rows stretch over the height the header gave up.
    int scoreSource(int y) const
    {
        namespace row=thorn::scoreRow;
        if (y<pitchTop()) return y+lift();
        if (y>=row::note) return y;
        return row::pitch+(y-pitchTop())*(row::note-row::pitch)/(row::note-pitchTop());
    }
    void restoreScore(const Raster& r,int x,int w) const
    {
        const auto* plate = slink_sp16_thorn_bank+thorn::backdropOffsets[0];
        for (int y=bodyTop-lift(); y<tabTop; ++y)
            std::memcpy(r.px+y*r.w+x,plate+4*(scoreSource(y)*thorn::backdrop.w+x-scoreShift),4*w);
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
            // The selected cap moves up with the score; the rail paints over the column's rail rows.
            image(r,thorn::selected,0,columnX(col),stepTop(),0,row::pitch-row::step);
            image(r,thorn::selected,0,columnX(col),row::step,row::pitch-row::step);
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
    static void image(const Raster& r,const thorn::Images& img,int frame,int x,int y,int rowBegin=0,int rowEnd=-1)
    {
        if (rowEnd<0) rowEnd=img.h;
        const auto* data=slink_sp16_thorn_bank+img.offsets[frame];
        const auto* palette=reinterpret_cast<const uint32_t*>(
            img.paletteOffset ? slink_sp16_thorn_bank+img.paletteOffset : data);
        if (!img.paletteOffset) data+=1024;
        const int firstRow = std::max(rowBegin,-y);
        for (int row=0; row<firstRow; ++row)
            for (int col=0; col<img.w;)
            {
                const int code=*data++, len=(code&127)+1;
                data += (code&128) ? 1 : len;
                col += len;
            }
        for (int row=firstRow;row<rowEnd;++row)
        {
            auto* dest=r.px+(row+y)*r.w+x;
            for(int col=0;col<img.w;)
            {
                const int code=*data++,len=(code&127)+1;
                const bool repeat=(code&128)!=0;
                if (!img.alpha)
                {
                    if (repeat) std::fill_n(dest+col,len,palette[*data]);
                    else for (int i=0;i<len;++i) dest[col+i]=palette[data[i]];
                }
                else if (!repeat || (palette[*data]>>24)!=0)
                {
                    for (int i=0;i<len;++i)
                    {
                        const Ink color=palette[data[repeat?0:i]];
                        const unsigned alpha=color>>24;
                        if (alpha==255) dest[col+i]=color;
                        else if (alpha) r.blend(x+col+i,y+row,color,(alpha+8)/17);
                    }
                }
                data+=repeat?1:len;col+=len;
            }
        }
    }
};
}
