# SPDX-License-Identifier: GPL-3.0-or-later
"""PNG -> OSOS bitmap (BMap resource), in pure Python.

OSOS BMap layout (2.0.4 and 1.1.2 resource banks):

  u16 format   0x1888 BGRA 32 bpp, 0x565 RGB565, 100/101 8/16-bit palette,
               8/4 alpha masks
  u16 (unused; stock values vary)
  u16 stride   bytes per row
  u16 bpp
  u32 0, u32 0
  u32 height, u32 width, u32 data size
  data         rows top to bottom; 0x1888 is B, G, R, A with straight alpha

The matching IMAG resource is the bitmap's own ID as a u32."""

import hashlib
import struct
import zlib
from pathlib import Path

from . import cache

FORMAT_BGRA8888 = 0x1888
PNG_START = bytes.fromhex("89504e470d0a1a0a")


# PNG's five row filters: what each adds to a byte, from the same channel of
# the pixel to the left, of the one above, and of the one left of that. The
# last (Paeth) takes the nearest of the three to left + up - corner, the first
# of them on a tie.
FILTERS = (
    lambda left, up, corner: 0,
    lambda left, up, corner: left,
    lambda left, up, corner: up,
    lambda left, up, corner: (left + up) >> 1,
    lambda left, up, corner: min((left, up, corner), key=lambda v: abs(left + up - corner - v)),
)


def _png_parts(data):
    """type -> its bytes; the parts of a type that comes in several, joined."""
    parts, at = {}, len(PNG_START)
    while at < len(data):
        size = int.from_bytes(data[at:at + 4], "big")
        kind = data[at + 4:at + 8]
        parts[kind] = parts.get(kind, b"") + data[at + 8:at + 8 + size]
        at += size + 12  # with its size, its type and its checksum
    return parts


def _png_rows(packed, height, stride, step):
    """The rows' bytes with their filters undone; `step` bytes a pixel."""
    above = bytes(step + stride)  # with a clear pixel to the left of the first
    for start in range(0, height * (stride + 1), stride + 1):
        filtered = packed[start + 1:start + 1 + stride]
        add = FILTERS[packed[start]]
        row = bytearray(step)
        for i, byte in enumerate(filtered):
            row.append(byte + add(row[i], above[i + step], above[i]) & 0xFF)
        yield row[step:]
        above = row


def read_png(path):
    """(width, height, RGBA bytes) of a PNG with 8 bits a channel, not interlaced."""
    data = path.read_bytes()
    if not data.startswith(PNG_START):
        raise ValueError(f"{path} is no PNG")
    parts = _png_parts(data)
    width, height, *kind = struct.unpack(">2I5B", parts[b"IHDR"])
    colors = parts.get(b"PLTE", b"")
    clear = parts.get(b"tRNS", b"").ljust(256, b"\xff")  # each palette colour's alpha
    # By colour type: bytes a pixel, and those bytes as RGBA.
    layouts = {
        0: (1, lambda grey: grey * 3 + b"\xff"),
        2: (3, lambda rgb: rgb + b"\xff"),
        3: (1, lambda n: colors[n[0] * 3:n[0] * 3 + 3] + clear[n[0]:n[0] + 1]),
        4: (2, lambda grey: grey[:1] * 3 + grey[1:]),
        6: (4, lambda rgba: rgba),
    }
    depth, color, _, _, interlaced = kind
    if depth != 8 or interlaced or color not in layouts:
        raise ValueError(f"{path}: a PNG has to have 8 bits a channel and no interlacing")
    step, to_rgba = layouts[color]
    rows = _png_rows(zlib.decompress(parts[b"IDAT"]), height, width * step, step)
    return width, height, b"".join(to_rgba(bytes(row[x:x + step]))
                                   for row in rows for x in range(0, width * step, step))


def _taps(source, target):
    """For each target pixel, the (source pixel, weight) pairs that cover it."""
    scale = source / target
    taps = []
    for t in range(target):
        start, end = t * scale, (t + 1) * scale
        row, s = [], int(start)
        while s < end and s < source:
            weight = min(end, s + 1) - max(start, s)
            if weight > 0:
                row.append((s, weight / scale))
            s += 1
        taps.append(row)
    return taps


def resize(width, height, rgba, new_width, new_height):
    """Area-average downscale, in premultiplied alpha (no dark fringes)."""
    pixels = [
        [(rgba[i] * rgba[i + 3], rgba[i + 1] * rgba[i + 3], rgba[i + 2] * rgba[i + 3], rgba[i + 3])
         for i in range((y * width) * 4, ((y + 1) * width) * 4, 4)]
        for y in range(height)
    ]
    across, down = _taps(width, new_width), _taps(height, new_height)
    rows = []
    for line in pixels:
        out = []
        for taps in across:
            sums = [0.0, 0.0, 0.0, 0.0]
            for x, weight in taps:
                for c in range(4):
                    sums[c] += line[x][c] * weight
            out.append(sums)
        rows.append(out)
    result = bytearray()
    for taps in down:
        for x in range(new_width):
            sums = [0.0, 0.0, 0.0, 0.0]
            for y, weight in taps:
                for c in range(4):
                    sums[c] += rows[y][x][c] * weight
            a = sums[3]
            if a < 0.5:
                result += b"\0\0\0\0"
                continue
            result += bytes(min(255, int(sums[c] / a + 0.5)) for c in range(3))
            result.append(min(255, int(a + 0.5)))
    return bytes(result)


def bmap_bgra(width, height, rgba):
    data = bytearray()
    for i in range(0, len(rgba), 4):
        r, g, b, a = rgba[i : i + 4]
        data += bytes((b, g, r, a)) if a else b"\0\0\0\0"
    header = struct.pack("<HHHHIIIII", FORMAT_BGRA8888, 0, width * 4, 32, 0, 0,
                         height, width, len(data))
    return header + bytes(data)


_fitted = {}  # (path, mtime, size) -> RGBA: every set of a build_every_set worker draws the same
# This file's own bytes are part of the disk cache's key: a change to the
# decoder or the resampler retires every entry.
_CODE = hashlib.sha256(Path(__file__).read_bytes()).hexdigest()


def fit(path, size):
    """RGBA of a PNG fitted into size x size (aspect kept, centred). Every set
    draws the same few icons, and decoding and resampling them in pure Python
    takes seconds, so the result is kept in memory for this process and on
    disk for every later one ($BLUEWHEEL_CACHE/bitmaps: toolkit/cache.py),
    keyed by the PNG's bytes, the size and this code."""
    key = (str(path), path.stat().st_mtime_ns, size)
    if key not in _fitted:
        _fitted[key] = _fit_cached(path, size)
    return _fitted[key]


def _fit_cached(path, size):
    root = cache.root()
    if root is None:
        return _fit(path, size)
    digest = hashlib.sha256(path.read_bytes() + f"\0{size}\0{_CODE}".encode()).hexdigest()
    entry = root / "bitmaps" / digest[:2] / f"{digest}.rgba"
    try:
        data = entry.read_bytes()
        if len(data) == size * size * 4:
            return data
    except OSError:
        pass
    data = _fit(path, size)
    cache.store(entry, data)
    return data


def _fit(path, size):
    width, height, rgba = read_png(path)
    scale = size / max(width, height)
    new_width, new_height = max(1, round(width * scale)), max(1, round(height * scale))
    scaled = resize(width, height, rgba, new_width, new_height)
    canvas = bytearray(size * size * 4)
    left, top = (size - new_width) // 2, (size - new_height) // 2
    for y in range(new_height):
        start = ((top + y) * size + left) * 4
        canvas[start : start + new_width * 4] = scaled[y * new_width * 4 : (y + 1) * new_width * 4]
    return bytes(canvas)


def icon(path, size):
    """A PNG fitted into size x size as a BGRA BMap."""
    return bmap_bgra(size, size, fit(path, size))


# Settings preview tiles (e.g. 0xdad0bba on 2.0.4): a 78 x 78 picture over a
# 43-row mirror image that starts at alpha 132 and fades out linearly.
TILE_SIZE = 78
TILE_REFLECTION_ROWS = 43
TILE_REFLECTION_ALPHA = 132


def tile(path):
    """A PNG as a Settings-preview tile: 78 x 78 plus its reflection, BGRA."""
    size, rows = TILE_SIZE, TILE_REFLECTION_ROWS
    picture = fit(path, size)
    out = bytearray(picture)
    for k in range(rows):
        source = picture[(size - 1 - k) * size * 4 : (size - k) * size * 4]
        fade = TILE_REFLECTION_ALPHA * (rows - k) / rows / 255
        for x in range(size):
            r, g, b, a = source[x * 4 : x * 4 + 4]
            out += bytes((r, g, b, int(a * fade + 0.5)))
    return bmap_bgra(size, size + rows, bytes(out))
