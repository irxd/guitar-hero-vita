# SPDX-License-Identifier: LicenseRef-GDE-PolyForm-NC-1.0.0-plus-terms
# Guitar Dream Engine, https://github.com/mbracali/prj-gd-engine. See LICENSE and LICENSE-ADDITIONAL-TERMS.md.
#
# PLACEHOLDER LiveArea art for the Vita VPK, fully procedural (our own art, no text, no logos):
#   sce_sys/icon0.png                      128x128  bubble icon: five fret-coloured strings on a dark disc
#   sce_sys/livearea/contents/bg.png       840x500  dark stage gradient with the five strings in perspective
#   sce_sys/livearea/contents/startup.png  280x158  the gate's start image
# The final name and art are not chosen yet (docs/port-plan.md); replace these when they are.
# The Vita's LiveArea wants 8-bit palette PNGs, so every image is saved indexed.
#
# Needs Pillow and numpy. Usage: python3 tools/make-livearea-art.py [repo root]
import os
import sys

import numpy as np
from PIL import Image, ImageDraw, ImageFilter

SS = 4  # supersampling factor
FRETS = [(46, 200, 64), (226, 52, 44), (240, 214, 40), (52, 118, 236), (240, 134, 30)]


def backdrop(w, h):
    """Dark blue-violet stage: a soft light from above, darker corners."""
    yy, xx = np.mgrid[0:h, 0:w].astype(np.float32)
    nx, ny = (xx - w / 2) / (w * 0.6), (yy - h * 0.25) / (h * 0.9)
    light = np.exp(-(nx ** 2 + ny ** 2) * 1.6)
    img = np.array([10, 8, 22], np.float32) + light[..., None] * np.array([46, 30, 88], np.float32)
    return Image.fromarray(np.clip(img, 0, 255).astype(np.uint8))


def strings(img, top, bottom, spread_top, spread_bottom, width_top, width_bottom):
    """Five glowing strings from a vanishing span at `top` to a wide span at `bottom`."""
    w, h = img.size
    glow = Image.new("RGB", img.size, (0, 0, 0))
    line = Image.new("RGB", img.size, (0, 0, 0))
    gd, ld = ImageDraw.Draw(glow), ImageDraw.Draw(line)
    for i, c in enumerate(FRETS):
        t = (i - 2) / 2.0
        x0, x1 = w / 2 + t * spread_top, w / 2 + t * spread_bottom
        poly = [(x0 - width_top, top), (x0 + width_top, top), (x1 + width_bottom, bottom), (x1 - width_bottom, bottom)]
        gd.polygon([(x0 - width_top * 4, top), (x0 + width_top * 4, top), (x1 + width_bottom * 4, bottom),
                    (x1 - width_bottom * 4, bottom)], fill=tuple(v // 2 for v in c))
        ld.polygon(poly, fill=c)
    glow = glow.filter(ImageFilter.GaussianBlur(w / 60))
    out = np.asarray(img, np.float32) + np.asarray(glow, np.float32) * 0.9 + np.asarray(line, np.float32)
    # Fade the strings into the distance.
    yy = np.mgrid[0:h, 0:w][0].astype(np.float32)
    fade = np.clip((yy - top) / max(1, bottom - top), 0, 1) ** 0.8
    base = np.asarray(img, np.float32)
    out = base + (out - base) * fade[..., None]
    return Image.fromarray(np.clip(out, 0, 255).astype(np.uint8))


def scene(w, h, top, spread_top, spread_bottom, wt, wb):
    W, H = w * SS, h * SS
    img = strings(backdrop(W, H), top * H, H, spread_top * W, spread_bottom * W, wt * W, wb * W)
    return img.resize((w, h), Image.LANCZOS)


def icon(size=128):
    S = size * SS
    img = scene(size, size, 0.12, 0.05, 0.2, 0.004, 0.018).resize((S, S), Image.LANCZOS)
    mask = Image.new("L", (S, S), 0)
    ImageDraw.Draw(mask).ellipse((S * 0.03, S * 0.03, S * 0.97, S * 0.97), fill=255)
    ring = Image.new("L", (S, S), 0)
    ImageDraw.Draw(ring).ellipse((S * 0.03, S * 0.03, S * 0.97, S * 0.97), outline=255, width=int(S * 0.025))
    out = Image.composite(img, Image.new("RGB", (S, S), (0, 0, 0)), mask)
    out = Image.composite(Image.new("RGB", (S, S), (150, 120, 220)), out, ring)
    return out.resize((size, size), Image.LANCZOS)


def save_indexed(img, path):
    pal = img.quantize(colors=256, method=Image.Quantize.MAXCOVERAGE)
    img.quantize(palette=pal, dither=Image.Dither.FLOYDSTEINBERG).save(path, optimize=True)
    print("wrote", path)


def main():
    root = sys.argv[1] if len(sys.argv) > 1 else os.path.join(os.path.dirname(__file__), "..")
    save_indexed(icon(), os.path.join(root, "sce_sys/icon0.png"))
    save_indexed(scene(840, 500, 0.30, 0.04, 0.16, 0.0012, 0.006), os.path.join(root, "sce_sys/livearea/contents/bg.png"))
    save_indexed(scene(280, 158, 0.15, 0.06, 0.22, 0.002, 0.01), os.path.join(root, "sce_sys/livearea/contents/startup.png"))


if __name__ == "__main__":
    main()
