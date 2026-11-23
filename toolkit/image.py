# SPDX-License-Identifier: GPL-3.0-or-later
"""Patch a plaintext osos.bin: drop the payload into its dead zone and
rewrite the hook sites the C sources declare."""

import struct

from .compile import BRANCH, CALL, JUMP, POINTER, WORD

RUNTIME_BASE = 0x08000000  # the Classic; the iPod Video runs its image at 0 (firmware.json)


def arm_bl(address, target, condition=0xE, link=True):
    """An ARM B or BL at `address` to `target`: the condition, the opcode, and
    how many words on from the PC, which is two instructions ahead."""
    words, odd = divmod(target - (address + 8), 4)
    try:
        offset = words.to_bytes(3, "little", signed=True)
    except OverflowError:
        odd = True
    if odd or address & 3:
        raise SystemExit(f"no branch from {address:#x} to {target:#x}")
    return int.from_bytes(offset + bytes([condition << 4 | (0xB if link else 0xA)]), "little")


class Image:
    """osos.bin plus the spans written so far; spans may not overlap."""

    def __init__(self, osos, load_offset, runtime_base=RUNTIME_BASE):
        self.original = bytes(osos)
        self.data = bytearray(osos)
        self.load_offset = load_offset  # file offset of runtime_base
        self.runtime_base = runtime_base
        self.spans = []

    def offset(self, address):
        return address - self.runtime_base + self.load_offset

    def write(self, offset, data, expect=None, iram=False):
        """`iram` allows the part of the file OSOS copies to IRAM (below
        load_offset), for the relocator literal only."""
        end = offset + len(data)
        if offset < (0x800 if iram else self.load_offset) or end > len(self.data):
            raise SystemExit(f"write {offset:#x}..{end:#x} outside the image")
        for start, stop in self.spans:
            if offset < stop and start < end:
                raise SystemExit(f"write {offset:#x}..{end:#x} overlaps {start:#x}..{stop:#x}")
        if expect is not None and self.original[offset : offset + len(expect)] != expect:
            found = self.original[offset : offset + len(expect)].hex()
            raise SystemExit(f"hook at {offset:#x}: expected {expect.hex()}, image has {found}")
        self.spans.append((offset, end))
        self.data[offset:end] = data


def place_payload(image, code, symbols, upto=None):
    """The payload is linked to run where the ONB's flat load puts its file
    offset; the whole reservation must be an unused zero gap in stock. With
    `upto` (1.3), only start..upto is taken, so the rest of the area stays
    free for what the build puts after the payload."""
    start, end = symbols["__payload_start"], symbols["__payload_end"]
    limit, offset = symbols["__payload_limit"], symbols["__payload_file_offset"]
    if symbols["__osos_load_offset"] != image.load_offset:
        raise SystemExit("payload linked for a different OSOS_LOAD_OFFSET")
    if image.offset(start) != offset:
        raise SystemExit("CFW_PAYLOAD_FILE_OFFSET does not match CFW_PAYLOAD_BASE")
    if len(code) > limit - start or end > limit:
        raise SystemExit(f"payload is {end - start} bytes; the dead zone holds {limit - start}")
    reserved = (upto or limit) - start
    if any(image.original[offset : offset + reserved]):
        raise SystemExit("the payload dead zone is not all zero in this osos.bin")
    image.write(offset, code + bytes(reserved - len(code)))
    return end - start, limit - start


IMG1_HEADER = 0x800
SIZE_STEP = 0x100000  # IMG1 size fields that booted were whole MiB (bundle.py adds 0x800)
MAX_SIZE = 0xC00000   # largest body tried on a device: 12 MiB, both firmwares


def place_high(image, high, symbols, relocator_tail, stock_bss_end):
    """Append the payload's .high section and lengthen OSOS's relocator so it
    copies the section into place.

    On entry OSOS copies itself out of the ONB's buffer: IRAM first, then the
    body to 0x08000000 in two runs. The second run's literals are
    {source offset, destination, length}; stretching its length carries the
    copy past the stock body (over Apple's BSS, which OSOS clears later)
    through the end of the appended section. The copy is a memmove whose
    source sits above its destination, so the ONB buffer can be anywhere."""
    base, end = symbols["__high_start"], symbols["__high_end"]
    if len(high) != end - base:
        raise SystemExit(".high size differs from its symbols")
    if base < stock_bss_end:
        raise SystemExit(f".high at {base:#x} is inside Apple's BSS (ends {stock_bss_end:#x})")
    literals = relocator_tail["offset"]
    source, dest, length = relocator_tail["words"]
    stock = struct.pack("<3I", source, dest, length)
    if image.original[literals : literals + 12] != stock:
        raise SystemExit("relocator literals differ from firmware.json")
    # Stock files carry a short trailer the copy never takes (a few bytes of
    # Apple's, then the decrypt's padding of the body to 0x30: 12 bytes on
    # 2.0.4, 0x24 on 2.0.5); the longer copy now drops it at the start of
    # BSS, which OSOS clears.
    if dest - RUNTIME_BASE != source or not 0 <= len(image.original) - image.offset(
            dest + length) < 0x40:
        raise SystemExit("relocator tail does not end at the stock body end")
    offset = image.offset(base)
    size = offset + len(high)
    size += -(size + IMG1_HEADER) % SIZE_STEP
    if size + IMG1_HEADER > MAX_SIZE:
        raise SystemExit(f"OSOS body would be {size + IMG1_HEADER:#x} bytes; only "
                         f"{MAX_SIZE:#x} has booted on a device")
    image.data += bytes(size - len(image.data))
    image.write(offset, high)
    image.write(literals + 8, struct.pack("<I", base + len(high) - dest),
                expect=struct.pack("<I", length), iram=True)
    return size + IMG1_HEADER


def apply_hooks(image, hooks, symbols):
    start, end = symbols["__payload_start"], symbols["__payload_end"]
    for hook in hooks:
        if hook.kind == WORD:
            value = hook.value
        else:
            value = symbols.get(hook.symbol)
            if value is None:
                raise SystemExit(f"hook target {hook.symbol} is not linked")
            # Hooked native call sites and pointers run ARM code (PATCH_ARM).
            high = symbols.get("__high_start", 0) <= value < symbols.get("__high_end", 0)
            if value % 4 or not (start <= value < end or high):
                raise SystemExit(f"hook target {hook.symbol} must be ARM code in the payload")
        if hook.address % 4:
            raise SystemExit(f"unaligned hook at {hook.address:#x}")
        if hook.kind == CALL:  # keep the stock condition (PATCH_CALL_COND)
            value = arm_bl(hook.address, value, hook.before[3] >> 4)
        if hook.kind == BRANCH:  # the stock word is any instruction; the wrapper runs it
            value = arm_bl(hook.address, value, link=False)
        data = struct.pack("<I", value)
        if hook.kind == JUMP:
            data = struct.pack("<II", 0xE51FF004, value)  # ldr pc, [pc, #-4]; .word value
        image.write(image.offset(hook.address), data, expect=hook.before)
