# SPDX-License-Identifier: GPL-3.0-or-later
"""bluetooth-icon.png: the Bluetooth page's Settings tile, in the style of the
stock tiles (shuffle, repeat...), on transparent, 320 x 320.

The stock tiles are 8-bit masks the panel paints in white over its dark box:
a glyph shading from ~232 at the top to ~148 at the bottom, ringed by a faint
glow (~55, ~27, ~4 at 1, 2, 3 px out). This draws the rune the same way, as
white with that mask as alpha, so the box shows through the glow instead of
an opaque dark outline.

The rune is the path from Wikimedia Commons' File:Bluetooth.svg, widened about
its spine and with blunted tips so it holds up at 78 px. Not part of the build
(needs numpy, Pillow and ImageMagick); rerun it after changing the look:

    python3 src/ui/make_bluetooth_icon.py src/ui/bluetooth-icon.png
"""
import subprocess, sys, tempfile
from pathlib import Path
import numpy as np
from PIL import Image, ImageFilter

out = Path(sys.argv[1])
STROKE = float(sys.argv[2]) if len(sys.argv) > 2 else 85   # svg units (Wikimedia: 53)
WIDEN = float(sys.argv[3]) if len(sys.argv) > 3 else 1.5    # rune width about its spine
MITER = float(sys.argv[4]) if len(sys.argv) > 4 else 1.5    # stroke-miterlimit (svg default 4)
POINTS = [(157, 330), (462, 637), (315, 815), (315, 179), (462, 349), (157, 648)]
PATH = "M" + " L".join(f"{315 + (x - 315) * WIDEN:.1f} {y}" for x, y in POINTS)
SS = 4
N = 320 * SS
K = 320 / 78                 # 320-canvas px per tile px
GLYPH = 48 * K               # stock glyphs span ~rows 12..60 of 78
TOP = 12 * K
s = GLYPH / (815 - 179)      # rune spans y 179..815 in Bluetooth.svg
cx = 315         # rune's horizontal centre in svg units

def draw(s, top, left=160):
  svg = (f'<svg xmlns="http://www.w3.org/2000/svg" width="{N}" height="{N}">'
         f'<rect width="{N}" height="{N}" fill="#000"/>'
         f'<g transform="translate({left*SS} {top*SS}) scale({s*SS}) translate({-cx} -179)">'
         f'<path d="{PATH}" stroke="#fff" stroke-miterlimit="{MITER}" '
         f'stroke-width="{STROKE}" fill="none"/></g></svg>')
  with tempfile.TemporaryDirectory() as d:
    (Path(d) / "m.svg").write_text(svg)
    subprocess.run(["magick", str(Path(d) / "m.svg"), "-colorspace", "gray",
                    str(Path(d) / "m.png")], check=True)
    return np.asarray(Image.open(Path(d) / "m.png").convert("L"), float) / 255

def bounds(m):
    rows = np.where(m.max(1) > 0.5)[0]
    return rows[0] / SS, (rows[-1] + 1) / SS
first = draw(s, TOP)
a, b = bounds(first)
s *= GLYPH / (b - a)
second = draw(s, TOP)
a, b = bounds(second)
rune = draw(s, TOP - (a - TOP))
# The triangles make the right half heavier than the bare arms on the left:
# centre the ink, not the outline, or the glyph looks pushed right.
ink = (rune.sum(0) * np.arange(N)).sum() / rune.sum() / SS
rune = draw(s, TOP - (a - TOP), 160 - (ink - 160))

def grow(mask, px):
    n = int(round(px * K * SS)) | 1
    return np.asarray(Image.fromarray((mask * 255).astype(np.uint8))
                      .filter(ImageFilter.MaxFilter(n)), float) / 255

y = np.arange(N, dtype=float)[:, None] / SS
t = np.clip((y - TOP) / GLYPH, 0, 1)
fill = 236 - 86 * t                     # stock glyphs: ~232 top, ~148 bottom
gray = 34 * (1 - rune) + fill * rune    # glow ~34 next to the glyph
GLOW = 3.5   # glow diameter, tile px
SOFT = 0.6   # glow blur, tile px
alpha = np.asarray(Image.fromarray((grow(rune, GLOW) * 255).astype(np.uint8))
                   .filter(ImageFilter.GaussianBlur(SOFT * K * SS)), float) / 255
alpha = np.maximum(alpha, rune)
mask = Image.fromarray((gray * alpha).clip(0, 255).astype(np.uint8)).resize((320, 320), Image.BOX)
white = Image.new("L", (320, 320), 255)
Image.merge("RGBA", (white, white, white, mask)).save(out)
