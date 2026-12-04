#include "panel_ui.h"
#include "../../src/sp16_graphics.h"
#include "../../src/pulse_keys.h"
#include "../assets/native-panel/index.h"
#include <cstdio>
#include <cstring>
#include <string_view>

#ifdef _WIN32
const uint32_t* desktopWordmark();
#else
extern "C" const uint32_t slink_desktop_wordmark[];
static const uint32_t* desktopWordmark() { return slink_desktop_wordmark; }
#endif

namespace hdslave_desktop
{
namespace
{
constexpr uint32_t ground = 0xff080812, glass = 0xff21192e, edge = 0xff685d80, light = 0xfff1efff,
                   muted = 0xffb9b1cb, steel = 0xffb6c8fa, ice = 0xff96b7ff, lilac = 0xffd1afff, quiet = 0xff938aa8;
constexpr uint32_t disabledLabel = 0xff84848e, disabledValue = 0xff9999a3;

// The hardware faceplates cut the upper-right and lower-left corners.
void faceplate(Canvas& c, Rect r, uint32_t top, uint32_t bottom, uint32_t outline, int cut = 4)
{
    const int x = r.x * c.s, y = r.y * c.s, w = r.w * c.s, h = r.h * c.s;
    const int bevel = std::min({cut * c.s, w / 2, h / 2});
    for (int j = 0; j < h; ++j)
    {
        const int left = x + std::max(0, bevel - (h - 1 - j));
        const int right = x + w - std::max(0, bevel - j);
        c.fillPhys(left, y + j, right, y + j + 1, outline);
        if (j >= c.s && j < h - c.s)
            c.fillPhys(left + c.s, y + j, right - c.s, y + j + 1, mix(top, bottom, float(j) / h));
    }
}
void plate(Canvas& c, Rect r, uint32_t fill = glass, uint32_t outline = edge)
{
    faceplate(c, r, fill, mix(fill, ground, .45f), outline);
}
// Use the same antialiased Barlow lettering as the panel for desktop control cards.
namespace font = tbmpc::rave;

unsigned glyphIndex(char ch)
{
    return ch >= ' ' && ch <= '~' ? unsigned(ch - ' ') : unsigned('?' - ' ');
}

int textWidth(std::string_view text, const font::Font& face)
{
    int width = 0;
    for (char ch : text)
        width += face.widths[glyphIndex(ch)];
    return width;
}

void controlText(Canvas& c, Rect box, std::string_view text, const font::Font& face, uint32_t color,
                 float zoom = 1.f, int align = 0)
{
    std::string fitted(text);
    const int available = int(box.w / zoom);
    if (textWidth(fitted, face) > available)
    {
        const int ellipsisWidth = textWidth("...", face);
        while (!fitted.empty() && textWidth(fitted, face) + ellipsisWidth > available)
            fitted.pop_back();
        fitted += "...";
    }
    const float glyphScale = zoom * c.s;
    const int density = glyphScale <= 1.2f ? 1 : glyphScale <= 2.4f ? 2 : 4;
    const int priorLevels = density == 1 ? 0 : density == 2 ? 1 : 5;
    const int priorRows = face.height == 15 ? 0 : face.height == 20 ? 15 : 35;
    const int stride = 24 * density, rows = face.height * density;
    const auto* atlas = desktopTypeMasks();
    if (!atlas) return;
    atlas += 95 * 24 * (60 * priorLevels + priorRows * density * density);
    const int lineHeight = int(std::lround(face.height * glyphScale));
    float cursor = float(box.x * c.s);
    if (align) cursor += (box.w * c.s - textWidth(fitted, face) * glyphScale) * (align == 1 ? .5f : 1.f);
    const int y = box.y * c.s + (box.h * c.s - lineHeight) / 2;
    for (const char ch : fitted)
    {
        const auto glyph = glyphIndex(ch);
        const int advance = face.widths[glyph];
        const auto* mask = atlas + glyph * stride * rows;
        const int start = int(std::lround(cursor));
        cursor += advance * glyphScale;
        const int width = int(std::lround(cursor)) - start;
        const auto coverage = [&](int row, int col)
        {
            return int(mask[row * stride + col]);
        };
        // Sample at physical pixel centers so Retina text keeps soft edges.
        for (int dy = 0; dy < lineHeight; ++dy)
        {
            const float v = std::clamp((dy + .5f) * rows / lineHeight - .5f, 0.f, float(rows - 1));
            const int v0 = int(v), v1 = std::min(v0 + 1, rows - 1);
            for (int dx = 0; dx < width; ++dx)
            {
                const float u = std::clamp((dx + .5f) * advance * density / width - .5f, 0.f, float(advance * density - 1));
                const int u0 = int(u), u1 = std::min(u0 + 1, advance * density - 1);
                const float mixX = u - u0, mixY = v - v0;
                const float top = coverage(v0, u0) * (1 - mixX) + coverage(v0, u1) * mixX;
                const float bottom = coverage(v1, u0) * (1 - mixX) + coverage(v1, u1) * mixX;
                const unsigned alpha = unsigned((top * (1 - mixY) + bottom * mixY) + .5f);
                if (alpha) c.plot(start + dx, y + dy, color, alpha);
            }
        }
    }
}

using slink::keys::Face;

void drawKey(Canvas& c, Rect r, Face face, uint32_t well = ground, int cut = 0, int maxShoulder = 14)
{
    if (face != Face::window) c.fill(r, well);
    slink::keys::key(r.x * c.s, r.y * c.s, r.w * c.s, r.h * c.s, c.s, face,
        [&](int x, int y, int w, int h, uint32_t ink) { c.fillPhys(x, y, x+w, y+h, ink); }, slink::keys::windowInset, cut, maxShoulder);
}

void button(Canvas& c, Rect r, std::string_view text, bool selected = false)
{
    drawKey(c, r, selected ? Face::lit : Face::control);
    controlText(c, r.inset(2), text, font::normal, selected ? light : muted, .9f, 1);
}

Rect fit(Rect src, Rect box)
{
    const double scale = std::min(double(box.w) / src.w, double(box.h) / src.h);
    const int w = int(std::lround(src.w * scale)), h = int(std::lround(src.h * scale));
    return {box.x + (box.w - w) / 2, box.y + (box.h - h) / 2, w, h};
}
void screenInk(uint32_t& bed, uint32_t ink)
{
    const auto channel = [&](int shift) {
        const uint32_t paper = (bed >> shift) & 255, shine = (ink >> shift) & 255;
        return (paper + ((255 - paper) * shine + 127) / 255) << shift;
    };
    bed = 0xff000000u | channel(16) | channel(8) | channel(0);
}
const char* fieldName(int slot)
{
    switch (slot)
    {
    case id::glide:
        return "Slide mode";
    case id::slideTime:
        return "303 time";
    case id::gate:
        return "Gate length";
    case id::clockDiv:
        return "Division";
    case id::envMod:
        return "Env mod";
    case id::peakSpread:
        return "Peak spread";
    case id::accentDecay:
        return "Accent decay";
    case id::seedMode:
        return "Seed mode";
    case id::pitchLfoAmount:
    case id::cutoffLfoAmount:
        return "Depth";
    case id::pitchLfoSpeed:
    case id::cutoffLfoSpeed:
        return "Rate";
    default:
        return tbmpc::paramTable[tbmpc::paramIndex(slot)].name;
    }
}
std::string noteName(int pitch)
{
    const int midi = tbmpc::noteAtZeroVolts + int(std::lround(pitch / 128.0));
    return std::string(tbmpc::rootChoices[(midi % 12 + 12) % 12]) +
           std::to_string(int(std::floor(midi / 12.0)) - 1);
}
void mark(Canvas& c, int lane, int x, int y, int size, uint32_t color)
{
    if (lane == 2) c.fill(x - size, y - 2, 2 * size + 1, 4, color);
    if (lane == 3)
        for (int j = 0; j <= size; ++j)
            c.fill(x - j, y - size / 2 + j, 2 * j + 1, 1, color);
    if (lane == 4)
    {
        c.line(x - size, y + 3, x + size, y - 3, 1.7f, color);
        c.fill(x + size - 3, y - 3, 4, 2, color);
    }
}
} // namespace

void PanelUI::drawPopup()
{
    plate(c_, popupRect_, 0xff191526);
    for (size_t i = 0; i < popupRects_.size(); ++i)
    {
        const auto r = popupRects_[i];
        const int index = popupFirst_ + int(i);
        if (index == popupHover_ || index == popupSelected_) c_.fill(r, 0xff374073);
        controlText(c_, {r.x + 8, r.y, r.w - 23, r.h}, popupItems_[index], font::normal, light);
    }
    if (popupRects_.size() < popupItems_.size())
    {
        const int scale = popupRect_.h - 12;
        c_.fill(popupRect_.x + popupRect_.w - 5, popupRect_.y + 6 + scale * popupFirst_ / int(popupItems_.size()),
                2, std::max(8, scale * int(popupRects_.size()) / int(popupItems_.size())), lilac);
    }
}

void PanelUI::paintToolbar()
{
    const auto& t = layout_.tools;
    c_.fill(layout_.toolbar, ground);
    const int preset = p_->currentPresetIndex;
    button(c_, t[size_t(Item::PresetPrev)], "<");
    button(c_, t[size_t(Item::PresetBox)], preset < 0 ? "Factory presets" : p_->presets[size_t(preset)].name);
    button(c_, t[size_t(Item::PresetNext)], ">");
    button(c_, t[size_t(Item::Fine)], "Fine", fine_);
    button(c_, t[size_t(Item::Learn)], "MIDI learn", lastLearn_ != CLAP_INVALID_ID);
    button(c_, t[size_t(Item::ClearCc)], "Clear CC");
    button(c_, t[size_t(Item::Motion)], motion_ ? "Motion on" : "Motion off", motion_);
    std::string status;
    if (lastLearn_ == DesktopPlugin::kLearnArmedNoParam)
        status = "Choose a control";
    else if (lastLearn_ != CLAP_INVALID_ID)
        status = "Move a MIDI controller";
    else if (hover_ == crestHover)
        status = "Click to hold or resume the crest   /   Shift-click to cut";
    else if (hover_ >= 0 && hover_ < int(id::count))
    {
        if (!readings_[hover_].enabled)
            status = hover_ == int(id::peakSpread) ? "Select Twin Peak to edit Peak spread" :
                                                     "Select 303 slide or Notes mode to edit 303 time";
        else if (hover_ == int(id::regen)) status = "Roll a new pattern seed";
        else if (hover_ == int(id::seedBack)) status = "Click the seed number to recall a previously played seed";
        else if (hover_ == int(id::seed)) status = "Drag the barcode to set the pattern seed";
        else status = std::string(tbmpc::paramTable[tbmpc::paramIndex(hover_)].name) + "   /   " + readings_[hover_].text;
        if (readings_[hover_].cc >= 0) status += "   /   CC " + std::to_string(readings_[hover_].cc);
    }
    else if (hover_ >= slotCount)
    {
        const int index = hover_ - slotCount;
        status = locked_[index / 2][index % 2] ? "Click to unlock " : "Click to lock ";
        status += index % 2 ? "depth (Y)" : "rate (X)";
    }
    else if (hover_ >= filterPlot)
        status = isLfoPlot(hover_) ? "Across: rate     Up: depth" : hover_ == envelopePlot
            ? "Across: envelope modulation     Up: decay" : "Across: cutoff     Up: resonance";
    else if (hoverStep_ >= 0)
    {
        constexpr const char* tips[]{"Click or scrub to audition", "Drag or scroll to tune",
                                     "Drag across to paint gates", "Drag across to paint accents",
                                     "Drag across to paint slides"};
        status = tips[hoverLane_];
    }
    else
        status = "Slink " TBMPC_VERSION;
    controlText(c_, layout_.status, status, font::normal, muted, .9f);
}

Rect PanelUI::paintArt(bool full, bool refreshHeader, uint64_t now)
{
    constexpr int sw = SIXTEEN_SCREEN_WIDTH, sh = SIXTEEN_SCREEN_HEIGHT;
    sixteen_screen_surface_t surface{art_.data(), sw, sh, sw, uint32_t(now)};
    const int button = readings_[id::mode].value >= .5 ? 3 : localPlay_ ? 1 : pattern_.running ? 2 : 0;
    int cameraFrame = 0, smileyPosition = 0;
    if (!p_->panel->renderArt(p_->inner, surface, refreshHeader, selected_, int(readings_[id::seed].value), button, cameraFrame, smileyPosition) && !full)
        return {};
    c_.setClip(layout_.mast);
    Rect damage;
    const auto changed = [&](Rect src) {
        bool touched = full;
        for (int y = src.y; y < src.y + src.h; ++y)
        {
            const size_t pos = size_t(y) * sw + src.x, bytes = size_t(src.w) * sizeof(uint32_t);
            if (!full && !std::memcmp(art_.data() + pos, previousArt_.data() + pos, bytes)) continue;
            std::memcpy(previousArt_.data() + pos, art_.data() + pos, bytes);
            touched = true;
        }
        return touched;
    };
    const auto blit = [&](Rect src, Rect dst) {
        c_.blitSharp(art_.data() + src.y * sw + src.x, src.w, src.h, dst, sw);
        damage = damage.unite(dst);
    };

    // These are adjacent regions of the live hardware framebuffer, including its frame,
    // glass, seed, count, pitch preview and transport. Update each at its own cadence.
    const Rect brand{0, 0, 182, 100}, camera{182, 0, 340, 100}, lcd{522, 0, 193, 100}, regen{715, 0, 65, 100};
    const auto sidePlate = [&](HeaderPlate& plate, int index, Rect art, Rect panel) {
        const int w = layout_.printWidth(panel);
        const Rect print{panel.x,panel.y,w,panel.h};
        const bool hd = plate.paint(c_,index,print);
        if (!hd) blit(art,print);
        const int extra = (panel.w - w) * c_.s;
        if (extra > 0)
        {
            const int splitX = layout_.plateX(layout_.split(art),art,print) * c_.s;
            for (int y=panel.y*c_.s; y<(panel.y+panel.h)*c_.s; ++y)
            {
                auto* row = c_.px + size_t(y) * c_.pw;
                auto* split = row + splitX;
                auto* end = row + (print.x + w) * c_.s;
                std::move_backward(split,end,end+extra);
                std::fill_n(split,extra,split[-1]);
            }
        }
        damage=damage.unite(panel);
        return hd;
    };
    if (changed(brand))
    {
        const Rect dst = layout_.brand;
        if (sidePlate(brandPlate_,637,headerArt::brand,dst))
        {
            const unsigned seed=unsigned(readings_[id::seed].value)&65535u;
            char digits[5];
            std::snprintf(digits,sizeof(digits),"%04X",seed);
            controlText(c_,layout_.brandRect({12,70,60,24}),digits,font::large,light,layout_.brand.h/92.f);
            for (int i=0;i<20;++i)
                c_.fill(layout_.brandRect({72+i*98/20,59,((seed>>(i%16))&1)?4:1,26}),i%6?0xff919fbe:0xffced7ff);
            damage=damage.unite(dst);
        }
        c_.fill(layout_.logo, 0xff10101b);
        c_.blitScaled(desktopWordmark(), 680, 108, fit({0,0,680,108},layout_.logo), 680, screenInk);
    }
    if (changed(camera))
    {
        const Rect opening = layout_.crest.inset(slink::keys::windowInset);
        if (!crestPlate_.paint(c_,cameraFrame,opening))
            blit(headerArt::crest,opening);
        // Follow the two seven-unit diagonals cut into the authored camera aperture.
        const int cut = (7 * opening.h * c_.s + headerArt::crest.h - 1) / headerArt::crest.h;
        drawKey(c_,layout_.crest,Face::window,ground,cut);
        damage=damage.unite(layout_.crest);
    }
    if (changed(lcd))
    {
        const Rect dst=layout_.transport;
        if (sidePlate(lcdPlate_,601+focus(),headerArt::transport,dst))
        {
            controlText(c_,layout_.transportRect({597,77,23,13}),"/"+std::to_string(pattern_.steps),
                        font::small,muted,layout_.mast.h*.009f,2);
            const int first=focus()/16*16, count=std::min(16,int(pattern_.steps)-first);
            if (count>0)
            {
                const auto limits=std::minmax_element(pattern_.pitch+first,pattern_.pitch+first+count);
                const int span=std::max(128,int(*limits.second)-*limits.first);
                int previous=0;
                for (int i=0;i<count;++i)
                {
                    const int n=first+i, x=625+i*77/16;
                    const int y=38-(pattern_.pitch[n]-*limits.first)*19/span;
                    if (i && ((pattern_.slides>>(n-1))&1u))
                        c_.fill(layout_.transportRect({x-1,std::min(y,previous),1,std::abs(y-previous)+1}),0xff7689c0);
                    c_.fill(layout_.transportRect({x,y,3,2}),n==focus()?0xffcabaff:0xff7c8cc6);
                    previous=y;
                }
            }
            damage=damage.unite(dst);
        }
        const auto play = layout_.play;
        c_.fill(layout_.transportRect({621,54,83,31}),glass);
        drawKey(c_,play,Face::lit,glass);
        const auto fill = [&](int x,int y,int w,int h,uint32_t ink) { c_.fill(x,y,w,h,ink); };
        const int iconWidth = play.w/5;
        slink::keys::heart((play.x+play.w/13)*c_.s,(play.y+play.h/4)*c_.s,iconWidth*c_.s,
                           button==1 || button==2,
                           [&](int x,int y,uint32_t ink,unsigned alpha) { c_.plot(x,y,ink,alpha); });
        constexpr const char* modes[]{"PLAY","STOP","SYNC","PLAY MIDI"};
        const auto label = Rect{play.x+play.w*3/10,play.y,play.w*13/20,play.h*4/5};
        const float zoom = std::min({1.55f,play.h/27.f,float(label.w)/textWidth(modes[button],font::normal)});
        controlText(c_,label,modes[button],font::normal,light,zoom,1);
        slink::keys::clockRail(play.x+play.w/9,play.y+play.h*4/5,play.w*7/9,1,focus(),pattern_.steps,fill);
    }
    if (changed(regen) || smileyPosition != lastSmileyPosition_)
    {
        c_.fill(layout_.facePanel,ground);
        blit({717,0,61,58},layout_.face);
        smiley_.paint(c_,smileyPosition,layout_.face);
        lastSmileyPosition_ = smileyPosition;
        const auto caption = layout_.regenKey;
        controlText(c_,caption,"Regen",font::normal,light,std::min(1.4f,caption.h/24.f),1);
        drawKey(c_,layout_.facePanel,Face::window);
        damage=damage.unite(layout_.facePanel);
    }
    c_.resetClip();
    return damage.intersect(layout_.mast);
}

void PanelUI::paintRibbon()
{
    for (int i = 0; i < 2; ++i)
    {
        const int slot = ribbonParams[bank_][i];
        const bool enabled = readings_[slot].enabled;
        const Rect r = layout_.ribbon[i];
        drawKey(c_, r, !enabled ? Face::dormant : hover_ == slot ? Face::lit : Face::control);
        const int pad = std::clamp(r.w / 22, 6, 12);
        const int valueW = std::min(r.w * 54 / 100, textWidth(readings_[slot].text, font::normal) + 2);
        const char* label = slot == int(id::pitchLfoAmount) ? "Pitch depth" :
                            slot == int(id::cutoffLfoAmount) ? "Cutoff depth" : fieldName(slot);
        controlText(c_, {r.x + pad, r.y, r.w - 2 * pad - valueW - 3, r.h}, label, font::normal,
                    enabled ? muted : disabledLabel, .92f);
        controlText(c_, {r.x + r.w - pad - valueW, r.y, valueW, r.h}, readings_[slot].text, font::normal,
                    enabled ? light : disabledValue, .96f, 2);
    }
    const Rect r = layout_.legend;
    faceplate(c_, r, 0xff241c34, 0xff141020, 0xff4a405c);
    constexpr const char* names[]{"Gate", "Accent", "Slide"};
    const int pad = 5, gap = 14, symbol = 13;
    int total = gap * 2;
    for (const char* name : names) total += symbol + pad + textWidth(name, font::normal);
    int x = r.x + (r.w - total) / 2;
    for (int i = 0; i < 3; ++i)
    {
        const int w = textWidth(names[i], font::normal);
        mark(c_, i + 2, x + symbol / 2, r.y + r.h / 2, 5, i == 0 ? steel : light);
        controlText(c_, {x + symbol + pad, r.y, w + 1, r.h}, names[i], font::normal, light);
        x += symbol + pad + w + gap;
    }
}

// A pair of traces runs between the parameter readouts and the score legend.
// Each gate opens the traces, an accent widens them, and the playhead lights the join.
Rect PanelUI::paintPulseTrace()
{
    const int left = layout_.ribbon[1].x + layout_.ribbon[1].w + 3;
    const Rect area{left,layout_.caption.y,layout_.legend.x-left-3,layout_.caption.h};
    if (area.w < 8) return {};
    c_.fill(area,ground);
    const int count = std::clamp(int(pattern_.steps),0,32);
    if (!count) return area;
    const float cy = area.y+area.h*.53f;
    for (int i=0; i<count; ++i)
    {
        const float x=left+area.w*float(i)/count, w=float(area.w)/count;
        const bool gate=(pattern_.gates>>i)&1u, accent=(pattern_.accents>>i)&1u;
        const bool live = i==focus();
        const uint32_t upper=live ? ice : 0xff74708e, lower=live ? lilac : 0xff48405c;
        const float lift = gate ? area.h*(accent ? .32f : .17f) : 0.f;
        const float rise=x+w*.34f, crest=x+w*.50f, fall=x+w*.67f, end=x+w;
        c_.line(x,cy,rise,cy,1,upper);
        c_.line(rise,cy,rise+w*.06f,cy+lift*.20f,1,upper);
        c_.line(rise+w*.06f,cy+lift*.20f,crest,cy-lift,1,upper);
        c_.line(crest,cy-lift,fall-w*.06f,cy+lift*.35f,1,upper);
        c_.line(fall-w*.06f,cy+lift*.35f,fall,cy,1,upper);
        c_.line(fall,cy,end-1,cy,1,upper);
        if (gate)
        {
            c_.line(rise,cy,crest,cy+lift*.60f,1,lower);
            c_.line(crest,cy+lift*.60f,fall,cy,1,lower);
        }
        if (live) c_.fill(int(crest)-1,int(cy-lift)-1,3,3,light);
    }
    return area;
}

void PanelUI::paintFooter()
{
    const auto& l = layout_;
    drawKey(c_, l.keyScale, Face::control);
    const Rect root = l.keyFields[0], scale = l.keyFields[1];
    controlText(c_, {root.x + 6, root.y, root.w - 13, root.h}, readings_[id::root].text, font::normal, light, .94f);
    controlText(c_, {scale.x - 9, scale.y, 9, scale.h}, "/", font::normal, muted, .92f);
    controlText(c_, scale.inset(3), readings_[id::scale].text, font::normal, light, .94f);
}

void PanelUI::paintScore()
{
    const auto& l = layout_;
    c_.fill(l.score, ground);
    const Rect pitch = l.lane(1);
    const int noteH = std::clamp(pitch.h * 53 / 100, 24, 64), noteY = pitch.y + pitch.h - noteH;
    constexpr const char* labels[]{"STEP", "PITCH", "GATE", "ACCENT", "SLIDE"};
    for (int j = 0; j < 5; ++j)
    {
        const Rect row = l.lane(j), label{l.score.x, row.y, l.gutter - 4, row.h - (j == 1 ? noteH : 0) - 1};
        faceplate(c_, label, 0xff32263f, 0xff191329, 0xff736d88);
        controlText(c_, {label.x + 6, label.y, label.w - 9, label.h}, labels[j], font::normal, light,
                    label.h < 20 ? .84f : 1.f);
    }
    const Rect noteLabel{l.score.x, noteY, l.gutter - 4, noteH - 1};
    faceplate(c_, noteLabel, 0xffdee3f0, 0xff909bb6, 0xff736d88);
    controlText(c_, {noteLabel.x + 6, noteY, noteLabel.w - 9, noteLabel.h}, "NOTE", font::large, 0xff19172b);

    const int n = std::clamp(int(pattern_.steps), 0, 32), count = columns(), active = focus();
    const int high = pitch.y + 6, low = noteY - 5;
    const bool chromeNotes = noteH >= 25 && l.column(0, count).w >= (count == 16 ? 41 : 55);
    const auto pitchY = [&](int i) {
        constexpr int floor = -24 * 128, ceiling = 36 * 128; // C0 through C5, as on the Perform score.
        const int pitch = std::clamp(int(pattern_.pitch[i]), floor, ceiling);
        return low - ((pitch - floor) * (low - high) + (ceiling - floor) / 2) / (ceiling - floor);
    };
    for (int i = 0; i < count; ++i)
    {
        const Rect col = l.column(i, count), ruler = l.lane(0);
        const bool live = i < n, selected = live && i == active;
        const int left = col.x + (i == 0 ? 0 : i % 4 == 0 ? 3 : 1);
        const int w = col.x + col.w - left - int(i + 1 < count), mid = left + w / 2;
        const Face face = !live ? Face::dormant : selected ? Face::lit : Face::step;
        drawKey(c_, {left, ruler.y, w, ruler.h - 1}, face);
        if (live && i == hoverStep_)
            c_.hline(left+w/5, ruler.y, w*3/5, light);
        if (i)
            c_.hline(col.x-1, ruler.y+ruler.h/2, left-col.x+3,
                     selected || i == hoverStep_ ? ice : live ? 0xff5d536f : 0xff312c3c);
        char number[4];
        std::snprintf(number, sizeof(number), "%02d", i + 1);
        controlText(c_, {left, ruler.y, w, ruler.h}, number, font::normal, live ? light : quiet, ruler.h < 19 ? .85f : 1.f, 1);

        const int traceH = noteY - pitch.y - 1;
        c_.fill(left, pitch.y, w, traceH, selected ? 0xff293b80 : 0xff100d1a);
        c_.fill(left, pitch.y, 1, traceH, i % 4 ? 0xff302840 : 0xff655975);
        for (int line = 0; line < 4; ++line)
            c_.hline(left + 1, high - 2 + line * (low - high + 3) / 3, w - 1, 0xff302840);
        if (selected) c_.fill(left + 1, pitch.y, w - 1, 2, ice);
        if (live && ((pattern_.accents >> i) & 1u)) mark(c_, 3, mid, pitch.y + 5, 3, ice);

        const Rect key{left, noteY, w, noteH - 1};
        drawKey(c_, key, selected ? Face::noteFocus : Face::note);
        const Rect lettering = fit({0,0,38,31}, key.inset(3));
        if (live && (!chromeNotes || !pitchPlates_[i].paintPitch(c_, pattern_.pitch[i], lettering)))
        {
            const auto name = noteName(pattern_.pitch[i]);
            const float zoom = std::min(1.f, float(key.w - 4) / textWidth(name, font::normal));
            controlText(c_, key, name, font::normal, 0xffd1d3e6, zoom, 1);
        }

        const int size = std::clamp(std::min(w / 7, l.lane(2).h / 4), 3, 7);
        for (int j = 2; j < 5; ++j)
        {
            const Rect row = l.lane(j);
            drawKey(c_, {left, row.y, w, row.h - 1}, !live ? Face::dormant : selected ? Face::litBit : Face::bit);
            if (!live) continue;
            const int cy = row.y + row.h / 2;
            const bool on = ((j == 2 ? pattern_.gates : j == 3 ? pattern_.accents : pattern_.slides) >> i) & 1u;
            const uint32_t ink = selected ? 0xffffffff : 0xffd6d9ea;
            if (j == 2)
            {
                const Rect gate{mid - size, cy - size, 2 * size, 2 * size};
                if (on)
                {
                    c_.fill(gate, ink);
                    for (int k = -1; k <= 1; ++k) c_.fill(mid + k * (size/2), cy + size - 2, 1, 2, selected ? 0xff252a55 : 0xff262233);
                }
                else c_.frame(gate, selected ? light : muted);
            }
            else if (!on) c_.fill(mid - 2, cy, 5, 1, selected ? light : quiet);
            else if (j == 3)
                for (int k = -size; k <= size; ++k) c_.fill(mid - size + std::abs(k), cy + k, 2 * (size - std::abs(k)) + 1, 1, ink);
            else mark(c_, 4, mid, cy, size, ink);
        }
    }
    // The performance ribbon and the editable switches share the same columns and clock.
    for (int i = 0; i < n; ++i)
    {
        const Rect col = l.column(i, count);
        const int pad = std::clamp(col.w / 9, 3, 7), y = pitchY(i), x = col.x + pad, end = col.x + col.w - pad;
        if (i && ((pattern_.slides >> (i - 1)) & 1u))
        {
            const Rect prev = l.column(i - 1, count);
            const int x0 = prev.x + prev.w - std::clamp(prev.w / 9, 3, 7), y0 = pitchY(i - 1);
            float lastX = float(x0), lastY = float(y0);
            for (int j = 1; j <= 6; ++j)
            {
                const float t = j / 6.f, xx = x0 + (x - x0) * t, yy = y0 + (y - y0) * t * t * (3 - 2 * t);
                c_.line(lastX, lastY, xx, yy, 1.35f, muted);
                lastX = xx; lastY = yy;
            }
        }
        if ((pattern_.gates >> i) & 1u) c_.fill(x, y - 1, end - x, 4, i == active ? light : steel);
        else c_.frame({x, y - 2, end - x, 4}, muted);
    }
}

void PanelUI::paintSection(size_t index)
{
    const auto& section = sections[index];
    const Rect group = layout_.groups[index];
    c_.fill(group, ground);
    const int hh = layout_.headerHeight;
    const bool active = int(index) == bank_;
    const Rect heading = layout_.heading(index);
    if (section.layout != Section::lfoPads)
    {
        drawKey(c_, heading, active ? Face::lit : Face::control);
        // A pair of fine conductors joins at the contact on the bank's shoulder.
        const int tip = heading.x + heading.w - 14, cy = heading.y + hh / 2;
        const int reach = std::min(heading.w / 3, 72);
        c_.hline(tip-reach,cy+3,reach-12,active ? 0xff7f83bf : 0xff4d465f);
        c_.line(tip-12,cy+3,tip-6,cy-2,1,active ? ice : 0xff706781);
        c_.hline(tip-6,cy-2,7,active ? ice : 0xff706781);
        c_.hline(tip-reach/2,cy-2,reach/2-6,active ? 0xff8b7bb2 : 0xff423c52);
        c_.fill(tip,cy-3,3,3,active ? light : 0xff878196);
        controlText(c_, {heading.x + 9, heading.y, heading.w - 17, heading.h}, section.name, font::normal,
                    active ? light : 0xffd7d4e6, hh < 22 ? .84f : .97f);
    }
    for (int j = 0; j < section.targets(); ++j)
        paintSlot(section.slots[j], index);
}

void PanelUI::paintSlot(int slot, size_t bank)
{
    const Rect r = layout_.slots[slot];
    const uint32_t ink = sections[bank].ink;
    if (slot == int(id::pitchLfoShape) || slot == int(id::cutoffLfoShape))
    {
        paintShapes(slot);
        return;
    }
    const bool enabled = slot >= filterPlot || readings_[slot].enabled;
    const bool hot = enabled &&
        (slot == hover_ || (slot < int(id::count) && paramIndex_[slot] == dragParam_) || slot == dragPlot_);
    c_.fill(r, ground);
    const Rect key = layout_.controlKey(slot, layout_.groups[bank]);
    const bool lit = hot || (isLfoPlot(slot) && int(bank) == bank_);
    drawKey(c_, key, !enabled ? Face::dormant : lit ? Face::lit : Face::control, ground, 0, slot >= filterPlot ? 5 : 14);
    if (slot >= filterPlot)
    {
        paintPlot(slot, ink);
        return;
    }

    const Reading& reading = readings_[slot];
    const auto& param = tbmpc::paramTable[tbmpc::paramIndex(slot)];
    const int pad = std::clamp(key.w / 15, 6, 11), left = key.x + pad;
    const bool choice = param.kind == tbmpc::Kind::choice;
    const bool compact = key.h < 40;
    const bool shallow = key.h < 34;
    const int labelH = shallow ? std::clamp(key.h / 3, 9, 11) : std::clamp(key.h * 38 / 100, 12, 24);
    const int top = key.y + (shallow ? 1 : std::max(2, (key.h - 60) / 4));
    const int badgeW = reading.cc >= 0 ? 34 : 0;
    const char* label = fieldName(slot);
    const int labelW = key.w - 2 * pad - badgeW;
    const auto& face = textWidth(label, font::normal) <= labelW && labelH >= 18 ? font::normal : font::small;
    const float labelZoom = std::min(.96f, float(labelH + 1) / face.height);
    controlText(c_, {left, top, labelW, labelH}, label, face, enabled ? muted : disabledLabel, labelZoom);
    if (reading.cc >= 0)
    {
        char badge[10];
        std::snprintf(badge, sizeof(badge), "CC %d", reading.cc);
        controlText(c_, {key.x + key.w - pad - badgeW, top + 1, badgeW, labelH}, badge, font::small,
                    enabled ? lilac : disabledLabel, .82f, 2);
    }
    const int valueY = top + labelH, valueH = std::min(key.y + key.h - (choice ? 3 : 5) - valueY, 33);
    if (slot == int(id::glide))
    {
        const int usable = key.w - 2 * pad;
        for (int i = 0; i < 2; ++i)
        {
            const Rect option{left + i * usable / 2, valueY + 1, usable / 2 - 2, valueH - 1};
            const bool chosen = int(reading.value) == i;
            drawKey(c_, option, chosen ? Face::lit : Face::control);
            controlText(c_, option, tbmpc::glideChoices[i], font::normal, chosen ? light : muted,
                        std::min(.92f, float(option.h + 2) / font::normal.height), 1);
        }
        return;
    }
    const int valueW = key.w - 2 * pad - (choice ? 10 : 0);
    const bool big = valueH >= 22 && textWidth(reading.text, font::large) <= valueW;
    const auto& valueFace = big ? font::large : font::normal;
    const float zoom = std::min({1.f, compact ? float(valueH + 2) / valueFace.height : 1.f,
                                 std::max(.72f, float(valueW) / std::max(1, textWidth(reading.text, valueFace)))});
    controlText(c_, {left, valueY, valueW, valueH}, reading.text, valueFace, enabled ? light : disabledValue, zoom);
    if (choice)
    {
        const int x = key.x + key.w - pad - 3, y = valueY + valueH / 2;
        c_.line(x - 3, y - 1, x, y + 2, 1.4f, ink);
        c_.line(x, y + 2, x + 3, y - 1, 1.4f, ink);
    }
    else
    {
        const int shoulder = std::min({14, key.w / 5, key.h / 2});
        const int margin = std::max(pad, shoulder + 1);
        const int rail = key.w - 2 * margin, y = key.y + key.h - 5;
        c_.fill(key.x + margin, y, rail, 2, enabled ? 0xff393247 : 0xff32323b);
        const uint32_t fill = enabled ? (hot ? ice : 0xff7389c9) : 0xff61616c;
        c_.fill(key.x + margin, y, int(std::lround(std::clamp(norm(paramIndex_[slot]), 0., 1.) * rail)), 2, fill);
    }
}

void PanelUI::paintShapes(int param)
{
    const int selected = int(readings_[param].value);
    const bool pitch = param == int(id::pitchLfoShape);
    constexpr int count = int(tbmpc::LfoShape::count);
    for (int shape = 0; shape < count; ++shape)
    {
        const Rect r = layout_.shapeCell(param, shape);
        const bool on = shape == selected;
        c_.fill(r, ground);
        const uint32_t ink = on ? light : (pitch ? steel : lilac);
        const int mid = r.y + r.h / 2, width = std::min(27, r.w - 8);
        const int left = r.x + (r.w - width) / 2;
        const float amplitude = std::min(6.f, r.h * .22f);
        float previous = 0;
        for (int j = 0; j <= width; ++j)
        {
            // Draw the final phase just inside the cycle so ramps retain their open end.
            const double phase = std::min(.999999, double(j) / width);
            const float y = mid - amplitude * tbmpc::ToneLfo::waveValue(phase, tbmpc::LfoShape(shape));
            if (j)
            {
                c_.line(left + j - 1, previous + 1, left + j, y + 1, 2.f, on ? 0xff5d53a4 : 0xff3c3156);
                c_.line(left + j - 1, previous, left + j, y, on ? 1.65f : 1.1f, ink);
            }
            previous = y;
        }
        if (on) c_.hline(r.x + (r.w - 12) / 2, r.y + r.h - 3, 12, pitch ? ice : lilac);
    }
}

// Only the envelope mark changes when the audio envelope moves.
Rect PanelUI::paintEnvelope()
{
    const Rect plot = layout_.plotArea(envelopePlot);
    const float x = plot.x + float(readings_[id::envMod].value) * (plot.w - 1);
    const float y = plot.y + float(1 - readings_[id::decay].value) * (plot.h - 1);
    const float level = envelopeTick_ / 128.f;
    const float radius = 2.5f + level * std::min(21.f, plot.h * .38f);
    const int reach = int(std::ceil(radius * 1.45f)) + 2;
    const Rect bounds = Rect{int(x) - reach, int(y) - reach, 2 * reach + 2, 2 * reach + 2}.intersect(plot);
    const Rect damage = glowBounds_.unite(bounds).intersect(plot);
    c_.fill(damage, 0xff151221);
    c_.setClip(plot);
    c_.disc(x, y, radius * 1.45f, lilac, 15);
    c_.disc(x, y, radius * 1.2f, lilac, 22);
    c_.disc(x, y, radius, lilac, 50);
    c_.ring(x, y, radius - 1.f, radius, lilac, 105);
    c_.line(x - 2.5f, y, x + 2.5f, y, 1, light, 115);
    c_.line(x, y - 2.5f, x, y + 2.5f, 1, light, 115);
    c_.resetClip();
    glowBounds_ = bounds;
    return damage;
}

void PanelUI::paintPlot(int slot, uint32_t groupInk)
{
    using namespace tbmpc;
    const bool filter = slot == filterPlot || slot == performFilterPlot, pitch = slot == pitchPlot;
    const Rect r = layout_.slots[slot], plot = layout_.plotArea(slot);
    const auto value = [&](int param) { return float(readings_[param].value); };
    const uint32_t color = filter ? groupInk : pitch ? ice : lilac;
    const char* title = slot == envelopePlot ? "Env / Decay" : filter ? "Filter response" : pitch ? "Pitch LFO" : "Cutoff LFO";
    const bool lfo = isLfoPlot(slot);
    const int titleEnd = lfo ? layout_.axisLock(slot, 0).x : r.x + r.w - 2;
    const Rect titleBox{r.x + 5, r.y + 1, titleEnd - r.x - 6, plot.y - r.y - 1};
    if (lfo)
    {
        const std::string label = std::string(title) + "   " + readings_[shapeFor(slot)].text;
        const float zoom = std::min(1.f, float(titleBox.w) / textWidth(label, font::small));
        controlText(c_, titleBox, label, font::small, color, zoom);
    }
    else controlText(c_, titleBox, title, font::small, color);
    if (slot == envelopePlot)
    {
        c_.fill(plot, 0xff151221);
        paintEnvelope();
        return;
    }
    if (lfo)
        for (int axis = 0; axis < 2; ++axis)
        {
            const Rect lock = layout_.axisLock(slot, axis);
            const bool on = axisLocked(slot, axis);
            const uint32_t tone = on ? color : hover_ == lockTarget(slot, axis) ? light : quiet;
            Rect label = lock;
            if (on)
            {
                const int x = lock.x + (lock.w - 16) / 2, y = lock.y + (lock.h - 7) / 2;
                const uint32_t ink = mix(quiet, color, .28f);
                c_.hline(x + 2, y, 3, ink);
                c_.fill(x + 1, y + 1, 1, 3, ink);
                c_.fill(x + 5, y + 1, 1, 3, ink);
                c_.fill(x, y + 3, 7, 4, ink);
                c_.fill(x + 3, y + 4, 1, 2, glass);
                label.x += 8;
                label.w -= 8;
            }
            controlText(c_, label, axis ? "Y" : "X", font::small, tone, .86f, 1);
        }
    c_.gradient(plot, 0xff100d1b, 0xff161324);
    const int width = plot.w - 1, height = plot.h - 1;
    const int bottom = plot.y + height;
    for (int i = 1; i < 4; ++i)
        c_.fill(plot.x + width * i / 4, plot.y, 1, height, filter ? 0xff211d2a : 0xff302a3d);
    c_.hline(plot.x, plot.y + height / 2, plot.w, filter ? 0xff292432 : 0xff443a54);
    const float cutoff = value(id::cutoff), res = value(id::resonance);
    const TextContext ctx{res, value(id::filter), value(id::peakSpread)};
    const int kind = int(ctx.filter);
    const float rate = value(pitch ? id::pitchLfoSpeed : id::cutoffLfoSpeed);
    const auto* detent = lfoDetent(rate);
    const double cycles = detent ? detent->cyclesPerBeat : rate;
    const float amount = value(pitch ? id::pitchLfoAmount : id::cutoffLfoAmount);
    const auto shape = lfo ? LfoShape(int(value(shapeFor(slot)))) : LfoShape::sine;
    double hz = 1, ratio = 1, reference = 1;
    const float feedback = feedbackOf(kind, res);
    const double spreadRatio = filter && kind == filterTwinPeak ? std::exp2(double(ctx.spread)) : 1.;
    if (filter)
    {
        hz = cutoffHz(0, ctx) / nominalHz(kind, cutoff);
        ratio = std::exp2(double(cutoffOctaves) / width);
        reference =
            filterGain2AtRatio(kind, feedback, spreadRatio, kind == filterTwinPeak ? std::exp2(ctx.spread * .5) : 1e-3);
    }
    c_.setClip(plot);
    float previous = 0;
    for (int i = 0; i <= width; ++i)
    {
        double y;
        if (filter)
        {
            const double db = 10 * std::log10(filterGain2AtRatio(kind, feedback, spreadRatio, hz) / reference + 1e-12);
            y = plot.y + (18 - std::clamp(db, -36., 18.)) * height / 54.;
            hz *= ratio;
        }
        else
            y = plot.y + height * (.5 - .45 * amount * ToneLfo::waveValue(cycles * i / width, shape));
        if (filter && i % 4 == 0) c_.fill(plot.x + i, int(y), 1, bottom - int(y) + 1, 0xff29253a);
        if (i) c_.line(plot.x + i - 1, previous, plot.x + i, float(y), 1.5f, color, filter ? 153 : 255);
        previous = float(y);
    }
    const float xVal = filter ? cutoff : float(std::log(rate / lfoMinRate) / std::log(lfoMaxRate / lfoMinRate));
    const int x = std::clamp(plot.x + int(std::lround(width * xVal)), plot.x + 3, plot.x + width - 3);
    const int y = std::clamp(bottom - int(std::lround(height * (filter ? res : amount))), plot.y + 3, bottom - 3);
    c_.line(x - 3, y, x, y - 3, 1.3f, light);
    c_.line(x, y - 3, x + 3, y, 1.3f, light);
    c_.line(x + 3, y, x, y + 3, 1.3f, color);
    c_.line(x, y + 3, x - 3, y, 1.3f, color);
    c_.resetClip();
}
} // namespace hdslave_desktop
