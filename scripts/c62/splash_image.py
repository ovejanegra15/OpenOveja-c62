#!/usr/bin/env python3
# SPDX-FileCopyrightText: Copyright 2020-2026 OpenOveja-c62 Contributors
#
# SPDX-License-Identifier: GPL-3.0-or-later
"""
Draws the OpenOveja-C62 boot picture (blue sky, green meadow and a sheep) and
writes it as a C header.

    python3 scripts/c62/splash_image.py

Output:
    openoveja-c62/include/ui/splash_image.h   the picture, palette indexed
    scripts/c62/splash_image.png              preview of the picture
    scripts/c62/splash_preview.png            preview with the boot text on it

Edit the draw() function to change the picture, run the script, and rebuild.
The text "OpenOveja-C62" is printed by the firmware (ui_drawSplashScreen) over
the dark strip at the bottom, so keep that strip.
"""

import math
import os
import random
import sys

from PIL import Image, ImageDraw, ImageFont

W, H = 160, 128          # screen of the C62
SS = 6                   # supersampling: draw big, shrink for smooth edges
MAX_COLORS = 128         # palette size, one byte per pixel in the firmware


def lerp(a, b, t):
    return tuple(int(round(a[i] + (b[i] - a[i]) * t)) for i in range(3))


def draw():
    img = Image.new("RGB", (W * SS, H * SS))
    d = ImageDraw.Draw(img, "RGBA")

    def s(v):
        return int(round(v * SS))

    def ellipse(cx, cy, rx, ry, fill, outline=None, width=0):
        d.ellipse([s(cx - rx), s(cy - ry), s(cx + rx), s(cy + ry)],
                  fill=fill, outline=outline, width=s(width) if width else 0)

    def rect(x0, y0, x1, y1, fill, r=0):
        if r:
            d.rounded_rectangle([s(x0), s(y0), s(x1), s(y1)], radius=s(r),
                                fill=fill)
        else:
            d.rectangle([s(x0), s(y0), s(x1), s(y1)], fill=fill)

    horizon = 74

    # ---- sky: deep blue at the top, pale near the horizon -----------------
    top, bottom = (34, 112, 214), (170, 220, 247)
    for y in range(s(horizon) + 2):
        d.line([(0, y), (W * SS, y)], fill=lerp(top, bottom, y / s(horizon)))

    # ---- sun with a soft glow ---------------------------------------------
    for r, a in ((19, 40), (15, 70), (12, 110)):
        ellipse(136, 20, r, r, (255, 244, 170, a))
    ellipse(136, 20, 9, 9, (255, 226, 80))

    # ---- clouds -------------------------------------------------------------
    def cloud(cx, cy, k=1.0):
        for dx, dy, rx, ry in ((-12, 2, 9, 6), (-4, -3, 10, 8), (6, -2, 11, 8),
                               (14, 3, 8, 5), (0, 4, 18, 5)):
            ellipse(cx + dx * k, cy + dy * k, rx * k, ry * k, (255, 255, 255))
        ellipse(cx, cy + 6 * k, 17 * k, 3 * k, (214, 232, 250, 150))

    cloud(32, 22, 1.0)
    cloud(92, 38, 0.8)
    cloud(146, 44, 0.55)

    # ---- distant hills --------------------------------------------------------
    d.polygon([(0, s(horizon + 6)), (0, s(66))] +
              [(s(x), s(66 - 9 * math.sin(math.pi * x / 70) ** 2 + 0))
               for x in range(0, 71, 5)] +
              [(s(70), s(horizon + 6))], fill=(88, 168, 98))
    d.polygon([(s(50), s(horizon + 6))] +
              [(s(x), s(62 - 11 * math.sin(math.pi * (x - 50) / 110) ** 2))
               for x in range(50, 161, 5)] +
              [(s(160), s(horizon + 6))], fill=(72, 154, 84))

    # ---- meadow: gradient, from light green to darker green --------------------
    g0, g1 = (96, 188, 70), (36, 128, 52)
    for y in range(s(horizon), H * SS):
        d.line([(0, y), (W * SS, y)],
               fill=lerp(g0, g1, (y - s(horizon)) / (H * SS - s(horizon))))

    # light mowing stripes, wider toward the viewer
    for i in range(-6, 14):
        x0 = 80 + i * 14
        x1 = 80 + i * 14 + 7
        d.polygon([(s(80 + (x0 - 80) * 0.15), s(horizon)),
                   (s(80 + (x1 - 80) * 0.15), s(horizon)),
                   (s(80 + (x1 - 80) * 1.9), s(H)),
                   (s(80 + (x0 - 80) * 1.9), s(H))],
                  fill=(255, 255, 255, 14))

    # ---- dark strip for the boot text (rows 108-127) ----------------------------
    for y in range(s(108), H * SS):
        t = (y - s(108)) / (H * SS - s(108))
        d.line([(0, y), (W * SS, y)],
               fill=lerp((30, 108, 44), (18, 78, 34), t) + (255,))
    d.line([(0, s(108)), (W * SS, s(108))], fill=(120, 205, 95, 160), width=s(1))

    # ---- grass tufts and flowers --------------------------------------------------
    rnd = random.Random(62)
    for _ in range(70):
        x = rnd.uniform(0, W)
        y = rnd.uniform(horizon + 4, 106)
        k = 0.6 + (y - horizon) / 40
        shade = rnd.choice(((30, 120, 50), (60, 150, 60), (24, 104, 44)))
        for dx in (-1.2, 0, 1.2):
            d.line([(s(x + dx * k), s(y)), (s(x + dx * k * 1.7), s(y - 3.2 * k))],
                   fill=shade, width=s(0.9))
    for _ in range(16):
        x = rnd.uniform(4, W - 4)
        y = rnd.uniform(horizon + 10, 104)
        if 4 < x < 160 and 56 < y < 108 and (x < 112 or y > 58):
            continue                       # keep the sheep's area clean
        c = rnd.choice(((255, 236, 90), (255, 255, 255), (255, 150, 190)))
        ellipse(x, y, 1.1, 1.1, c)
        ellipse(x, y, 0.45, 0.45, (230, 120, 20))

    # ---- the sheep: body seen from the side, head turned to us, shouting -----------
    cx, base = 42, 103                      # centre x and ground level
    up = 8                                  # body raised so the legs show

    # shadow on the grass
    ellipse(cx + 3, base + 3, 34, 4.8, (14, 70, 30, 150))

    # legs: dark, a little shorter at the back for depth
    leg = (44, 42, 48)
    for lx, top_y, bot_y in ((cx - 22, 84, base - 1), (cx - 12, 86, base + 1),
                             (cx + 10, 86, base + 1), (cx + 20, 84, base - 1)):
        rect(lx - 2.6, top_y, lx + 2.6, bot_y, leg, r=1.3)
        rect(lx - 3.0, bot_y - 2.8, lx + 3.0, bot_y + 0.8, (22, 22, 26), r=1.1)

    # woolly body: overlapping circles with soft shading underneath
    wool = (252, 252, 250)
    shade = (200, 210, 222)
    blobs = [(-24, 80 - up, 11), (-12, 71 - up, 13), (2, 68 - up, 14),
             (16, 71 - up, 13), (26, 80 - up, 11), (-22, 90 - up, 10),
             (-8, 92 - up, 11), (8, 93 - up, 11), (22, 90 - up, 10),
             (-2, 80 - up, 15), (-16, 81 - up, 12), (14, 81 - up, 13)]
    for bx, by, br in blobs:
        ellipse(cx + bx, by + 2.4, br + 0.5, br + 0.5, shade)       # shade layer
    for bx, by, br in blobs:
        ellipse(cx + bx, by, br, br, wool)
    # curly highlights
    for bx, by in ((-14, 70), (0, 65), (14, 69), (22, 77), (-22, 78), (-4, 78),
                   (8, 84)):
        by -= up
        d.arc([s(cx + bx - 3), s(by - 3), s(cx + bx + 3), s(by + 3)], 200, 340,
              fill=(210, 220, 232), width=s(0.8))

    # tail tuft
    ellipse(cx - 35, 78 - up, 4.6, 4.6, wool)
    ellipse(cx - 35, 79.6 - up, 4.3, 3.6, shade + (130,))

    # head, seen from the front: two eyes, ears out to the sides, open mouth
    k = 1.22                                # head scale
    hx, hy = cx + 41, 76 - up
    ear = (34, 33, 38)
    for sg in (-1, 1):                                               # ears
        ellipse(hx + sg * 13.2 * k, hy + 1.2 * k, 7.4 * k, 3.4 * k, ear)
        ellipse(hx + sg * 12.8 * k, hy + 1.0 * k, 4.4 * k, 1.6 * k, (150, 112, 118))
    ellipse(hx - 2, hy + 12 * k, 11 * k, 7 * k, (46, 44, 52))        # neck
    ellipse(hx, hy + 3 * k, 12.2 * k, 14.2 * k, (46, 44, 52))        # head
    ellipse(hx, hy + 2 * k, 10.8 * k, 12.8 * k, (62, 60, 68))        # face light
    ellipse(hx, hy + 10.5 * k, 7.2 * k, 5.6 * k, (150, 126, 128))    # muzzle
    ellipse(hx - 2.6 * k, hy + 7.0 * k, 0.9 * k, 0.7 * k, (60, 38, 42))   # nostrils
    ellipse(hx + 2.6 * k, hy + 7.0 * k, 0.9 * k, 0.7 * k, (60, 38, 42))
    ellipse(hx, hy + 12.2 * k, 5.6 * k, 5.2 * k, (86, 16, 30))       # wide open mouth
    ellipse(hx, hy + 14.8 * k, 4.0 * k, 2.5 * k, (236, 110, 132))    # tongue
    for sg in (-1, 1):                                               # two eyes
        ex = hx + sg * 5.6 * k
        ellipse(ex, hy - 1.6 * k, 3.5 * k, 3.8 * k, (255, 255, 255))
        ellipse(ex + sg * 0.3, hy - 1.2 * k, 1.8 * k, 2.1 * k, (10, 10, 12))
        ellipse(ex + sg * 0.3 + 0.7, hy - 2.2 * k, 0.65 * k, 0.65 * k, (255, 255, 255))
        d.line([(s(ex - 3.4 * k), s(hy - 6.0 * k)), (s(ex + 3.4 * k), s(hy - 7.4 * k))]
               if sg > 0 else
               [(s(ex - 3.4 * k), s(hy - 7.4 * k)), (s(ex + 3.4 * k), s(hy - 6.0 * k))],
               fill=(30, 29, 34), width=s(1.1))                      # raised eyebrow
    for bx, by, br in ((-6, -12, 5.0), (0, -14, 5.8), (6, -12, 5.0),
                       (-2, -9.5, 4.0), (3, -9.5, 4.0)):
        ellipse(hx + bx * k, hy + by * k, br * k, br * k, wool)      # forehead tuft

    # ---- speech bubble: "BEEE!!!" --------------------------------------------------
    bx0, by0, bx1, by1 = 114, 62, 158, 88
    tail = [(bx0 + 1, 73), (bx0 + 1, 81), (hx + 7.5 * k, hy + 12.5 * k)]
    ink, paper = (44, 44, 52), (255, 255, 255)
    for grow, col in ((1.3, ink), (0, paper)):
        d.rounded_rectangle([s(bx0 - grow), s(by0 - grow), s(bx1 + grow), s(by1 + grow)],
                            radius=s(7 + grow), fill=col)
        d.polygon([(s(x), s(y)) for x, y in tail], fill=col,
                  outline=col, width=s(grow * 1.4) if grow else 0)
    d.line([(s(bx0 + 0.4), s(74.2)), (s(bx0 + 0.4), s(79.8))], fill=paper, width=s(2.6))
    try:
        font = ImageFont.truetype("DejaVuSans-Bold.ttf", s(10.0))
    except OSError:
        font = ImageFont.load_default()
    d.text((s((bx0 + bx1) / 2), s((by0 + by1) / 2 + 0.4)), "BEEE!!!", font=font,
           fill=(196, 28, 40), anchor="mm")

    return img.resize((W, H), Image.LANCZOS)


def quantize(img):
    q = img.quantize(colors=MAX_COLORS, method=Image.Quantize.MEDIANCUT,
                     dither=Image.Dither.NONE)
    pal = q.getpalette()[:MAX_COLORS * 3]
    return q, [tuple(pal[i:i + 3]) for i in range(0, len(pal), 3)]


def write_header(path, q, palette):
    data = list(q.tobytes())
    used = sorted(set(data))
    remap = {old: new for new, old in enumerate(used)}
    pal = [palette[i] for i in used]

    out = []
    out.append("/*")
    out.append(" * SPDX-FileCopyrightText: Copyright 2020-2026 OpenOveja-c62 Contributors")
    out.append(" *")
    out.append(" * SPDX-License-Identifier: GPL-3.0-or-later")
    out.append(" */")
    out.append("")
    out.append("/* Written by scripts/c62/splash_image.py: edit that, not this */")
    out.append("")
    out.append("#ifndef SPLASH_IMAGE_H")
    out.append("#define SPLASH_IMAGE_H")
    out.append("")
    out.append("#include <stdint.h>")
    out.append("")
    out.append("#define SPLASH_IMAGE_W %d" % W)
    out.append("#define SPLASH_IMAGE_H %d" % H)
    out.append("")
    out.append("/* Colours: r, g, b */")
    out.append("static const uint8_t splashImagePalette[%d][3] = {" % len(pal))
    for r, g, b in pal:
        out.append("    { %d, %d, %d }," % (r, g, b))
    out.append("};")
    out.append("")
    out.append("/* A palette index per pixel, row by row */")
    out.append("static const uint8_t splashImage[SPLASH_IMAGE_W * SPLASH_IMAGE_H] = {")
    for y in range(H):
        row = ", ".join(str(remap[data[y * W + x]]) for x in range(W))
        out.append("    " + row + ",")
    out.append("};")
    out.append("")
    out.append("#endif /* SPLASH_IMAGE_H */")
    out.append("")
    with open(path, "w") as f:
        f.write("\n".join(out))
    return len(pal)


def main():
    here = os.path.dirname(os.path.abspath(__file__))
    root = os.path.abspath(os.path.join(here, "..", ".."))
    img = draw()
    q, palette = quantize(img)

    n = write_header(os.path.join(root, "openoveja-c62", "include", "ui",
                                  "splash_image.h"), q, palette)

    shown = q.convert("RGB")                       # what the radio will show
    shown.save(os.path.join(here, "splash_image.png"))

    # preview with the boot text, only to judge the layout
    prev = shown.resize((W * 4, H * 4), Image.NEAREST)
    pd = ImageDraw.Draw(prev)
    try:
        font = ImageFont.truetype("DejaVuSans.ttf", 44)
    except OSError:
        font = ImageFont.load_default()
    text = "OpenOveja-C62"
    tw = pd.textlength(text, font=font)
    pd.text(((W * 4 - tw) / 2, 122 * 4 - 40), text, font=font, fill=(255, 255, 255))
    prev.save(os.path.join(here, "splash_preview.png"))

    print("palette: %d colours, picture: %dx%d" % (n, W, H))


if __name__ == "__main__":
    sys.exit(main())
