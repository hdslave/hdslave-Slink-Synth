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


def callout(draw, box, title, body, color):
    rounded(draw, box, CARD, CARD_EDGE, 12, 1)
    draw.rectangle((box[0], box[1] + 10, box[0] + 3, box[3] - 10), fill=color)
    draw.text((box[0] + 16, box[1] + 8), title, font=font(18, True), fill=color)
    y = box[1] + 32
    for line in wrap(draw, body, font(15), box[2] - box[0] - 28):
        draw.text((box[0] + 16, y), line, font=font(15), fill=TEXT)
        y += 18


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
    ix, iy = 660, y
    img.paste(full, (ix, iy))
    d.rectangle((ix - 1, iy - 1, ix + full.width, iy + full.height), outline=(58, 64, 88))

    left = [
        ("SLINK wordmark", "The title in the header. It is not a control.", (100, 28), CYAN),
        ("Seed", "Tap the number to recall the previous seed.", (48, 72), CYAN),
        ("Barcode", "Drag to set the seed. The first manual edit locks it.", (130, 74), CYAN),
        ("Filter pad", "Drag across for cutoff, up for resonance.", (190, 165), VIOLET),
        ("Sequence", "Tap a step, then turn SELECT to change its pitch.", (220, 228), VIOLET),
        ("Scale and root", "Shown in the footer. Change them from Pattern Generation.", (70, 266), CYAN),
    ]
    right = [
        ("Crown", "Tap to hold the camera. Shift is not required.", (352, 48), CYAN),
        ("Step counter", "The playing step and length. Tap it to switch halves of a long pattern.", (575, 42), CYAN),
        ("Play / Sync", "Starts a local preview. The host transport takes over and it reads Sync.", (664, 74), CYAN),
        ("Regen", "A new seed, even when the pattern is locked.", (742, 64), CYAN),
        ("Edit", "Puts Pattern Generation on the six encoders. Tap again to restore the page.", (742, 90), VIOLET),
        ("Smiley", "Folds the artwork into the compact header. Tap again to bring it back.", (748, 26), CYAN),
        ("Page tabs", "Perform, Voice, Slide, LFO, Pattern and Clock.", (560, 266), VIOLET),
    ]
    left_top = iy
    for i, (title, body, target, color) in enumerate(left):
        box = (36, left_top + i * 64, 630, left_top + i * 64 + 58)
        callout(d, box, title, body, color)
        leader(d, (box[2], (box[1] + box[3]) // 2), (ix + target[0], iy + target[1]), color)
    right_top = iy
    for i, (title, body, target, color) in enumerate(right):
        box = (ix + full.width + 28, right_top + i * 58, W - 36, right_top + i * 58 + 52)
        callout(d, box, title, body, color)
        leader(d, (box[0], (box[1] + box[3]) // 2), (ix + target[0], iy + target[1]), color)

    y = max(iy + full.height, left_top + len(left) * 64, right_top + len(right) * 58) + 28
    d.text((48, y), "The six encoders sit on the host strip under this page. Their names change with the tab, and with Edit.", font=font(16), fill=MUTED)
    y += 36

    y = section(d, y, 1, "COMPACT HEADER", "The smiley folds the artwork away")
    strip = compact.crop((0, 0, 780, 40)).resize((1716, 88), Image.Resampling.NEAREST)
    sx, sy = (W - strip.width) // 2, y + 118
    img.paste(strip, (sx, sy))
    d.rectangle((sx - 1, sy - 1, sx + strip.width, sy + strip.height), outline=(58, 64, 88))
    scale = 1716 / 780

    def slot_box(index, count, top, height):
        gap = 16
        width = (strip.width - gap * (count - 1)) // count
        left = sx + index * (width + gap)
        return (left, top, left + width, top + height)

    above = [
        ("Wordmark", "Same lettering, smaller, sharing the seed’s key.", 70),
        ("Seed and barcode", "Tap the number to go back. Drag the bars to set it.", 200),
        ("Crown", "Fills its plate. Tap it to hold the camera.", 316),
    ]
    below = [
        ("Step", "Counter, length and the pitch trace.", 450),
        ("Play", "Same transport key, sitting in the strip.", 584),
        ("Regen", "A new seed.", 656),
        ("Edit", "Pattern Generation on the encoders.", 714),
        ("Smiley", "Brings the artwork back.", 758),
    ]
    for i, (title, body, x) in enumerate(above):
        box = slot_box(i, 3, sy - 108, 92)
        callout(d, box, title, body, CYAN)
        leader(d, ((box[0] + box[2]) // 2, box[3]), (sx + int(x * scale), sy + 10), CYAN)
    for i, (title, body, x) in enumerate(below):
        box = slot_box(i, 5, sy + strip.height + 18, 84)
        callout(d, box, title, body, VIOLET)
        leader(d, ((box[0] + box[2]) // 2, box[1]), (sx + int(x * scale), sy + strip.height - 8), VIOLET)
    y = sy + strip.height + 130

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
    for name, page, touch, encoders in rows:
        d.text((48, y), name, font=font(22, True), fill=TITLE)
        d.text((220, y + 4), touch, font=font(16), fill=MUTED)
        y += 36
        thumb_w = W - 96
        thumb = page.resize((thumb_w, int(page.height * thumb_w / page.width)), Image.Resampling.NEAREST)
        img.paste(thumb, (48, y))
        d.rectangle((47, y - 1, 48 + thumb.width, y + thumb.height), outline=(58, 64, 88))
        y += thumb.height + 12
        d.text((48, y), "Encoders 1–6", font=font(15, True), fill=VIOLET)
        y += 26
        chip_x = 48
        for n, label in enumerate(encoders, 1):
            if label == "—":
                continue
            label_w = int(d.textlength(label, font=font(15))) + 52
            if chip_x + label_w > W - 48:
                chip_x = 48
                y += 36
            box = (chip_x, y, chip_x + label_w, y + 30)
            rounded(d, box, CARD, CARD_EDGE, 8, 1)
            d.text((chip_x + 10, y + 6), f"{n}", font=font(15, True), fill=CYAN)
            d.text((chip_x + 32, y + 6), label, font=font(15), fill=TEXT)
            chip_x += label_w + 10
        y += 52

    y += 8
    rounded(d, (48, y, W - 48, y + 78), (16, 22, 34), (40, 62, 88), 12, 1)
    d.text((68, y + 12), "Pattern Generation", font=font(18, True), fill=CYAN)
    d.text((68, y + 40), "Tap Edit on any page. The encoders become Seed Mode, Seed, Mutate, Density, Scale and Root. Tap Edit again for the page’s own six.", font=font(16), fill=TEXT)
    y += 100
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
