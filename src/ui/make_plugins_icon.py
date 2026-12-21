# SPDX-License-Identifier: GPL-3.0-or-later
"""plugins-icon.png: the Settings > Plugins row's tile (its right panel), in
the style of the stock tiles, bluetooth-icon.png and usb-icon.png, on
transparent, 320 x 320.

As make_usb_icon.py: an 8-bit mask the panel paints in white over its dark
box, the glyph shading from ~236 at its top to ~150 at its bottom, ringed by
a faint glow, so the box shows through the glow.

The glyph is the puzzle piece from Font Awesome Free 5.15.4
(solid/puzzle-piece.svg), by Fonticons, Inc., https://fontawesome.com,
licensed CC BY 4.0 (https://creativecommons.org/licenses/by/4.0/); drawn
here filled, scaled and shaded and placed by its centre of mass, otherwise unchanged. Not part of the build
(needs Pillow and ImageMagick); rerun it after changing the look:

    python3 src/ui/make_plugins_icon.py src/ui/plugins-icon.png
"""
import subprocess, sys, tempfile
from pathlib import Path
from PIL import Image, ImageChops, ImageFilter

# Font Awesome Free 5.15.4, solid/puzzle-piece.svg (viewBox 0 0 576 512), CC BY 4.0.
PATH = ("M519.442 288.651c-41.519 0-59.5 31.593-82.058 31.593C377.409 320.244 432 144 432 144s-196.288 "
        "80-196.288-3.297c0-35.827 36.288-46.25 36.288-85.985C272 19.216 243.885 0 210.539 0c-34.654 "
        "0-66.366 18.891-66.366 56.346 0 41.364 31.711 59.277 31.711 81.75C175.885 207.719 0 166.758 0 "
        "166.758v333.237s178.635 41.047 178.635-28.662c0-22.473-40-40.107-40-81.471 0-37.456 29.25-56.346 "
        "63.577-56.346 33.673 0 61.788 19.216 61.788 54.717 0 39.735-36.288 50.158-36.288 85.985 0 60.803 "
        "129.675 25.73 181.23 25.73 0 0-34.725-120.101 25.827-120.101 35.962 0 46.423 36.152 86.308 36.152"
        "C556.712 416 576 387.99 576 354.443c0-34.199-18.962-65.792-56.558-65.792z")
BOX = (0.0, 0.0, 576.0, 500.0)  # the path's extent in svg units

out = Path(sys.argv[1])
WIDTH = float(sys.argv[2]) if len(sys.argv) > 2 else 48   # glyph width, tile px (about square)
SS = 4
N = 320 * SS
K = 320 / 78                 # 320-canvas px per tile px
MIDDLE = 36 * K              # stock glyphs span ~rows 12..60 of 78: centre on row 36

x0, y0, x1, y1 = BOX
s = WIDTH * K / (x1 - x0)
left = 160 - (x1 - x0) * s / 2
top = MIDDLE - (y1 - y0) * s / 2

def magick(*args):
    subprocess.run(["magick", *map(str, args)], check=True)

def render(d, left, top):
    (d / "g.svg").write_text(
        f'<svg xmlns="http://www.w3.org/2000/svg" width="{N}" height="{N}">'
        f'<rect width="{N}" height="{N}" fill="#000"/>'
        f'<g transform="translate({left * SS} {top * SS}) scale({s * SS}) translate({-x0} {-y0})">'
        f'<path d="{PATH}" fill="#fff"/></g></svg>')
    magick(d / "g.svg", "-colorspace", "gray", d / "glyph.png")


def centre_of_mass(path):
    """The glyph's centre of mass (its pixels weighted by coverage), in 320-canvas px."""
    image = Image.open(path).convert("L")
    width, height = image.size
    data = image.tobytes()
    total = sx = sy = 0
    for i, v in enumerate(data):
        if v:
            total += v
            sx += v * (i % width)
            sy += v * (i // width)
    return sx / total / SS, sy / total / SS


with tempfile.TemporaryDirectory() as d:
    d = Path(d)
    # The piece's knobs are thin (the top one, the right one): centred by its outline its body,
    # its weight, sat low and to the left of the tile (seen on the iPod, 2026-12-21). So it is
    # placed by its centre of mass: drawn once, measured, and drawn again moved by the difference.
    render(d, left, top)
    cx, cy = centre_of_mass(d / "glyph.png")
    # Its weight exactly at the middle (and at the stock glyphs' middle row) looked too far up
    # and right on the iPod, the outline reaching out with the right knob; 2 tile px left and
    # down is about halfway to where its outline's centre put it, which looked low and left.
    left, top = left + 160 - 2 * K - cx, top + MIDDLE + 2 * K - cy
    render(d, left, top)
    # The glow: the glyph grown by 1.75 tile px, softened by 0.6 px.
    grow = round(1.75 * K * SS)
    magick(d / "glyph.png", "-morphology", "Dilate", f"Disk:{grow}", "-blur",
           f"0x{0.6 * K * SS:.1f}", d / "glow.png")
    glyph = Image.open(d / "glyph.png").convert("L")
    glow = Image.open(d / "glow.png").convert("L")

# Shading over the glyph's own rows: ~236 at its top to ~150 at its bottom.
rows = [y for y in range(N) if glyph.crop((0, y, N, y + 1)).getextrema()[1] > 127]
g0, g1 = rows[0], rows[-1]
column = Image.new("L", (1, N))
column.putdata([round(236 - 86 * min(max((y - g0) / max(g1 - g0, 1), 0), 1)) for y in range(N)])
fill = column.resize((N, N))
gray = Image.composite(fill, Image.new("L", (N, N), 34), glyph)   # glow ~34 next to it
alpha = ImageChops.lighter(glow, glyph)
mask = ImageChops.multiply(gray, alpha).resize((320, 320), Image.BOX)
white = Image.new("L", (320, 320), 255)
Image.merge("RGBA", (white, white, white, mask)).save(out)
