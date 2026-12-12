# SPDX-License-Identifier: GPL-3.0-or-later
"""Home screen background of the app tile (docs/PACKAGING.md "Tło na ekranie głównym"): 3840x2160, drawn here (no
third-party art) in the colours of the icon (scripts/native_app.py ICON_SCRIPT). The console shows the title and the
icon over the left part, so the motif sits on the right. Run with the render Python (Pillow):
    home_background.py <out.png> <out.rgba>
The .rgba file (raw RGBA8) is the input of packaging/bc7_dds.c."""
import math
import random
import sys

from PIL import Image, ImageDraw, ImageFilter

W, H = 3840, 2160
NAVY, DEEP, ACCENT = (23, 38, 56), (9, 16, 27), (126, 204, 239)


def lerp(a, b, t):
    return tuple(int(round(a[i] + (b[i] - a[i]) * t)) for i in range(3))


def render():
    # Base: a vertical gradient (lighter navy at the top) with a soft vignette toward the corners.
    base = Image.new("RGB", (W, H))
    px = base.load()
    for y in range(H):
        row = lerp(NAVY, DEEP, (y / H) ** 1.2)
        for x in range(0, W, 8):
            d = math.hypot((x - W * 0.62) / W, (y - H * 0.45) / H)
            c = lerp(row, DEEP, min(1.0, max(0.0, d - 0.25) * 1.1))
            for k in range(8):
                px[x + k, y] = c
    # Glow behind the motif.
    glow = Image.new("L", (W, H), 0)
    ImageDraw.Draw(glow).ellipse((W * 0.50, H * 0.12, W * 0.92, H * 0.82), fill=120)
    glow = glow.filter(ImageFilter.GaussianBlur(260))
    base = Image.composite(Image.new("RGB", (W, H), lerp(NAVY, ACCENT, 0.35)), base, glow)
    # Diagonal light bands.
    bands = Image.new("L", (W, H), 0)
    d = ImageDraw.Draw(bands)
    for i, (x0, w, a) in enumerate([(1500, 220, 26), (2050, 90, 20), (2500, 340, 16), (3150, 140, 22)]):
        d.polygon([(x0, 0), (x0 + w, 0), (x0 + w - 900, H), (x0 - 900, H)], fill=a)
    bands = bands.filter(ImageFilter.GaussianBlur(40))
    base = Image.composite(Image.new("RGB", (W, H), ACCENT), base, bands)
    # Faint game-card grid fading out to the left (the library), behind the monitor.
    cards = Image.new("L", (W, H), 0)
    d = ImageDraw.Draw(cards)
    rnd = random.Random(67)
    cw, ch, gap = 300, 450, 56
    for row in range(-1, 6):
        for col in range(14):
            x = 900 + col * (cw + gap) + (row % 2) * 120
            y = 40 + row * (ch + gap)
            fade = max(0.0, min(1.0, (x - 1100) / 1400))
            a = int(fade * rnd.choice((10, 14, 18)))
            if a:
                d.rounded_rectangle((x, y, x + cw, y + ch), radius=28, fill=a)
    base = Image.composite(Image.new("RGB", (W, H), ACCENT), base, cards)
    # The monitor of the icon, large, with a soft glow of its outline.
    mx, my, mw, mh = 2300, 520, 1180, 760
    outline = Image.new("L", (W, H), 0)
    d = ImageDraw.Draw(outline)
    d.rounded_rectangle((mx, my, mx + mw, my + mh), radius=70, outline=255, width=26)
    d.rectangle((mx + mw // 2 - 95, my + mh, mx + mw // 2 + 95, my + mh + 170), fill=255)
    d.rounded_rectangle((mx + mw // 2 - 300, my + mh + 160, mx + mw // 2 + 300, my + mh + 205), radius=22, fill=255)
    halo = outline.filter(ImageFilter.GaussianBlur(48)).point(lambda v: int(v * 0.55))
    base = Image.composite(Image.new("RGB", (W, H), ACCENT), base, halo)
    base = Image.composite(Image.new("RGB", (W, H), ACCENT), base, outline.point(lambda v: int(v * 0.85)))
    # A controller-like play mark on the screen of the monitor.
    play = Image.new("L", (W, H), 0)
    cx, cy, r = mx + mw // 2, my + mh // 2, 150
    ImageDraw.Draw(play).polygon([(cx - r * 0.6, cy - r), (cx - r * 0.6, cy + r), (cx + r, cy)], fill=170)
    play = play.filter(ImageFilter.GaussianBlur(2))
    base = Image.composite(Image.new("RGB", (W, H), (237, 244, 248)), base, play)
    return base


def main():
    if len(sys.argv) != 3:
        raise SystemExit("usage: home_background.py <out.png> <out.rgba>")
    image = render()
    image.save(sys.argv[1])
    with open(sys.argv[2], "wb") as out:
        out.write(image.convert("RGBA").tobytes())


if __name__ == "__main__":
    main()
