# SPDX-License-Identifier: GPL-3.0-or-later
"""The iPod Video (5G/5.5G, PortalPlayer PP502x) firmware 1.3: the firmware
partition with its images and checksums, and the Settings menu that the 1.3
rows (src/pp/pp.h PATCH_SETTINGS_ITEM) are spliced into.

Formats from Rockbox utils/ipodpatcher and iPodFirm (GPL-2.0-or-later: docs/firmware-format.md, src/ipodfw/partition.py and
patcher.py);"""

import struct

DIRECTORY_SLOTS = 10
ENTRY = struct.Struct("<4s4s8I")  # dev, name (reversed), id, devOffset, len, addr, entryOffset,
                                  # chksum, vers, loadAddr
LENGTH, CHECKSUM = 16, 28         # field offsets in an entry
# Image data sits one sector past devOffset (ipodpatcher fwoffset); the
# sector size is not in the partition, so take the base where osos verifies.
IMAGE_BASES = (0x800, 0x200, 0x400, 0x1000, 0)
VIDEO = 0xb0                      # vers >> 8 of the iPod Video's images
IMAGE_STEP = 0x800                # image lengths are whole sectors
OFFSET = 12                       # devOffset in an entry
MENU_ITEM = 40
# The hibernation area after the last image: a 0x1000-byte boot page, then a
# dump of the RAM plus a 0x800-byte header, used only while the directory has
# a hibe entry; the boot code may drop the entry after a flash, and the area
# must stay untouched even then. 64 MB
# of RAM, else 32 MB.
HIBERNATION_PAGE = 0x1000
HIBERNATION_DUMPS = (0x4000800, 0x2000800)


def checksum(data):
    """The directory checksum: the byte sum, modulo 2^32; no signature."""
    return sum(data) & 0xFFFFFFFF


class Partition:
    """A firmware partition (format 3): directory entries and the image base."""

    def __init__(self, data):
        self.data = bytearray(data)
        if self.data[0x100:0x104] != b"]ih[":
            raise SystemExit("not an iPod firmware partition (no ]ih[ at 0x100)")
        version = struct.unpack_from("<H", self.data, 0x10a)[0]
        if version != 3:
            raise SystemExit(f"firmware partition format {version}, not the iPod Video's 3")
        self.directory = struct.unpack_from("<I", self.data, 0x104)[0] + 0x200
        self.positions = {}
        for slot in range(DIRECTORY_SLOTS):
            position = self.directory + slot * ENTRY.size
            if self.data[position : position + 4] not in (b"!ATA", b"DNAN"):
                break
            name = self.data[position + 4 : position + 8][::-1].decode("latin1")
            self.positions[name] = position
        if "osos" not in self.positions:
            raise SystemExit("the firmware directory has no osos image")
        osos = self.entry("osos")
        if osos["vers"] >> 8 != VIDEO:
            raise SystemExit(f"osos vers {osos['vers']:#x}: not an iPod Video firmware")
        if osos["entry"]:
            raise SystemExit("osos has an entry offset (a boot loader added to it); refusing")
        self.base = next((base for base in IMAGE_BASES
                          if checksum(self._span(base, osos)) == osos["checksum"]), None)
        if self.base is None:
            raise SystemExit("the osos checksum does not verify at any image base")

    def entry(self, name):
        position = self.positions[name]
        _, _, _, offset, length, addr, entry, chksum, vers, _ = ENTRY.unpack_from(self.data,
                                                                                  position)
        return dict(position=position, offset=offset, length=length, addr=addr, entry=entry,
                    checksum=chksum, vers=vers)

    def _span(self, base, entry):
        start = base + entry["offset"]
        return self.data[start : start + entry["length"]]

    def image(self, name):
        return bytes(self._span(self.base, self.entry(name)))

    def osos_room(self):
        """Bytes osos may take: up to the next image."""
        osos = self.entry("osos")["offset"]
        later = [self.entry(name)["offset"] for name in self.positions
                 if self.entry(name)["offset"] > osos]
        return (min(later) if later else len(self.data) - self.base) - osos

    def make_room(self, osos_length):
        """When an osos of `osos_length` bytes does not fit before rsrc, move
        rsrc, byte for byte, to the first free place after every image and
        after the hibernation area. Returns the partition offsets rsrc's data
        now covers, or None when nothing had to move."""
        if osos_length <= self.osos_room():
            return None
        osos = self.entry("osos")["offset"]
        following = min((self.entry(name)["offset"], name) for name in self.positions
                        if self.entry(name)["offset"] > osos)[1]
        if following != "rsrc":
            raise SystemExit(f"the image after osos is {following}; only rsrc can move")
        rsrc = self.entry("rsrc")
        last = max(e["offset"] + e["length"] for e in map(self.entry, self.positions))
        if "hibe" not in self.positions:
            space = len(self.data) - self.base - last - HIBERNATION_PAGE
            last += HIBERNATION_PAGE + next((dump for dump in HIBERNATION_DUMPS
                                             if dump + rsrc["length"] <= space),
                                            HIBERNATION_DUMPS[0])
        at = -(-last // IMAGE_STEP) * IMAGE_STEP
        start = self.base + at
        if start + rsrc["length"] > len(self.data):
            raise SystemExit("no room for rsrc after the last image and the hibernation area")
        self.data[start : start + rsrc["length"]] = self.image("rsrc")
        struct.pack_into("<I", self.data, rsrc["position"] + OFFSET, at)
        return start, start + rsrc["length"]

    def restore_image(self, name, source):
        """Image `name` as `source` (a Partition of the same layout) has it:
        its directory entry, and its bytes with the sector before them.
        Returns the partition offsets written."""
        theirs = source.entry(name)
        start = self.base + theirs["offset"] - IMAGE_STEP
        end = self.base + theirs["offset"] + theirs["length"]
        self.data[start:end] = source.data[start:end]
        position = self.entry(name)["position"]
        self.data[position : position + ENTRY.size] = \
            source.data[theirs["position"] : theirs["position"] + ENTRY.size]
        return start, end

    def replace_image(self, name, data):
        """New contents for image `name`, same length, in the same place.
        Returns the partition offsets written."""
        entry = self.entry(name)
        if len(data) != entry["length"]:
            raise SystemExit(f"{name}: {len(data):#x} bytes, the partition has {entry['length']:#x}")
        start = self.base + entry["offset"]
        self.data[start : start + len(data)] = data
        struct.pack_into("<I", self.data, entry["position"] + CHECKSUM, checksum(data))
        return start, start + len(data)

    def osos_span(self, length):
        """Partition offsets an osos of `length` bytes (or the current one) covers."""
        osos = self.entry("osos")
        start = self.base + osos["offset"]
        return start, start + max(length, osos["length"])

    def replace_osos(self, osos):
        """Put `osos` where the current one is, zero the rest of the old one
        and set its length and checksum. Nothing else moves."""
        if len(osos) % IMAGE_STEP:
            raise SystemExit(f"osos length {len(osos):#x} is not a multiple of {IMAGE_STEP:#x}")
        if len(osos) > self.osos_room():
            raise SystemExit(f"osos of {len(osos):#x} bytes does not fit before the next image "
                             f"({self.osos_room():#x})")
        start, end = self.osos_span(len(osos))
        self.data[start:end] = osos + bytes(end - start - len(osos))
        position = self.entry("osos")["position"]
        struct.pack_into("<I", self.data, position + LENGTH, len(osos))
        struct.pack_into("<I", self.data, position + CHECKSUM, checksum(osos))


def resources(data, block):
    """The resource table of the block at `block`: {(type, id): position of
    its 12-byte entry (i16 id, u16, u32 offset from the block data, u32
    size)}, and the file offset where the block data starts."""
    one, tables, sections = struct.unpack_from("<3I", data, block)
    if one != 3 or not 0 < sections < 50:
        raise SystemExit(f"no resource block at {block:#x}")
    table, total = {}, 0
    for k in range(sections):
        kind, count, _, start = struct.unpack_from("<4s3I", data, block + 12 + 16 * k)
        total += count
        for x in range(count):
            position = block + start + 12 * x
            table[(kind[::-1].decode("latin1"), struct.unpack_from("<h", data, position)[0])] = \
                position
    if 12 + 16 * sections + 12 * total != tables:
        raise SystemExit(f"resource block at {block:#x} does not add up")
    return table, block + tables


# Now Playing's song lines: View 25529
# (no cover art) and 25530 (with it) hold Title, Artist and Album, three
# 'Str ' elements one under another. Element words: [0] size - 4, [1] flags,
# [2] tag, [3] ID, then edges as (mode, value, 0) triples from word 8: top,
# left, height; the right edge / width pair at words 17..18.
NOW_PLAYING_LINES = (25529, 25530)
EDGE_AFTER_PREVIOUS = 0x300   # top: below the element before, + value
EDGE_ALIGNED = 0x200          # left: where the element before starts
SONG_LINES_TOP = 8            # the title's top (stock 15)
SONG_LINE_HEIGHT = 24         # each text line (stock 28, 1 px apart)


def _view_elements(view):
    count = struct.unpack_from("<I", view, 0)[0]
    elements, at = [], 4
    for _ in range(count):
        size = struct.unpack_from("<I", view, at)[0] + 4
        elements.append(bytes(view[at : at + size]))
        at += size
    if at != len(view):
        raise SystemExit(f"View of {len(view)} bytes does not add up ({at})")
    return elements


# A stock picture element to copy for the rating's stars: View -583's, 88
# bytes ('BMap' 0x36c1), drawn at its picture's own size.
PICTURE_VIEW = -583
EDGE_TOP_OF_PREVIOUS = 0x100     # top: where the element before starts
EDGE_RIGHT_OF_PREVIOUS = 0x400   # left: where the element before ends
EDGE_ABSOLUTE = 0x80000002       # from the View's own edge
EDGE_HEIGHT = 0x80000008
EDGE_WIDTH = 0x80000004
SONG_AREA_WIDTH = 320            # -343, Now Playing's song lines: the screen's width


def splice_rating_views(image, block, slot_ids, star, at, limit):
    """Copy Now Playing's two song-line Views to runtime address `at`, each
    with five star slots under the album: picture elements (View -583's)
    `star` = (width, height, gap, top) apart, asking for 'BMap'
    slot_ids[view][0..4] (src/pp/rating.c answers each with the star or a
    blank). Beside the cover the row starts where the album does; without it
    the row is centred. Four lines go in the room of three (~111 px): the
    title from 8 px down, the text lines 24 px tall with no gap. The resource
    entries point at the copies. Returns the copies' end."""
    table, data_start = resources(image.data, block)

    def view(view_id):
        position = table.get(("View", view_id))
        if position is None:
            raise SystemExit(f"no View {view_id} in the resource block")
        offset, size = struct.unpack_from("<II", image.data, position + 4)
        return position, offset, size, image.data[data_start + offset : data_start + offset + size]

    picture = _view_elements(view(PICTURE_VIEW)[3])[0]
    if picture[8:12] != b"paMB" or len(picture) != 88:
        raise SystemExit(f"View {PICTURE_VIEW} does not start with a picture element")
    width, height, gap, top = star
    for view_id, ids in zip(NOW_PLAYING_LINES, slot_ids):
        position, offset, size, stock = view(view_id)
        lines = [bytearray(e) for e in _view_elements(stock)]
        title, artist, album = lines[-3:]
        if ([bytes(e[8:12]) for e in (title, artist, album)] != [b" rtS"] * 3
                or struct.unpack_from("<I", title, 36)[0] != 15
                or any(struct.unpack_from("<I", e, 60)[0] != 28 for e in (title, artist, album))
                or any(struct.unpack_from("<2I", e, 32) != (EDGE_AFTER_PREVIOUS, 1)
                       for e in (artist, album))):
            raise SystemExit(f"View {view_id} does not end in the stock three text lines")
        struct.pack_into("<I", title, 36, SONG_LINES_TOP)
        for e in (title, artist, album):
            struct.pack_into("<I", e, 60, SONG_LINE_HEIGHT)
        for e in (artist, album):
            struct.pack_into("<I", e, 36, 0)
        slots = []
        for k, slot_id in enumerate(ids):
            e = bytearray(picture)
            struct.pack_into("<H", e, 12, slot_id)
            if k == 0:
                struct.pack_into("<3I", e, 32, EDGE_AFTER_PREVIOUS, top, 0)
                if view_id == NOW_PLAYING_LINES[0]:  # no cover: the row centred
                    row = len(ids) * width + (len(ids) - 1) * gap
                    struct.pack_into("<3I", e, 44, EDGE_ABSOLUTE, (SONG_AREA_WIDTH - row) // 2, 0)
                else:  # beside the cover: where the album starts
                    struct.pack_into("<3I", e, 44, EDGE_ALIGNED, 0, 0)
            else:
                struct.pack_into("<3I", e, 32, EDGE_TOP_OF_PREVIOUS, 0, 0)
                struct.pack_into("<3I", e, 44, EDGE_RIGHT_OF_PREVIOUS, gap, 0)
            struct.pack_into("<3I", e, 56, EDGE_HEIGHT, height, 0)
            struct.pack_into("<2I", e, 68, EDGE_WIDTH, width)
            slots.append(bytes(e))
        copy = (struct.pack("<I", len(lines) + len(slots)) + b"".join(map(bytes, lines))
                + b"".join(slots))
        if at % 4 or at + len(copy) > limit:
            raise SystemExit(f"the View {view_id} copy ({len(copy)} bytes) does not fit at {at:#x}")
        image.write(image.offset(at), copy)
        image.write(position + 4, struct.pack("<II", image.offset(at) - data_start, len(copy)),
                    expect=struct.pack("<II", offset, size))
        at += len(copy)
    return at


def splice_settings_items(image, block, menu_id, items, at, limit):
    """Copy Menu `menu_id` (the Settings menu) to runtime address `at` with
    one item per PATCH_SETTINGS_ITEM record in `items` and point its resource
    entry there, so the stock menu stays as it was. Returns the copy's end."""
    table, data_start = resources(image.data, block)
    position = table.get(("Menu", menu_id))
    if position is None:
        raise SystemExit(f"no Menu {menu_id} in the resource block")
    offset, size = struct.unpack_from("<II", image.data, position + 4)
    menu = image.data[data_start + offset : data_start + offset + size]
    count = struct.unpack_from("<I", menu, 0)[0]
    if size != 4 + MENU_ITEM * count:
        raise SystemExit(f"Menu {menu_id} is {size} bytes for {count} items")
    rows = [bytes(menu[4 + MENU_ITEM * i : 4 + MENU_ITEM * (i + 1)]) for i in range(count)]

    def find(which):
        """A row by key, or by label for 0x80000000 | label (src/pp/pp.h
        CFW_ROW_LABEL: About and Legal share a key)."""
        field, value = (0x18, which & 0xffff) if which & 0x80000000 else (0x1c, which)
        for i, row in enumerate(rows):
            if struct.unpack_from("<H" if field == 0x18 else "<I", row, field)[0] == value:
                return i
        return None

    for item in items:
        key, label = item.address, item.value
        template, after = struct.unpack("<II", item.before)
        if key and find(key) is not None:
            raise SystemExit(f"Menu {menu_id} already has an item with key {key:#x}")
        if find(template) is None:
            raise SystemExit(f"Menu {menu_id} has no item {template:#x} to copy")
        if find(label | 0x80000000) is not None:
            raise SystemExit(f"Menu {menu_id} already has an item labelled {label:#x}")
        row = bytearray(rows[find(template)])
        # Key 0 keeps the template's: its settings handler then draws the row
        # as it draws the template (a ">" for Legal's).
        key = key or struct.unpack_from("<I", row, 0x1c)[0]
        struct.pack_into("<III", row, 0x18, label, key, label)  # label, key, label again
        index = find(after) + 1 if find(after) is not None else len(rows)
        rows.insert(index, bytes(row))
    copy = struct.pack("<I", len(rows)) + b"".join(rows)
    if at % 4 or at + len(copy) > limit:
        raise SystemExit(f"the Settings menu copy ({len(copy)} bytes) does not fit at {at:#x}")
    image.write(image.offset(at), copy)
    image.write(position + 4, struct.pack("<II", image.offset(at) - data_start, len(copy)),
                expect=struct.pack("<II", offset, size))
    return at + len(copy)
