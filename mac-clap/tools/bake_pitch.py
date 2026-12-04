"""Bake desktop score notes from the original chrome lettering at four times panel resolution."""
import argparse
import base64
from pathlib import Path
import struct

from playwright.sync_api import sync_playwright

root = Path(__file__).resolve().parents[2]
parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument('--chromium', help='Chromium executable')
args = parser.parse_args()
with sync_playwright() as playwright:
    browser = playwright.chromium.launch(executable_path=args.chromium)
    page = browser.new_page()
    for script in ('lettering.js', 'razor-choir.js'):
        page.add_script_tag(path=root / 'tools/sp16_thorn' / script)
    packets = []
    for semitone in range(-256, 257):
        image = page.evaluate("""pitch => {
            const note = ['C','C#','D','D#','E','F','F#','G','G#','A','A#','B'][(pitch%12+12)%12];
            const canvas = document.createElement('canvas');
            canvas.width = 38*4;
            canvas.height = 31*4;
            const ctx = canvas.getContext('2d');
            ctx.scale(4,4);
            ctx.fillStyle = '#000';
            ctx.fillRect(0,0,38,31);
            scorePitch(ctx,note+(Math.floor(pitch/12)-1),19,15.5,23,37);
            return canvas.toDataURL().split(',')[1];
        }""", semitone + 36)
        packets.append(base64.b64decode(image))
    browser.close()
offsets = [4 * (len(packets) + 1)]
for packet in packets:
    offsets.append(offsets[-1] + len(packet))
(root / 'mac-clap/assets/desktop-pitch.bank').write_bytes(
    struct.pack(f'<{len(offsets)}I', *offsets) + b''.join(packets))
