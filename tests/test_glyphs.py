# SPDX-License-Identifier: GPL-3.0-or-later
"""toolkit/glyphs.py's signal meter in the CJK fonts, and toolkit/bundle.py's
in-place rsrc file patch that carries it.

The meter tests need the stock 2.0.4 MSE under inputs/ (prepare.py) for the
fonts and skip without it; the glyph shapes don't.
"""

import json
import struct
import unittest
from pathlib import Path

from toolkit import bundle, glyphs

ROOT = Path(__file__).resolve().parent.parent


def _stock_mse():
    descriptor = json.loads((ROOT / "firmware/2.0.4/firmware.json").read_text())["mse"]
    for path in sorted((ROOT / "inputs").glob("*/*")):
        if path.is_file() and path.stat().st_size == descriptor["bytes"]:
            return bytearray(path.read_bytes())
    return None


def _read(mse, path):
    found = {}
    bundle.patch_rsrc_file(mse, path, lambda data: found.setdefault("data", data))
    return found["data"]


def _slot(font, char):
    """(start, end) of `char`'s image in the font's EBDT."""
    tables = glyphs._tables(font)
    eblc = tables["EBLC"]
    array = struct.unpack_from(">I", font, eblc + 8)[0]
    first, _, additional = struct.unpack_from(">HHI", font, eblc + array)
    index = eblc + array + additional
    image_data = struct.unpack_from(">I", font, index + 4)[0]
    glyph = glyphs._glyph_index(font, tables["cmap"], char)
    start, end = struct.unpack_from(">II", font, index + 8 + 4 * (glyph - first))
    base = tables["EBDT"] + image_data
    return base + start, base + end


class SignalGlyph(unittest.TestCase):
    def test_lit_bars_follow_the_level(self):
        for ppem, (bar_width, gap, heights, _) in glyphs.DESIGNS.items():
            for level in range(1, 6):
                width, height, rows = glyphs.signal_glyph(level, ppem)
                self.assertEqual(height, max(heights))
                bottom = rows[-1]
                for bar in range(5):
                    value = bottom[bar * (bar_width + gap)]
                    self.assertEqual(value, glyphs.LIT if bar < level else glyphs.UNLIT)

    def test_bars_rise_from_the_baseline(self):
        for ppem, (bar_width, gap, heights, _) in glyphs.DESIGNS.items():
            width, height, rows = glyphs.signal_glyph(5, ppem)
            for bar, bar_height in enumerate(heights):
                column = [row[bar * (bar_width + gap)] for row in rows]
                self.assertEqual(sum(1 for v in column if v), bar_height)
                self.assertTrue(all(column[height - bar_height:]))


@unittest.skipUnless(_stock_mse(), "stock 2.0.4 MSE not under inputs/")
class PatchedFonts(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.mse = _stock_mse()

    def test_meter_drawn_in_place(self):
        for ppem in (16, 11):
            stock = _read(self.mse, f"Resources/Fonts/CJK{ppem}.ttf")
            patched = glyphs.patch_cjk(stock, ppem)
            self.assertEqual(len(patched), len(stock))
            changed = [i for i in range(len(stock)) if stock[i] != patched[i]]
            slots = [_slot(stock, glyphs.SIGNAL_FIRST + n) for n in range(5)]
            self.assertTrue(changed)
            self.assertTrue(all(any(a <= i < b for a, b in slots) for i in changed))
            for level in range(1, 6):
                start, end = slots[level - 1]
                image = glyphs._image(*glyphs.signal_glyph(level, ppem), glyphs.DESIGNS[ppem][3])
                self.assertEqual(patched[start : start + len(image)], image)

    def test_meter_within_strike_width(self):
        for ppem in (16, 11):
            font = _read(self.mse, f"Resources/Fonts/CJK{ppem}.ttf")
            widest = font[glyphs._tables(font)["EBLC"] + 8 + 18]
            self.assertLessEqual(glyphs.signal_glyph(5, ppem)[0], widest)

    def test_rsrc_patch_in_place(self):
        mse = bytearray(self.mse)
        bundle.patch_rsrc_file(mse, "Resources/Fonts/CJK16.ttf", lambda data: data)
        self.assertEqual(mse, self.mse)
        bundle.patch_rsrc_file(mse, "resources/fonts/cjk16.TTF",
                               lambda data: glyphs.patch_cjk(data, 16))
        self.assertEqual(_read(mse, "Resources/Fonts/CJK16.ttf"),
                         glyphs.patch_cjk(_read(self.mse, "Resources/Fonts/CJK16.ttf"), 16))
        self.assertEqual(_read(mse, "Resources/Fonts/Helvetica.ttf"),
                         _read(self.mse, "Resources/Fonts/Helvetica.ttf"))
        with self.assertRaises(SystemExit):
            bundle.patch_rsrc_file(mse, "Resources/Fonts/CJK16.ttf", lambda data: data[:-1])
        with self.assertRaises(SystemExit):
            bundle.patch_rsrc_file(mse, "Resources/Fonts/Missing.ttf", lambda data: data)


if __name__ == "__main__":
    unittest.main()
