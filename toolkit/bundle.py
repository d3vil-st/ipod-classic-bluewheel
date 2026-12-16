# SPDX-License-Identifier: GPL-3.0-or-later
"""Firmware-partition bundle (MSE) for flash.py to write to the iPod.

The stock MSE keeps a banner and a directory of '!ATA' entries up to 0x6000,
then each component (rsrc, osos, aupd, hash) at a 0x1000-aligned offset,
taking its directory length plus a 0x1000 trailer. We swap in the patched,
plaintext osos, drop aupd (Apple's updater would re-flash NOR with the stock
bootloader on the next boot and remove freeboot's ONB), and optionally add a
file to the rsrc FAT16 volume, which OSOS mounts as volume 4.
"""

import hashlib
import struct

from .menus import BUILD_HASH

ALIGN = 0x1000
DIRECTORY, ENTRY, SLOTS = 0x5000, 0x28, 16
# Slots after the live entries: six "half" terminators the updater may fill,
# then all-zero ones (same as Apple's own bundles).
HALF_TERMINATOR = bytes(0x24) + b"\xff\xff\xff\xff"
IMG1_MAGIC = b"87021.0"
FREEBOOT_FORMAT = 4  # IMG1 format byte freeboot's patched ONB accepts


def _entries(mse):
    entries = []
    for i in range(SLOTS):
        raw = mse[DIRECTORY + i * ENTRY : DIRECTORY + (i + 1) * ENTRY]
        if raw[:4] == bytes(4):
            return entries
        if raw[:4] != b"!ATA":
            raise SystemExit(f"unexpected MSE directory entry {raw[:4]!r}")
        entries.append(bytearray(raw))
    raise SystemExit("MSE directory has no terminator")


def _name(entry):
    return bytes(entry[4:8][::-1]).decode("ascii", "replace")


def assemble(stock, osos, into=None):
    """The bundle: stock's banner and directory, its rsrc and hash, the
    patched osos (IMG1 format 4, its size words stamped), aupd dropped.

    stock and osos may be any buffer (bytes, a bytearray, an mmap of the
    stock MSE): they are only read, through memoryviews, never copied. The
    bundle is written into `into` when given (a bytearray, resized to fit
    and overwritten whole, every gap zeroed: a build worker reuses one for
    every set instead of faulting in ~100 MB of fresh pages each time) and
    returned; else into a new bytearray."""
    stock, osos = memoryview(stock), memoryview(osos)
    entries = _entries(stock)
    if [_name(e) for e in entries] != ["rsrc", "osos", "aupd", "hash"]:
        raise SystemExit("unexpected MSE component order")
    if bytes(osos[: len(IMG1_MAGIC)]) != IMG1_MAGIC:
        raise SystemExit("osos is not an IMG1 image")
    # (offset in stock or None for the new osos, length with its trailer)
    spans = []
    for entry in entries:
        start, length = struct.unpack_from("<II", entry, 0xC)
        # Its length and 0x1000 trailer, as far as the file goes.
        spans.append((start, min(length + ALIGN, len(stock) - start)))
    spans[1] = (None, len(osos) + ALIGN)
    del entries[2], spans[2]  # aupd

    # Each component at its aligned offset, the gaps zero.
    head = struct.unpack_from("<I", entries[0], 0xC)[0]
    offsets, end = [], head
    for _, length in spans:
        offsets.append(end)
        end += length + (-(end + length) % ALIGN)
    if into is None:
        out = bytearray(end)
    else:
        out = into
        if len(out) > end:
            del out[end:]
        elif len(out) < end:
            out.extend(bytes(end - len(out)))
    out[:head] = stock[:head]
    for entry, (source, length), at in zip(entries, spans, offsets):
        struct.pack_into("<II", entry, 0xC, at, length - ALIGN)
        if source is None:  # the osos, its trailer zero
            out[at : at + len(osos)] = osos
            out[at + len(osos) : at + length] = bytes(ALIGN)
        else:
            out[at : at + length] = stock[source : source + length]
    for at, (_, length), following in zip(offsets, spans, offsets[1:] + [end]):
        if at + length < following:  # alignment padding
            out[at + length : following] = bytes(following - at - length)
    # The osos as freeboot's ONB takes it: IMG1 format 4, and the three size
    # words covering header + body + the 0x1000 trailer the MSE carries
    # (2.0.4's ONB hashes exactly that many bytes).
    at = offsets[1]
    out[at + 7] = FREEBOOT_FORMAT
    size = len(osos) + ALIGN - 0x800
    struct.pack_into("<III", out, at + 0xC, size, size, size)
    for i in range(SLOTS):
        slot = DIRECTORY + i * ENTRY
        if i < len(entries):
            out[slot : slot + ENTRY] = entries[i]
        elif i < len(entries) + 6:
            out[slot : slot + ENTRY] = HALF_TERMINATOR
        else:
            out[slot : slot + ENTRY] = bytes(ENTRY)
    return out


def components(mse):
    return [(_name(e), *struct.unpack_from("<II", e, 0xC)) for e in _entries(mse)]


# --- rsrc FAT16 -------------------------------------------------------------------


class _Fat16:
    """The rsrc FAT16 volume inside an MSE bytearray, or inside the bytes
    `span` covers (the iPod Video's rsrc image: span (0, its length))."""

    def __init__(self, mse, span=None):
        if span is None:
            rsrc = next((start, length) for n, start, length in components(mse) if n == "rsrc")
            span = (rsrc[0], rsrc[0] + rsrc[1])
        span_start, span_end = span
        # The boot sector sits a little into the span (0x1e00 on Apple's bundles).
        boot = next((o for o in range(span_start, span_end, 512)
                     if mse[o] == 0xEB and mse[o + 510 : o + 512] == b"\x55\xaa"
                     and mse[o + 54 : o + 62] == b"FAT16   "), None)
        if boot is None:
            raise SystemExit("no FAT16 volume in rsrc")
        sector, per_cluster, reserved, fats, root_entries = struct.unpack_from("<HBHBH", mse, boot + 11)
        fat_sectors = struct.unpack_from("<H", mse, boot + 22)[0]
        sectors = struct.unpack_from("<H", mse, boot + 19)[0] or struct.unpack_from("<I", mse, boot + 32)[0]
        if sector != 512:
            raise SystemExit("rsrc: unexpected sector size")
        self.mse = mse
        self.cluster = sector * per_cluster
        self.fat_offsets = [boot + (reserved + i * fat_sectors) * sector for i in range(fats)]
        self.root = boot + (reserved + fats * fat_sectors) * sector
        self.root_entries = root_entries
        self.data_start = self.root + root_entries * 32
        # The FAT's width follows the cluster count, not the boot sector's
        # label: the iPod Video's rsrc says "FAT16" but has 2,546 clusters,
        # so its FAT has 12-bit entries (mtools reads it so); the Classic's
        # is FAT16.
        listed = (boot + sectors * sector - self.data_start) // self.cluster
        self.fat12 = listed < 4085
        self.end = 0xFF8 if self.fat12 else 0xFFF8  # first end-of-chain value
        self.last = 0xFFF if self.fat12 else 0xFFFF  # the end of chain we write
        # Apple sizes the volume to the whole span although it starts inside it,
        # so the span end, not the BPB, bounds the usable clusters.
        self.clusters = min(listed, (span_end - self.data_start) // self.cluster,
                            fat_sectors * sector * 2 // 3 - 2 if self.fat12
                            else fat_sectors * sector // 2 - 2)

    def fat(self, n, value=None):
        if self.fat12:  # two entries in three bytes
            at = n + n // 2
            if value is None:
                word = struct.unpack_from("<H", self.mse, self.fat_offsets[0] + at)[0]
                return word >> 4 if n & 1 else word & 0xFFF
            for base in self.fat_offsets:
                word = struct.unpack_from("<H", self.mse, base + at)[0]
                word = (word & 0xF) | value << 4 if n & 1 else (word & 0xF000) | value
                struct.pack_into("<H", self.mse, base + at, word)
            return None
        if value is None:
            return struct.unpack_from("<H", self.mse, self.fat_offsets[0] + 2 * n)[0]
        for base in self.fat_offsets:
            struct.pack_into("<H", self.mse, base + 2 * n, value)

    def at(self, n):
        """Byte offset of cluster `n`."""
        return self.data_start + (n - 2) * self.cluster

    def chain(self, n):
        clusters = []
        while 2 <= n < self.end and len(clusters) <= self.clusters:
            clusters.append(n)
            n = self.fat(n)
        return clusters

    def slots(self, directory):
        """The byte offsets of the entries of the root (`directory` None) or
        of the directory at that cluster."""
        if directory is None:
            return [self.root + i * 32 for i in range(self.root_entries)]
        return [self.at(n) + i * 32 for n in self.chain(directory)
                for i in range(self.cluster // 32)]

    def store(self, data):
        """`data` into free clusters (one, zeroed, for none); the first."""
        count = max(1, -(-len(data) // self.cluster))
        chain = [n for n in range(2, self.clusters + 2) if self.fat(n) == 0][:count]
        if len(chain) < count:
            raise SystemExit("rsrc volume is full")
        for i, n in enumerate(chain):
            self.fat(n, chain[i + 1] if i + 1 < len(chain) else self.last)
            chunk = data[i * self.cluster : (i + 1) * self.cluster]
            self.mse[self.at(n) : self.at(n) + self.cluster] = chunk + bytes(self.cluster - len(chunk))
        return chain[0]

    def enter(self, directory, name, first, size, attributes):
        """A long-name entry for `name` in `directory` (see slots), with a ~N
        alias no entry there has; a full subdirectory grows by a cluster."""
        slots = self.slots(directory)
        taken = {bytes(self.mse[s : s + 11]) for s in slots
                 if self.mse[s] not in (0x00, 0xE5) and self.mse[s + 11] != 0x0F}
        short = next((alias for alias in (_short_name(name, n) for n in range(1, 1000))
                      if alias not in taken), None)
        if short is None:
            raise SystemExit(f"rsrc: no free short name for {name}")
        entries = _long_name(name, short) + [_short_entry(short, first, size, attributes)]
        run = []
        for slot in slots:
            run = run + [slot] if self.mse[slot] in (0x00, 0xE5) else []
            if len(run) == len(entries):
                break
        else:
            if directory is None:
                raise SystemExit("rsrc root directory is full")
            more = self.store(bytes(self.cluster))
            self.fat(self.chain(directory)[-1], more)
            run = run + [self.at(more) + i * 32 for i in range(self.cluster // 32)]
            run = run[: len(entries)]
        for slot, entry in zip(run, entries):
            self.mse[slot : slot + 32] = entry

    def delete(self, directory, name):
        """Remove the file `name` of `directory`, if there: its clusters and
        its entries (the long name's too)."""
        slot = self.find(directory, name)
        if slot is None:
            return
        n = struct.unpack_from("<H", self.mse, slot + 26)[0]
        while 2 <= n < self.end:
            following = self.fat(n)
            self.fat(n, 0)
            n = following
        slots = self.slots(directory)
        at = slots.index(slot)
        self.mse[slot] = 0xE5
        while at and self.mse[slots[at - 1] + 11] == 0x0F and self.mse[slots[at - 1]] != 0xE5:
            at -= 1
            self.mse[slots[at]] = 0xE5

    def find(self, directory, name):
        """Offset of the entry called `name` (long or 8.3 name, any case) in
        the root (`directory` None) or the directory at that cluster."""
        if directory is None:
            slots = [self.root + i * 32 for i in range(self.root_entries)]
        else:
            slots = [self.at(n) + i * 32 for n in self.chain(directory)
                     for i in range(self.cluster // 32)]
        parts = {}
        for slot in slots:
            entry = self.mse[slot : slot + 32]
            if entry[0] == 0:
                break
            if entry[0] == 0xE5:
                parts = {}
                continue
            if entry[11] == 0x0F:
                chars = bytes(entry[1:11] + entry[14:26] + entry[28:32]).decode("utf-16-le")
                parts[entry[0] & 0x1F] = chars.split("\0")[0]
                continue
            long_name = "".join(parts[k] for k in sorted(parts))
            parts = {}
            base, ext = entry[0:8].decode("latin1").rstrip(), entry[8:11].decode("latin1").rstrip()
            short = base + ("." + ext if ext else "")
            if name.lower() in (long_name.lower(), short.lower()):
                return slot
        return None


def patch_rsrc_file(mse, path, transform, span=None):
    """Rewrite the rsrc file at `path` ("Resources/Fonts/CJK16.ttf") in place:
    `transform` gets its bytes and returns as many. `span`: see _Fat16."""
    volume = _Fat16(mse, span)
    directory = None
    names = path.split("/")
    for name in names:
        slot = volume.find(directory, name)
        if slot is None:
            raise SystemExit(f"rsrc: no {path}")
        first, size = struct.unpack_from("<HI", mse, slot + 26)
        directory = first
    clusters = volume.chain(first)
    if len(clusters) * volume.cluster < size:
        raise SystemExit(f"rsrc: {path} is cut short")
    data = b"".join(bytes(mse[volume.at(n) : volume.at(n) + volume.cluster]) for n in clusters)[:size]
    patched = transform(data)
    if len(patched) != size:
        raise SystemExit(f"rsrc: {path} must keep its size")
    for i, n in enumerate(clusters):
        chunk = patched[i * volume.cluster : (i + 1) * volume.cluster]
        mse[volume.at(n) : volume.at(n) + len(chunk)] = chunk


def add_rsrc_file(mse, name, data, span=None):
    """Write `name` (with a VFAT long name) into the rsrc volume's root
    directory, replacing an existing file of that name. `span`: see _Fat16."""
    volume = _Fat16(mse, span)
    fat, cluster, clusters = volume.fat, volume.cluster, volume.clusters
    root, root_entries, data_start = volume.root, volume.root_entries, volume.data_start

    short = _short_name(name)
    _remove(mse, root, root_entries, short, fat, volume.end)

    chain = [n for n in range(2, clusters + 2) if fat(n) == 0][: -(-len(data) // cluster)]
    if len(chain) * cluster < len(data):
        raise SystemExit("rsrc volume is full")
    for i, n in enumerate(chain):
        fat(n, chain[i + 1] if i + 1 < len(chain) else volume.last)
        chunk = data[i * cluster : (i + 1) * cluster]
        at = data_start + (n - 2) * cluster
        mse[at : at + cluster] = chunk + bytes(cluster - len(chunk))

    entries = _long_name(name, short) + [_short_entry(short, chain[0] if chain else 0, len(data))]
    slot = _free_slots(mse, root, root_entries, len(entries))
    for i, entry in enumerate(entries):
        mse[root + (slot + i) * 32 : root + (slot + i + 1) * 32] = entry


def add_rsrc_path(mse, path, data, span=None):
    """Write the file at `path` ("plugins_enabled/sysinfo.bwp") into the rsrc
    volume, replacing one of that name and making the directories it lacks.
    Every name gets a VFAT long name and a ~N alias of its own in its
    directory. `span`: see _Fat16."""
    volume = _Fat16(mse, span)
    *directories, name = path.split("/")
    parent = None
    for directory in directories:
        slot = volume.find(parent, directory)
        if slot is None:
            first = volume.store(bytes(volume.cluster))
            dots = bytearray(volume.cluster)
            dots[0:32] = _short_entry(b".".ljust(11), first, 0, 0x10)
            dots[32:64] = _short_entry(b"..".ljust(11), parent or 0, 0, 0x10)
            mse[volume.at(first) : volume.at(first) + volume.cluster] = dots
            volume.enter(parent, directory, first, 0, 0x10)
        elif not mse[slot + 11] & 0x10:
            raise SystemExit(f"rsrc: {directory} is a file")
        else:
            first = struct.unpack_from("<H", mse, slot + 26)[0]
        parent = first
    volume.delete(parent, name)
    volume.enter(parent, name, volume.store(data) if data else 0, len(data), 0x20)


def _short_name(name, number=1):
    """The ~1 alias Windows would pick (our names are plain ASCII); ~`number`
    for the next ones of a directory."""
    base, dot, ext = name.upper().rpartition(".")
    if not dot:  # no extension: a directory
        base, ext = ext, ""
    base = "".join(c if c.isalnum() or c in "_-" else "_" for c in base.replace(" ", ""))
    tail = f"~{number}"
    return (base[: 8 - len(tail)] + tail).ljust(8).encode() + ext[:3].ljust(3).encode()


def _long_name(name, short):
    checksum = 0
    for byte in short:
        checksum = (((checksum & 1) << 7) + (checksum >> 1) + byte) & 0xFF
    units = [ord(c) for c in name] + [0]
    count = -(-len(units) // 13)
    units += [0xFFFF] * (count * 13 - len(units))
    entries = []
    for i in range(count):
        chars = b"".join(struct.pack("<H", u) for u in units[i * 13 : i * 13 + 13])
        entry = bytearray(32)
        entry[0] = (i + 1) | (0x40 if i == count - 1 else 0)
        entry[1:11], entry[11], entry[13] = chars[:10], 0x0F, checksum
        entry[14:26], entry[28:32] = chars[10:22], chars[22:26]
        entries.append(bytes(entry))
    return entries[::-1]  # highest sequence number first on disk


def _short_entry(short, first_cluster, size, attributes=0x20):
    entry = bytearray(32)  # timestamps stay zero
    entry[0:11], entry[11] = short, attributes
    struct.pack_into("<HI", entry, 26, first_cluster, size)
    return bytes(entry)


def _free_slots(mse, root, count_total, needed):
    run = 0
    for i in range(count_total):
        if mse[root + i * 32] in (0x00, 0xE5):
            run += 1
            if run == needed:
                return i - needed + 1
        else:
            run = 0
    raise SystemExit("rsrc root directory is full")


def _remove(mse, root, count_total, short, fat, end):
    for i in range(count_total):
        entry = mse[root + i * 32 : root + i * 32 + 32]
        if entry[0] == 0:
            return
        if entry[0] == 0xE5 or entry[11] == 0x0F or entry[:11] != short:
            continue
        n = struct.unpack_from("<H", entry, 26)[0]
        while 2 <= n < end:
            following = fat(n)
            fat(n, 0)
            n = following
        j = i
        while True:
            mse[root + j * 32] = 0xE5
            j -= 1
            if j < 0 or mse[root + j * 32 + 11] != 0x0F or mse[root + j * 32] == 0xE5:
                break
        return


def stamp_hash(image):
    """Write the image's own sha256 prefix over the CFW Info placeholder (the
    iPod Video's osos; the Classic's bundle: stamp_bundle). The value is the
    hash before stamping, so it names this build."""
    marker = BUILD_HASH.encode()
    digest = hashlib.sha256(memoryview(image)).hexdigest()[:16]
    if len(digest) != len(marker):
        raise SystemExit("the CFW Info placeholder must be as long as the stamp")
    count, at = 0, image.find(marker)
    while at >= 0:
        image[at : at + len(marker)] = digest.encode()
        count += 1
        at = image.find(marker, at + len(marker))
    return digest, count


# The Classic bundle's hash (recipe schema v2): one pass names the build (its
# first 16 hex digits, stamped into CFW Info) and is its golden. SHA-512/256:
# the strength of SHA-256 at SHA-512's speed on 64-bit CPUs without SHA
# instructions (about 1.5x SHA-256's).
BUNDLE_HASH = "sha512_256"


def stamp_bundle(mse):
    """Stamp the Classic bundle in place: its BUNDLE_HASH, before stamping,
    over every CFW Info placeholder (its first 16 hex digits). Returns
    (digest, count, full hex): the full hash is the bundle's golden, as the
    stamped bundle follows from it. One pass over the ~95 MB."""
    marker = BUILD_HASH.encode()
    view = memoryview(mse)
    full = hashlib.new(BUNDLE_HASH, view).hexdigest()
    view.release()
    digest = full[:16]
    stamp_bytes = digest.encode()
    if len(stamp_bytes) != len(marker):
        raise SystemExit("the CFW Info placeholder must be as long as the stamp")
    count, at = 0, mse.find(marker)
    while at >= 0:  # in place: no 90 MB copy
        mse[at : at + len(marker)] = stamp_bytes
        count += 1
        at = mse.find(marker, at + len(marker))
    return digest, count, full
