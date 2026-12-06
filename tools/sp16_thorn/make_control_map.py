#!/usr/bin/env python3
"""Annotated SP-16 control map from the real panel captures in docs/."""
from pathlib import Path

from PIL import Image, ImageDraw, ImageFont

ROOT = Path(__file__).resolve().parents[2]
DOCS = ROOT / "docs"
OUT = DOCS / "slink-sp16-control-map.png"

W = 2100
BG = (8, 10, 16)
CARD = (18, 21, 32)
CARD_EDGE = (42, 48, 68)
CYAN = (126, 206, 255)
VIOLET = (196, 176, 255)
TEXT = (236, 234, 245)
MUTED = (154, 149, 173)
TITLE = (244, 246, 255)

FONT = "/System/Library/Fonts/Supplemental/Arial.ttf"
FONT_B = "/System/Library/Fonts/Supplemental/Arial Bold.ttf"


def font(size, bold=False):
    return ImageFont.truetype(FONT_B if bold else FONT, size)


def wrap(draw, text, fnt, width):
    lines, cur = [], ""
    for word in text.split():
        trial = word if not cur else cur + " " + word
        if draw.textlength(trial, font=fnt) <= width:
            cur = trial
        else:
            if cur:
                lines.append(cur)
            cur = word
    if cur:
        lines.append(cur)
    return lines


def rounded(draw, box, fill, outline=None, radius=14, width=1):
    draw.rounded_rectangle(box, radius=radius, fill=fill, outline=outline, width=width)


def leader(draw, start, end, color):
    draw.line([start, end], fill=color, width=2)
    r = 4
    draw.ellipse((end[0] - r, end[1] - r, end[0] + r, end[1] + r), fill=color)


# Cards hug their text. The bar sits on the left edge; glyphs are drawn
# flush to the padding, with the font's internal bearing cancelled out.
PAD_Y = 6
TITLE_GAP = 3
TEXT_LEFT = 12
PAD_R = 10


def glyph_origin(draw, text, fnt):
    box = draw.textbbox((0, 0), text, font=fnt)
    return box[0], box[1], box[2] - box[0], box[3] - box[1]


def measure_card(draw, title, body, max_inner):
    title_font = font(16, True)
    body_font = font(14)
    lines = wrap(draw, body, body_font, max_inner) or [""]
    _, _, title_w, _ = glyph_origin(draw, title, title_font)
    # One slot for every card, tall enough for descenders, so a row lines up.
    title_h = glyph_origin(draw, "Agypq", title_font)[3]
    body_h = glyph_origin(draw, "Agypq", body_font)[3]
    body_w = max(glyph_origin(draw, line, body_font)[2] for line in lines)
    inner = max(title_w, body_w)
    width = int(round(inner)) + TEXT_LEFT + PAD_R
    height = PAD_Y + title_h + TITLE_GAP + len(lines) * body_h + (len(lines) - 1) * 1 + PAD_Y
    return {
        "title": title,
        "lines": lines,
        "w": width,
        "h": height,
        "title_h": title_h,
        "body_h": body_h,
    }


def paint_card(draw, box, card, color):
    rounded(draw, box, CARD, CARD_EDGE, 8, 1)
    draw.rectangle((box[0], box[1] + 4, box[0] + 3, box[3] - 4), fill=color)
    title_font = font(16, True)
    body_font = font(14)
    ox, oy, _, _ = glyph_origin(draw, card["title"], title_font)
    draw.text((box[0] + TEXT_LEFT - ox, box[1] + PAD_Y - oy), card["title"], font=title_font, fill=color)
    y = box[1] + PAD_Y + card["title_h"] + TITLE_GAP
    for line in card["lines"]:
        bx, by, _, _ = glyph_origin(draw, line, body_font)
        draw.text((box[0] + TEXT_LEFT - bx, y - by), line, font=body_font, fill=TEXT)
        y += card["body_h"] + 1


def pointer(draw, start, end, color, rail_x):
    x0, y0 = start
    x1, y1 = end
    if abs(y0 - y1) <= 7:
        draw.line([(x0, y0), (x1, y1)], fill=color, width=2)
    else:
        draw.line([(x0, y0), (rail_x, y0), (rail_x, y1), (x1, y1)], fill=color, width=2)
        draw.ellipse((rail_x - 3, y0 - 3, rail_x + 3, y0 + 3), fill=color)
    draw.ellipse((x1 - 3, y1 - 3, x1 + 3, y1 + 3), fill=color)


def pack_lefts(centers, widths, gap, lo, hi):
    lefts = [c - w / 2 for c, w in zip(centers, widths)]
    for i in range(1, len(lefts)):
        lefts[i] = max(lefts[i], lefts[i - 1] + widths[i - 1] + gap)
    overflow = lefts[-1] + widths[-1] - hi
    if overflow > 0:
        lefts = [x - overflow for x in lefts]
    if lefts[0] < lo:
        shift = lo - lefts[0]
        lefts = [x + shift for x in lefts]
        for i in range(1, len(lefts)):
            lefts[i] = max(lefts[i], lefts[i - 1] + widths[i - 1] + gap)
    return [int(round(x)) for x in lefts]


def section(draw, y, number, title, note=""):
    draw.rounded_rectangle((48, y, 92, y + 32), radius=8, fill=(24, 36, 52))
    num = f"{number:02d}"
    tw = draw.textlength(num, font=font(16, True))
    draw.text((70 - tw / 2, y + 6), num, font=font(16, True), fill=CYAN)
    draw.text((108, y + 4), title, font=font(26, True), fill=TITLE)
    if note:
        draw.text((W - 48 - draw.textlength(note, font=font(15)), y + 10), note, font=font(15), fill=MUTED)
    return y + 48


def main():
    full = Image.open(DOCS / "slink-sp16-perform.png").convert("RGB")
    compact = Image.open(DOCS / "slink-sp16-compact-perform.png").convert("RGB")
    pages = {
        "Voice": Image.open(DOCS / "slink-sp16-voice.png").convert("RGB"),
        "Slide": Image.open(DOCS / "slink-sp16-glide.png").convert("RGB"),
        "LFO": Image.open(DOCS / "slink-sp16-lfo.png").convert("RGB"),
        "Pattern": Image.open(DOCS / "slink-sp16-thorn.png").convert("RGB"),
        "Clock": Image.open(DOCS / "slink-sp16-clock.png").convert("RGB"),
    }

    # Height is laid out in two passes: measure, then draw.
    img = Image.new("RGB", (W, 7200), BG)
    d = ImageDraw.Draw(img)

    d.text((48, 36), "SLINK  /  SP-16 CONTROL MAP", font=font(34, True), fill=TITLE)
    d.text((48, 80), "hdslaveOS-SP16  ·  the touch page, the six encoders, and the compact header", font=font(18), fill=MUTED)
    d.text((W - 48 - d.textlength("Slink 0.9.25", font=font(16)), 44), "Slink 0.9.25", font=font(16), fill=CYAN)

    y = section(d, 130, 0, "FULL ARTWORK PAGE", "Perform, with the header open")

    def cards_for(items):
        out = []
        for title, body, target, color in items:
            card = measure_card(d, title, body, 520)
            card["target"] = target
            card["color"] = color
            out.append(card)
        out.sort(key=lambda card: card["target"][1])
        return out

    left = cards_for([
        ("SLINK wordmark", "The title in the header. It is not a control.", (100, 28), CYAN),
        ("Seed", "Tap the number to recall the previous seed.", (48, 72), CYAN),
        ("Barcode", "Drag to set the seed. The first manual edit locks it.", (130, 74), CYAN),
        ("Filter pad", "Drag across for cutoff, up for resonance.", (190, 165), VIOLET),
        ("Sequence", "Tap a step, then turn SELECT to change its pitch.", (220, 228), VIOLET),
        ("Scale and root", "Shown in the footer. Change them from Pattern Generation.", (70, 266), CYAN),
    ])
    right = cards_for([
        ("Crown", "Tap to hold the camera. Shift is not required.", (352, 48), CYAN),
        ("Step counter", "The playing step and length. Tap it to switch halves of a long pattern.", (575, 42), CYAN),
        ("Play / Sync", "Starts a local preview. The host transport takes over and it reads Sync.", (664, 74), CYAN),
        ("Regen", "A new seed, even when the pattern is locked.", (742, 64), CYAN),
        ("Edit", "Puts Pattern Generation on the six encoders. Tap again to restore the page.", (742, 90), VIOLET),
        ("Smiley", "Folds the artwork into the compact header. Tap again to bring it back.", (748, 26), CYAN),
        ("Page tabs", "Perform, Voice, Slide, LFO, Pattern and Clock.", (560, 266), VIOLET),
    ])
    gutter = 22
    left_w = max(card["w"] for card in left)
    right_w = max(card["w"] for card in right)
    group = left_w + gutter + full.width + gutter + right_w
    origin = (W - group) // 2
    ix = origin + left_w + gutter
    iy = y
    img.paste(full, (ix, iy))
    d.rectangle((ix - 1, iy - 1, ix + full.width, iy + full.height), outline=(58, 64, 88))

    def stack_cards(items, x_at, top):
        placed = []
        y_card = top
        for card in items:
            box = (x_at, y_card, x_at + card["w"], y_card + card["h"])
            paint_card(d, box, card, card["color"])
            placed.append((box, card))
            y_card += card["h"] + 6
        return placed, y_card

    left_placed, left_bottom = stack_cards(left, origin, iy)
    right_x = ix + full.width + gutter
    right_placed, right_bottom = stack_cards(right, right_x, iy)
    for box, card in left_placed:
        cy = (box[1] + box[3]) // 2
        tx, ty = card["target"]
        pointer(d, (box[2], cy), (ix + tx, iy + ty), card["color"], ix - 8)
    for box, card in right_placed:
        cy = (box[1] + box[3]) // 2
        tx, ty = card["target"]
        pointer(d, (box[0], cy), (ix + tx, iy + ty), card["color"], ix + full.width + 8)

    y = max(iy + full.height, left_bottom, right_bottom) + 16
    d.text((48, y), "The six encoders sit on the host strip under this page. Their names change with the tab, and with Edit.", font=font(16), fill=MUTED)
    y += 32

    y = section(d, y, 1, "COMPACT HEADER", "The smiley folds the artwork away")
    strip = compact.crop((0, 0, 780, 40)).resize((1716, 88), Image.Resampling.NEAREST)
    scale = 1716 / 780

    def side_cards(rows, color):
        made = []
        for title, body, x in rows:
            card = measure_card(d, title, body, 360)
            card["color"] = color
            card["at"] = sx_for(x)
            made.append(card)
        return made

    def sx_for(x):
        return int(round(x * scale))

    above = side_cards([
        ("Wordmark", "Same lettering, smaller, sharing the seed’s key.", 70),
        ("Seed and barcode", "Tap the number to go back. Drag the bars to set it.", 200),
        ("Crown", "Fills its plate. Tap it to hold the camera.", 316),
    ], CYAN)
    below = side_cards([
        ("Step", "Counter, length and the pitch trace.", 450),
        ("Play", "Same transport key, sitting in the strip.", 584),
        ("Regen", "A new seed.", 656),
        ("Edit", "Pattern Generation on the encoders.", 714),
        ("Smiley", "Brings the artwork back.", 758),
    ], VIOLET)
    above_h = max(card["h"] for card in above)
    below_h = max(card["h"] for card in below)
    sx = (W - strip.width) // 2
    sy = y + above_h + 14
    img.paste(strip, (sx, sy))
    d.rectangle((sx - 1, sy - 1, sx + strip.width, sy + strip.height), outline=(58, 64, 88))

    def place_row(cards, top, edge):
        lefts = pack_lefts(
            [sx + card["at"] for card in cards],
            [card["w"] for card in cards],
            10,
            48,
            W - 48,
        )
        placed = []
        for card, left in zip(cards, lefts):
            box = (left, top, left + card["w"], top + card["h"])
            paint_card(d, box, card, card["color"])
            placed.append(box)
        for card, box in zip(cards, placed):
            tx = sx + card["at"]
            ax = min(max(tx, box[0] + 12), box[2] - 12)
            if edge == "bottom":
                leader(d, (ax, box[3]), (tx, sy + 8), card["color"])
            else:
                leader(d, (ax, box[1]), (tx, sy + strip.height - 8), card["color"])
        return placed

    place_row(above, y, "bottom")
    place_row(below, sy + strip.height + 12, "top")
    y = sy + strip.height + 12 + below_h + 22

    y = section(d, y, 2, "WHAT EACH PAGE IS FOR", "Touch on the picture. Encoders underneath.")
    rows = [
        ("Perform", full, "Drag the pads. Tap a step, then turn SELECT for pitch.",
         ["Cutoff", "Resonance", "Env Mod", "Decay", "Accent", "Volume"]),
        ("Voice", pages["Voice"], "Drag the graph: across for cutoff, up for resonance.",
         ["Waveform", "Tuning", "Filter", "Peak Spread", "Drive", "Accent Decay"]),
        ("Slide", pages["Slide"], "Tap TB-3PO or 303. Drag gate length, octave or transpose.",
         ["Slide", "Slide Time", "Gate", "Octave", "Transpose", "—"]),
        ("LFO", pages["LFO"], "Tap a waveform. Drag for rate and depth. Tap X or Y to lock an axis.",
         ["Pitch Amount", "Pitch Speed", "Cutoff Amount", "Cutoff Speed", "Pitch Shape", "Cutoff Shape"]),
        ("Pattern", pages["Pattern"], "Tap a step. Drag pitch, or paint Gate, Accent and Slide.",
         ["Pitch", "Gate", "Accent", "Slide", "—", "—"]),
        ("Clock", pages["Clock"], "The ruler shows swing against a straight grid. Drag the values on the page.",
         ["Division", "Swing", "Reset", "Steps", "Mode", "—"]),
    ]
    name_font = font(22, True)
    touch_font = font(15)
    chip_font = font(14)
    chip_num = font(14, True)
    for name, page, touch, encoders in rows:
        d.text((48, y), name, font=name_font, fill=TITLE)
        name_w = d.textlength(name, font=name_font)
        d.text((48 + name_w + 14, y + 6), touch, font=touch_font, fill=MUTED)
        y += 34
        thumb_w = W - 96
        thumb = page.resize((thumb_w, int(page.height * thumb_w / page.width)), Image.Resampling.NEAREST)
        img.paste(thumb, (48, y))
        d.rectangle((47, y - 1, 48 + thumb.width, y + thumb.height), outline=(58, 64, 88))
        y += thumb.height + 8
        d.text((48, y), "Encoders 1–6", font=font(14, True), fill=VIOLET)
        y += 20
        chip_x = 48
        chip_h = 22
        for n, label in enumerate(encoders, 1):
            if label == "—":
                continue
            num = str(n)
            num_w = d.textlength(num, font=chip_num)
            label_w = d.textlength(label, font=chip_font)
            box_w = int(round(8 + num_w + 7 + label_w + 8))
            if chip_x + box_w > W - 48:
                chip_x = 48
                y += chip_h + 6
            box = (chip_x, y, chip_x + box_w, y + chip_h)
            rounded(d, box, CARD, CARD_EDGE, 6, 1)
            nx, ny, _, nh = glyph_origin(d, num, chip_num)
            lx, ly, _, _ = glyph_origin(d, label, chip_font)
            text_y = y + (chip_h - nh) / 2
            d.text((chip_x + 8 - nx, text_y - ny), num, font=chip_num, fill=CYAN)
            d.text((chip_x + 8 + num_w + 7 - lx, text_y - ly), label, font=chip_font, fill=TEXT)
            chip_x += box_w + 6
        y += chip_h + 16

    note = "Tap Edit on any page. The encoders become Seed Mode, Seed, Mutate, Density, Scale and Root. Tap Edit again for the page’s own six."
    note_font = font(15)
    title_font = font(16, True)
    _, _, note_w, note_h = glyph_origin(d, note, note_font)
    _, _, title_w, title_h = glyph_origin(d, "Pattern Generation", title_font)
    card_h = 8 + title_h + 3 + note_h + 8
    card_w = int(round(max(note_w, title_w))) + 28
    rounded(d, (48, y, 48 + card_w, y + card_h), (16, 22, 34), (40, 62, 88), 8, 1)
    tox, toy, _, _ = glyph_origin(d, "Pattern Generation", title_font)
    nox, noy, _, _ = glyph_origin(d, note, note_font)
    d.text((62 - tox, y + 8 - toy), "Pattern Generation", font=title_font, fill=CYAN)
    d.text((62 - nox, y + 8 + title_h + 3 - noy), note, font=note_font, fill=TEXT)
    y += card_h + 16
    d.text((48, y), "hdslave Slink", font=font(16, True), fill=MUTED)
    d.text((W - 48 - d.textlength("Encoders are on the host. The picture is the plug-in’s own page.", font=font(15)), y),
           "Encoders are on the host. The picture is the plug-in’s own page.", font=font(15), fill=MUTED)
    y += 40

    img = img.crop((0, 0, W, y))
    img.save(OUT, "PNG", optimize=True)
    webp = OUT.with_suffix(".webp")
    img.save(webp, "WEBP", lossless=True, quality=100)
    print(f"wrote {OUT} {img.size} and {webp}")


if __name__ == "__main__":
    main()
