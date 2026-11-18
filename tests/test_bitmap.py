# SPDX-License-Identifier: GPL-3.0-or-later
"""toolkit/bitmap.py: PNG decoding and the OSOS BMap it writes."""

import struct
import sys
import tempfile
import unittest
import zlib
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from toolkit import bitmap  # noqa: E402


def png(width, height, rows, color=6):
    """A PNG with one filter type per row: rows = [(filter, raw bytes)]."""
    def chunk(kind, body):
        return struct.pack(">I", len(body)) + kind + body + struct.pack(">I", zlib.crc32(kind + body))
    raw = b"".join(bytes((kind,)) + data for kind, data in rows)
    return (b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", width, height, 8, color, 0, 0, 0))
            + chunk(b"IDAT", zlib.compress(raw)) + chunk(b"IEND", b""))


class BitmapTest(unittest.TestCase):
    def write(self, data):
        directory = tempfile.TemporaryDirectory()
        self.addCleanup(directory.cleanup)
        path = Path(directory.name) / "icon.png"
        path.write_bytes(data)
        return path

    def test_png_filters(self):
        # Row 0 unfiltered; row 1 "Up" (deltas from row 0) gives the same pixels.
        red, blue = bytes((255, 0, 0, 255)), bytes((0, 0, 255, 128))
        path = self.write(png(2, 2, [(0, red + blue), (2, bytes(8))]))
        self.assertEqual(bitmap.read_png(path), (2, 2, (red + blue) * 2))

    def test_bmap_is_bgra_with_header(self):
        red = bytes((255, 0, 0, 255))
        path = self.write(png(2, 2, [(0, red * 2), (0, red * 2)]))
        data = bitmap.icon(path, 4)
        fmt, _, stride, bpp, _, _, height, width, size = struct.unpack_from("<HHHHIIIII", data)
        self.assertEqual((fmt, stride, bpp, height, width, size), (0x1888, 16, 32, 4, 4, 64))
        self.assertEqual(data[28:32], bytes((0, 0, 255, 255)))  # B, G, R, A

    def test_icon_keeps_aspect_and_centres(self):
        white = bytes((255, 255, 255, 255))
        path = self.write(png(4, 2, [(0, white * 4), (0, white * 4)]))
        pixels = bitmap.icon(path, 4)[28:]
        alpha = [pixels[i + 3] for i in range(0, len(pixels), 4)]
        self.assertEqual(alpha, [0] * 4 + [255] * 8 + [0] * 4)

    def test_tile_has_fading_reflection(self):
        white = bytes((255, 255, 255, 255))
        path = self.write(png(2, 2, [(0, white * 2), (0, white * 2)]))
        data = bitmap.tile(path)
        _, _, stride, _, _, _, height, width, _ = struct.unpack_from("<HHHHIIIII", data)
        self.assertEqual((width, height, stride), (78, 121, 312))
        alpha = [data[28 + y * stride + 39 * 4 + 3] for y in (0, 77, 78, 120)]
        self.assertEqual(alpha, [255, 255, 132, 3])  # picture, then 132 fading out


if __name__ == "__main__":
    unittest.main()
