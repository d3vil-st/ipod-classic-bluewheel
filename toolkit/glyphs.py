# SPDX-License-Identifier: GPL-3.0-or-later
"""Signal-strength glyphs for the Bluetooth Devices row and right panel,
drawn into the CJK16.ttf and CJK11.ttf bitmap strikes on the rsrc volume.

Our text is Helvetica; a symbol Helvetica lacks falls back to CJK16 (text
of 16 px and up: the Devices rows) or CJK11 (smaller: the panel), whose only
real glyphs are a 16 or 11 ppem, 4-bit EBDT strike. Their recycling symbols
U+2673..U+2677 (plastics 1 to 5) become a phone-style meter with 1 to 5 of
its 5 bars lit. Each new image goes into the old one's EBDT slot (index
format 1, image format 1: small metrics, then byte-aligned 4-bit rows, most
significant nibble first), so the file keeps its size and layout.
"""

import struct

SIGNAL_FIRST = 0x2673  # level n (1..5) is SIGNAL_FIRST + n - 1
# Per strike: bar width and gap, bar heights standing on the baseline (the
# tallest about the text's cap height), and the advance (one CJK cell). The
# meter stays within the strike's widthMax (EBLC: 17 and 12): 14 px wide on
# the 11 ppem one (max 12) drew its right bars hatched (device, 2026-11-04).
DESIGNS = {16: (2, 1, (4, 6, 8, 10, 12), 16), 11: (1, 1, (2, 4, 5, 7, 9), 11)}
LIT, UNLIT = 15, 4  # 4-bit coverage: unlit bars stay faintly visible


def signal_glyph(level, ppem=16):
    """(width, height, rows of 4-bit values, top row first) with `level` bars lit."""
    bar_width, gap, heights, _ = DESIGNS[ppem]
    width = len(heights) * bar_width + (len(heights) - 1) * gap
    height = max(heights)
    rows = [[0] * width for _ in range(height)]
    for bar, bar_height in enumerate(heights):
        value = LIT if bar < level else UNLIT
        left = bar * (bar_width + gap)
        for y in range(height - bar_height, height):
            for x in range(left, left + bar_width):
                rows[y][x] = value
    return width, height, rows


def _image(width, height, rows, advance):
    """EBDT image format 1: smallGlyphMetrics, then the rows."""
    data = bytearray(struct.pack(">BBbbB", height, width, (advance - width) // 2, height, advance))
    for row in rows:
        padded = row + [0] * (len(row) % 2)
        data += bytes((padded[i] << 4) | padded[i + 1] for i in range(0, len(padded), 2))
    return bytes(data)


def _tables(font):
    count = struct.unpack_from(">H", font, 4)[0]
    return {font[12 + 16 * i : 16 + 16 * i].decode("latin1"):
            struct.unpack_from(">I", font, 20 + 16 * i)[0] for i in range(count)}


def _glyph_index(font, cmap, char):
    """The glyph for `char` in the (3, 1) format 4 subtable, or None."""
    for i in range(struct.unpack_from(">H", font, cmap + 2)[0]):
        platform, encoding, offset = struct.unpack_from(">HHI", font, cmap + 4 + 8 * i)
        table = cmap + offset
        if (platform, encoding) != (3, 1) or struct.unpack_from(">H", font, table)[0] != 4:
            continue
        segments = struct.unpack_from(">H", font, table + 6)[0] // 2
        ends = struct.unpack_from(f">{segments}H", font, table + 14)
        starts = struct.unpack_from(f">{segments}H", font, table + 16 + 2 * segments)
        deltas = struct.unpack_from(f">{segments}h", font, table + 16 + 4 * segments)
        range_offsets = table + 16 + 6 * segments
        for s in range(segments):
            if starts[s] <= char <= ends[s]:
                range_offset = struct.unpack_from(">H", font, range_offsets + 2 * s)[0]
                if not range_offset:
                    return (char + deltas[s]) & 0xFFFF
                at = range_offsets + 2 * s + range_offset + 2 * (char - starts[s])
                glyph = struct.unpack_from(">H", font, at)[0]
                return (glyph + deltas[s]) & 0xFFFF if glyph else None
    return None


def patch_cjk(font, ppem):
    """CJK<ppem>.ttf with the signal glyphs drawn in; same length as `font`."""
    name = f"CJK{ppem}.ttf"
    out = bytearray(font)
    tables = _tables(font)
    eblc, ebdt = tables["EBLC"], tables["EBDT"]
    if struct.unpack_from(">I", font, eblc + 4)[0] != 1:
        raise SystemExit(f"{name}: expected one bitmap strike")
    subtables = struct.unpack_from(">I", font, eblc + 8)[0]
    if struct.unpack_from(">I", font, eblc + 8 + 8)[0] != 1 or font[eblc + 8 + 44] != ppem \
            or font[eblc + 8 + 46] != 4:
        raise SystemExit(f"{name}: expected one {ppem} ppem, 4-bit index subtable")
    first, last, additional = struct.unpack_from(">HHI", font, eblc + subtables)
    index = eblc + subtables + additional
    index_format, image_format, image_data = struct.unpack_from(">HHI", font, index)
    if (index_format, image_format) != (1, 1):
        raise SystemExit(f"{name}: expected index format 1, image format 1")
    _, _, heights, advance = DESIGNS[ppem]
    widest = font[eblc + 8 + 18]  # hori.widthMax
    if signal_glyph(1, ppem)[0] > widest:
        raise SystemExit(f"{name}: the meter is wider than the strike's {widest} px")
    for level in range(1, len(heights) + 1):
        glyph = _glyph_index(font, tables["cmap"], SIGNAL_FIRST + level - 1)
        if glyph is None or not first <= glyph <= last:
            raise SystemExit(f"{name}: no bitmap for U+{SIGNAL_FIRST + level - 1:04X}")
        start, end = struct.unpack_from(">II", font, index + 8 + 4 * (glyph - first))
        image = _image(*signal_glyph(level, ppem), advance)
        if len(image) > end - start:
            raise SystemExit(f"{name}: glyph {glyph} slot too small")
        at = ebdt + image_data + start
        out[at : at + end - start] = image + bytes(end - start - len(image))
    return bytes(out)
