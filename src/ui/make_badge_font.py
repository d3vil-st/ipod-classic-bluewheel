#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""src/features/badge_font.h: the format badge's letters, drawn from
Liberation Sans Bold (SIL OFL 1.1) at 10 pixels. Needs Pillow and the font:

    python3 src/ui/make_badge_font.py <LiberationSans-Bold.ttf>"""
import sys
from pathlib import Path
from PIL import Image, ImageDraw, ImageFont

TEXT = "".join(sorted(set("FLAC ALAC WAV AIFF AAC HE-AAC MP3 Opus Vorbis Audible 0123456789.-bit kHz kb/s")))
ROWS, BASE = 11, 8  # a line's rows, those above the baseline
font = ImageFont.truetype(sys.argv[1], 10)
glyphs, data = [], []
for letter in TEXT:
    width = round(font.getlength(letter)) or 1
    cell = Image.new("L", (width, ROWS), 0)
    ImageDraw.Draw(cell).text((0, BASE), letter, font=font, fill=255, anchor="ls")
    glyphs.append((letter, len(data), width))
    data += list(cell.tobytes())
lines = ["/* SPDX-License-Identifier: GPL-3.0-or-later */",
         "/* Made by src/ui/make_badge_font.py from Liberation Sans Bold (SIL OFL 1.1). */",
         "#ifndef CFW_BADGE_FONT_H", "#define CFW_BADGE_FONT_H", "", "#include <stdint.h>", "",
         f"#define BADGE_FONT_ROWS {ROWS}", "",
         "/* a letter, where its rows begin in badge_font_pixels, its columns */",
         "static const struct {", "    char letter;", "    uint8_t columns;", "    uint16_t at;",
         "} badge_font[] = {"]
quoted = {"'": "\\'", "\\": "\\\\"}
lines += [f"    {{'{quoted.get(c, c)}', {w}, {at}}}," for c, at, w in glyphs]
lines += ["};", "", "/* how much of a pixel the letter covers, 0..255 */",
          "static const uint8_t badge_font_pixels[] = {"]
lines += ["    " + ", ".join(map(str, data[i:i + 20])) + "," for i in range(0, len(data), 20)]
lines += ["};", "", "#endif", ""]
(Path(__file__).resolve().parent.parent / "features/badge_font.h").write_text("\n".join(lines))
print(len(glyphs), "letters,", len(data), "bytes")
