// Logical desktop geometry, shared by painting and pointer hit testing.
#pragma once
#include "header_plate.h"
#include "../../src/pulse_keys.h"
#include "../src/params.h"
#include <array>

namespace hdslave_desktop
{
namespace id = tbmpc::ParamId;
enum class Item
{
    PresetPrev,
    PresetBox,
    PresetNext,
    Fine,
    Learn,
    ClearCc,
    Motion,
    Count
};
enum Plot
{
    filterPlot = id::count,
    pitchPlot,
    cutoffPlot,
    performFilterPlot,
    envelopePlot,
    slotCount
};
struct PlotAxes { int x, y; };
constexpr PlotAxes axesFor(int plot)
{
    if (plot == pitchPlot) return {id::pitchLfoSpeed, id::pitchLfoAmount};
    if (plot == cutoffPlot) return {id::cutoffLfoSpeed, id::cutoffLfoAmount};
    if (plot == envelopePlot) return {id::envMod, id::decay};
    return {id::cutoff, id::resonance};
}
constexpr bool isLfoPlot(int plot) { return plot == pitchPlot || plot == cutoffPlot; }
constexpr int shapeFor(int plot) { return plot == pitchPlot ? id::pitchLfoShape : id::cutoffLfoShape; }
constexpr int lockTarget(int plot, int axis) { return slotCount + (plot - pitchPlot) * 2 + axis; }
struct Section
{
    enum Layout { grid, filterPad, lfoPads, performPads };
    const char* name;
    uint32_t ink;
    int columns;
    std::array<int, 8> slots;
    Layout layout = grid;
    int targets() const { return columns * 2 + ((layout == lfoPads || layout == performPads) ? 2 : 0); }
};
inline constexpr Section sections[] = {
    {"PERFORM", 0xffb6c8fa, 3, {id::cutoff, id::resonance, id::envMod, id::decay, id::accent, id::volume, performFilterPlot, envelopePlot}, Section::performPads},
    {"VOICE", 0xffaabfff, 3, {id::waveform, id::tuning, id::drive, id::filter, id::peakSpread, filterPlot}, Section::filterPad},
    {"GLIDE", 0xffb6c8fa, 2, {id::glide, id::slideTime, id::gate, id::accentDecay, -1, -1}},
    {"LFO", 0xffc3b0ed, 3, {pitchPlot, id::pitchLfoAmount, id::pitchLfoSpeed,
                              cutoffPlot, id::cutoffLfoAmount, id::cutoffLfoSpeed, id::pitchLfoShape, id::cutoffLfoShape}, Section::lfoPads},
    {"PATTERN", 0xffb6c8fa, 3, {id::seedMode, id::mutate, id::density, id::root, id::scale, id::transpose}},
    {"CLOCK", 0xffb6c8fa, 3, {id::mode, id::clockDiv, id::swing, id::reset, id::steps, id::octave}}};
inline constexpr int ribbonParams[][2] = {{id::cutoff, id::resonance}, {id::waveform, id::filter},
    {id::glide, id::slideTime}, {id::pitchLfoAmount, id::cutoffLfoAmount}, {id::density, id::scale},
    {id::clockDiv, id::swing}};

struct ConsoleLayout
{
    std::array<Rect, size_t(Item::Count)> tools{};
    std::array<Rect, std::size(sections)> groups{};
    std::array<Rect, slotCount> slots{};
    std::array<Rect, 2> ribbon{}, keyFields{};
    Rect toolbar, status, mast, brand, logo, crest, transport, facePanel, face, counter, play, regenKey;
    Rect caption, score, grid, footer, keyScale, storm, legend;
    int headerHeight = 0, gutter = 0;

    static constexpr int headerGap = 4;

    // Wide windows add room between the two controls printed on each side plate.
    // Keep their lettering and click targets at the same scale as the plate artwork.
    static int printWidth(Rect panel) { return std::min(panel.w, panel.h * 5 / 2); }
    static int split(Rect art) { return art.x == headerArt::brand.x ? 70 : 621; }
    static int plateX(int x, Rect art, Rect panel)
    {
        const int w = printWidth(panel);
        return panel.x + ((x - art.x) * w + art.w / 2) / art.w + (x >= split(art) ? panel.w - w : 0);
    }
    static Rect placeInPlate(Rect part, Rect art, Rect panel)
    {
        const auto y = [&](int v) { return panel.y + ((v - art.y) * panel.h + art.h / 2) / art.h; };
        const int x = plateX(part.x, art, panel);
        return {x, y(part.y), plateX(part.x + part.w, art, panel) - x, y(part.y + part.h) - y(part.y)};
    }
    Rect brandRect(Rect part) const { return placeInPlate(part, headerArt::brand, brand); }
    Rect transportRect(Rect part) const { return placeInPlate(part, headerArt::transport, transport); }

    void arrangeHeader()
    {
        const int top = toolbar.y + toolbar.h + headerGap;
        const int h = ribbon[0].y - headerGap - top;
        const int keyH = std::clamp(h * 28 / 100, 24, 72);
        const int faceSize = h - keyH;
        const int panelsW = mast.w - faceSize - 3 * headerGap;
        // Size the opening from the complete camera image; let the side plates share the rest.
        const int inset = slink::keys::windowInset;
        const int filmW = ((h - 2 * inset) * headerArt::crest.w + headerArt::crest.h / 2) / headerArt::crest.h;
        const int sideW = (panelsW - filmW - 2 * inset) / 2;
        brand = {mast.x, top, sideW, h};
        crest = {brand.x + sideW + headerGap, top, filmW + 2 * inset, h};
        const int transportW = panelsW - crest.w - sideW;
        transport = {crest.x + crest.w + headerGap, top, transportW, h};
        facePanel = {transport.x + transportW + headerGap, top, faceSize, h};
        regenKey = {facePanel.x, top + faceSize, faceSize, keyH};
        slots[id::regen] = facePanel;
        const int faceW = faceSize - 2 * headerGap, faceH = (faceW * 58 + 30) / 61;
        face = {facePanel.x + headerGap, top + (faceSize - faceH) / 2, faceW, faceH};
        logo = brandRect({9, 11, 166, 29});
        slots[id::seedBack] = brandRect({7, 50, 64, 46});
        slots[id::seed] = brandRect({71, 50, 107, 46});
        counter = transportRect({528, 20, 91, 70});
        play = transportRect({622, 55, 81, 29});
    }

    void arrange(int width, int height)
    {
        const int margin = std::clamp(width / 110, 8, 22), gap = std::clamp(height / 100, 5, 13);
        const int usable = width - 2 * margin, toolHeight = std::clamp(height / 24, 24, 34);
        toolbar = {margin, margin, usable, toolHeight};
        int x = margin;
        auto tool = [&](Item item, int w)
        {
            tools[size_t(item)] = {x, margin, w, toolHeight};
            x += w + 3;
        };
        tool(Item::PresetPrev, 26);
        tool(Item::PresetBox, std::clamp(usable / 6, 140, 245));
        tool(Item::PresetNext, 26);
        const int statusLeft = x + 9;
        x = width - margin - 53 - 89 - 75 - 92 - 9;
        status = {statusLeft, margin, x - statusLeft - 10, toolHeight};
        tool(Item::Fine, 53);
        tool(Item::Learn, 89);
        tool(Item::ClearCc, 75);
        tool(Item::Motion, 92);

        const int y = margin + toolHeight + 1;
        constexpr int headerWidth = 767;
        mast = {margin, y, usable, std::min((usable * 100 + headerWidth / 2) / headerWidth,
                                           std::clamp(height * 23 / 100, 118, 280))};

        const int captionH = std::clamp(height / 23, 24, 42);
        caption = {margin, y + mast.h, usable, captionH};
        const int readW = usable * 24 / 100;
        for (int i = 0; i < 2; ++i)
            ribbon[i] = {margin + i * readW, caption.y + 1, readW - 4, captionH - 3};
        arrangeHeader();
        const int legendW = std::clamp(usable / 4, 225, 288);
        legend = {margin + usable - legendW, caption.y + 1, legendW, captionH - 3};

        score = {margin, caption.y + captionH + 2, usable, std::clamp(height * 24 / 100, 130, 370)};
        gutter = std::clamp(usable * 74 / 1000, 66, 104);
        grid = {margin + gutter, score.y, usable - gutter, score.h};

        const int footerH = std::clamp(height / 16, 33, 60);
        footer = {margin, score.y + score.h + 3, usable, footerH};
        const int keyW = usable * 15 / 100;
        keyScale = {margin, footer.y + 3, keyW - 4, footerH - 6};
        const int rootW = std::clamp(keyScale.w / 4, 34, 45);
        keyFields[0] = {keyScale.x, keyScale.y, rootW, keyScale.h};
        keyFields[1] = {keyScale.x + rootW, keyScale.y, keyScale.w - rootW, keyScale.h};
        storm = {margin + keyW, keyScale.y, usable - keyW, keyScale.h};

        const int deskY = footer.y + footer.h + gap;
        const int panelGap = gap + 2;
        headerHeight = std::clamp((height - margin - deskY) / 11, 20, 36);
        for (int i = 0; i < int(std::size(sections)); ++i)
        {
            const int gx = margin + (usable + panelGap) * (i % 3) / 3;
            const int gx1 = margin + (usable + panelGap) * (i % 3 + 1) / 3 - panelGap;
            const int row = i / 3, span = height - margin - deskY + panelGap;
            const int gy = deskY + span * row / 2, gy1 = deskY + span * (row + 1) / 2 - panelGap;
            groups[i] = {gx, gy, gx1 - gx, gy1 - gy};
            // Each LFO plot has its own heading.
            const int top = sections[i].layout == Section::lfoPads ? gy : gy + headerHeight;
            arrangeControls(sections[i], {gx, top, gx1 - gx, gy1 - top - 2});
        }
    }

    void arrangeControls(const Section& section, Rect body)
    {
        const auto column = [](Rect r, int i, int count) {
            const int x = r.w * i / count;
            return Rect{r.x + x, r.y, r.w * (i + 1) / count - x, r.h};
        };
        if (section.layout == Section::performPads)
        {
            // Each pad's two independent controls remain available below it.
            const int trimWidth = std::max(42, body.w / 5);
            const Rect pads{body.x, body.y, body.w - trimWidth, body.h};
            for (int i = 0; i < 2; ++i)
            {
                const Rect unit = column(pads, i, 2);
                const int padH = unit.h - std::max(22, unit.h * 40 / 100);
                const int slot = i ? envelopePlot : performFilterPlot;
                slots[slot] = {unit.x, unit.y, unit.w, padH};
                const Rect controls{unit.x, unit.y + padH, unit.w, unit.h - padH};
                const auto axes = axesFor(slot);
                slots[axes.x] = column(controls, 0, 2);
                slots[axes.y] = column(controls, 1, 2);
            }
            const Rect trims{body.x + pads.w, body.y, trimWidth, body.h};
            slots[id::accent] = {trims.x, trims.y, trims.w, trims.h / 2};
            slots[id::volume] = {trims.x, trims.y + trims.h / 2, trims.w, trims.h - trims.h / 2};
            return;
        }
        if (section.layout == Section::lfoPads)
        {
            const int shapeH = headerHeight;
            const int controlsH = std::max(22, (body.h - shapeH) * 40 / 100);
            for (int i = 0; i < 2; ++i)
            {
                const Rect unit = column(body, i, 2);
                const int plot = section.slots[3*i];
                const int padH = unit.h - shapeH - controlsH;
                slots[plot] = {unit.x, unit.y, unit.w, padH};
                slots[shapeFor(plot)] = {unit.x, unit.y + padH, unit.w, shapeH};
                const Rect controls{unit.x, unit.y + padH + shapeH, unit.w, controlsH};
                slots[section.slots[3*i+1]] = column(controls, 0, 2);
                slots[section.slots[3*i+2]] = column(controls, 1, 2);
            }
            return;
        }
        const bool filter = section.layout == Section::filterPad;
        const int topH = filter ? std::max(22, body.h * 42 / 100) : body.h / 2;
        const Rect top{body.x, body.y, body.w, topH};
        Rect lower{body.x, body.y + topH, body.w, body.h - topH};
        if (filter)
        {
            // The filter and spread readouts share the left half of the plot row.
            lower.w = body.w * 54 / 100;
            slots[filterPlot] = {body.x + lower.w, lower.y, body.w - lower.w, lower.h};
        }
        for (int j = 0; j < section.columns; ++j)
            slots[section.slots[j]] = column(top, j, section.columns);
        const int readouts = section.columns - int(filter);
        for (int j = 0; j < readouts; ++j)
            slots[section.slots[section.columns+j]] = column(lower, j, readouts);
    }

    Rect heading(size_t bank) const
    {
        const Rect group = groups[bank];
        return {group.x, group.y, group.w, headerHeight - 1};
    }
    int groupAt(int x, int y) const
    {
        for (size_t i = 0; i < groups.size(); ++i)
            if (groups[i].contains(x, y)) return int(i);
        return -1;
    }
    int hitSlot(int x, int y, int bank = 0, Rect* anchor = nullptr) const
    {
        const auto hit = [&](int slot, Rect r) {
            if (anchor) *anchor = r;
            return slot;
        };
        for (int i = 0; i < 2; ++i)
        {
            if (ribbon[i].contains(x, y)) return hit(ribbonParams[bank][i], ribbon[i]);
            if (keyFields[i].contains(x, y)) return hit(i ? id::scale : id::root, keyFields[i]);
        }
        for (int i = 0; i < slotCount; ++i)
        {
            if (!slots[i].contains(x, y)) continue;
            if (isLfoPlot(i))
            {
                for (int axis = 0; axis < 2; ++axis)
                {
                    const Rect lock = axisLock(i, axis);
                    if (lock.contains(x, y)) return hit(lockTarget(i, axis), lock);
                }
                if (!plotArea(i).contains(x, y)) return -1;
            }
            return hit(i, slots[i]);
        }
        return -1;
    }
    Rect lane(int i) const
    {
        // A single ruler above the pitch trace and its three switch lanes.
        constexpr int pct[]{0, 13, 62, 75, 88, 100};
        const int top = grid.y + grid.h * pct[i] / 100, end = grid.y + grid.h * pct[i + 1] / 100;
        return {grid.x, top, grid.w, end - top};
    }
    Rect column(int i, int count) const
    {
        const int x = grid.x + grid.w * i / count;
        return {x, grid.y, grid.x + grid.w * (i + 1) / count - x, grid.h};
    }
    int stepAt(int x, int count) const
    {
        if (x < grid.x || x >= grid.x + grid.w) return -1;
        return ((x - grid.x + 1) * count - 1) / grid.w;
    }
    Rect controlKey(int slot, Rect group) const
    {
        const Rect r = slots[slot];
        const int left = r.x > group.x ? 2 : 0;
        const int right = r.x + r.w < group.x + group.w ? 2 : 0;
        const int top = isLfoPlot(slot) ? 0 : 2;
        return {r.x + left, r.y + top, r.w - left - right, r.h - top - 2};
    }
    Rect plotArea(int slot) const
    {
        const Rect r = slots[slot];
        const int title = std::clamp(r.h / 4, 12, 21);
        const int group = isLfoPlot(slot) ? 3 : slot == filterPlot ? 1 : 0;
        const Rect key = controlKey(slot, groups[group]);
        const int edge = 3;
        return {key.x + edge, r.y + title, key.w - 2 * edge, key.y + key.h - 2 - r.y - title};
    }
    Rect axisLock(int plot, int axis) const
    {
        const Rect r = slots[plot];
        const int h = plotArea(plot).y - r.y;
        const int w = std::clamp(r.w / 7, 20, 32);
        return {r.x + r.w - (2 - axis) * w - 2, r.y, w, h};
    }
    Rect shapeCell(int shapeParam, int shape) const
    {
        const Rect r = slots[shapeParam];
        constexpr int n = int(tbmpc::LfoShape::count);
        const int left = r.w * shape / n;
        return {r.x + left, r.y, r.w * (shape + 1) / n - left, r.h};
    }
};
} // namespace hdslave_desktop
