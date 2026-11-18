# SPDX-License-Identifier: GPL-3.0-or-later
"""usb-icon.png: the USB DAC row's Settings tile (its right panel), in the
style of the stock tiles and bluetooth-icon.png, on transparent, 320 x 320.

As make_bluetooth_icon.py: an 8-bit mask the panel paints in white over its
dark box, the glyph shading from ~236 at its top to ~150 at its bottom, ringed
by a faint glow, so the box shows through the glow.

The glyph is the USB trident from Font Awesome Free 5.15.4 (brands/usb.svg,
also Wikimedia Commons' File:Font_Awesome_5_brands_usb.svg), by Fonticons,
Inc., https://fontawesome.com, licensed CC BY 4.0
(https://creativecommons.org/licenses/by/4.0/); drawn here filled, scaled and
shaded, otherwise unchanged. Not part of the build (needs Pillow and
ImageMagick); rerun it after changing the look:

    python3 src/ui/make_usb_icon.py src/ui/usb-icon.png
"""
import subprocess, sys, tempfile
from pathlib import Path
from PIL import Image, ImageChops, ImageFilter

# Font Awesome Free 5.15.4, brands/usb.svg (viewBox 0 0 640 512), CC BY 4.0.
PATH = ("M641.5 256c0 3.1-1.7 6.1-4.5 7.5L547.9 317c-1.4.8-2.8 1.4-4.5 1.4-1.4 0-3.1-.3-4.5-1.1"
        "-2.8-1.7-4.5-4.5-4.5-7.8v-35.6H295.7c25.3 39.6 40.5 106.9 69.6 106.9H392V354c0-5 3.9-8.9 "
        "8.9-8.9H490c5 0 8.9 3.9 8.9 8.9v89.1c0 5-3.9 8.9-8.9 8.9h-89.1c-5 0-8.9-3.9-8.9-8.9v-26.7"
        "h-26.7c-75.4 0-81.1-142.5-124.7-142.5H140.3c-8.1 30.6-35.9 53.5-69 53.5C32 327.3 0 295.3 0 "
        "256s32-71.3 71.3-71.3c33.1 0 61 22.8 69 53.5 39.1 0 43.9 9.5 74.6-60.4C255 88.7 273 95.7 "
        "323.8 95.7c7.5-20.9 27-35.6 50.4-35.6 29.5 0 53.5 23.9 53.5 53.5s-23.9 53.5-53.5 53.5c-23.4"
        " 0-42.9-14.8-50.4-35.6H294c-29.1 0-44.3 67.4-69.6 106.9h310.1v-35.6c0-3.3 1.7-6.1 4.5-7.8 "
        "2.8-1.7 6.4-1.4 8.9.3l89.1 53.5c2.8 1.1 4.5 4.1 4.5 7.2z")
BOX = (0.0, 60.1, 641.5, 451.8)  # the path's extent in svg units

out = Path(sys.argv[1])
WIDTH = float(sys.argv[2]) if len(sys.argv) > 2 else 60   # glyph width, tile px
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

with tempfile.TemporaryDirectory() as d:
    d = Path(d)
    (d / "g.svg").write_text(
        f'<svg xmlns="http://www.w3.org/2000/svg" width="{N}" height="{N}">'
        f'<rect width="{N}" height="{N}" fill="#000"/>'
        f'<g transform="translate({left * SS} {top * SS}) scale({s * SS}) translate({-x0} {-y0})">'
        f'<path d="{PATH}" fill="#fff"/></g></svg>')
    magick(d / "g.svg", "-colorspace", "gray", d / "glyph.png")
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
