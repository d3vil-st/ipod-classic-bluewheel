# SPDX-License-Identifier: GPL-3.0-or-later
"""statusbar-screen-*.png: Screen Sharing's status-bar icon, a small monitor,
beside the Bluetooth icon and in its style: a dark rim round a glossy fill for
the white bars, grey while a computer could look and blue while one does; flat
for the near-black bar, grey and light. Drawn here pixel by pixel. Not part of
the build (needs Pillow); rerun it after changing the look:

    python3 src/ui/make_screen_status_icons.py src/ui
"""
import sys
from pathlib import Path

from PIL import Image

# r the rim, f the fill, s the stand; . clear, o the rim's corners, half clear
ROWS = ("...............",
        "...............",
        "orrrrrrrrrrrrro",
        "rfffffffffffffr",
        "rfffffffffffffr",
        "rfffffffffffffr",
        "rfffffffffffffr",
        "rfffffffffffffr",
        "rfffffffffffffr",
        "rfffffffffffffr",
        "orrrrrrrrrrrrro",
        "......sss......",
        "......sss......",
        "...sssssssss...",
        "...............",
        "...............")
FIRST, LAST = 3, 9  # the fill's rows: its gradient, top to bottom
STYLES = {  # name: (rim and stand, fill at the top, fill at the bottom)
    "ready": ((104, 104, 104), (236, 236, 236), (168, 168, 168)),
    "sharing": ((16, 82, 160), (46, 128, 214), (62, 196, 244)),
    "dark-ready": ((104, 104, 104), (44, 44, 44), (44, 44, 44)),
    "dark-sharing": ((214, 214, 214), (214, 214, 214), (214, 214, 214)),
}

for name, (rim, top, bottom) in STYLES.items():
    icon = Image.new("RGBA", (len(ROWS[0]), len(ROWS)))
    for y, row in enumerate(ROWS):
        for x, what in enumerate(row):
            if what == "f":
                t = (y - FIRST) / (LAST - FIRST)
                color = tuple(round(a + (b - a) * t) for a, b in zip(top, bottom)) + (255,)
            elif what == ".":
                continue
            else:
                color = rim + (128 if what == "o" else 255,)
            icon.putpixel((x, y), color)
    icon.save(Path(sys.argv[1]) / f"statusbar-screen-{name}.png")
