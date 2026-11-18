# SPDX-License-Identifier: GPL-3.0-or-later
"""OSOS's UI resources as the menu generator (toolkit/menus.py) handles them:
their bytes, with a note of which are Apple's; the block lists most of them
are; the events of screens and layouts; and Apple's resource bank.

A new menu is mostly made of copies of stock resources, and none of those
bytes may end up in a payload or a recipe. So a Blob knows its stock spans:
which part of it came from where in osos.bin. A build then writes a span as
"copy this much from there" and only our own bytes as bytes.
"""

import struct
from typing import NamedTuple

FIRST_ID = 0x0CF00000  # our resource IDs; Apple's bank has none from here on
ID_ROOM = 0x100000

SORC = int.from_bytes(b"SORC", "big")
STRINGS, SETTINGS = 0x80, 0x8900  # what a SORC reads: a Str by its ID, a property of the Settings model


def u32(value):
    return value.to_bytes(4, "little")


class Span(NamedTuple):
    """Bytes start..end of a Blob are osos.bin's from `offset`, out of the
    stock resource `key`. `reader` (toolkit/stock.py) is told what the
    generator reads of them: all a build without the firmware has to know."""
    start: int
    end: int
    key: tuple
    offset: int
    reader: object = None

    def cut(self, start, end, moved=0):
        """The part inside start..end, `moved` bytes further on; None if none is."""
        first, last = max(self.start, start), min(self.end, end)
        if first >= last:
            return None
        return self._replace(start=first + moved, end=last + moved,
                             offset=self.offset + first - self.start)

    def continued_by(self, other):
        return (self.end == other.start and self.key == other.key
                and self.offset + self.end - self.start == other.offset)


class Blob:
    """A resource's bytes and its stock spans, in order; the rest is ours."""

    def __init__(self, data=b""):
        self.data = bytearray(data.data if isinstance(data, Blob) else data)
        self.spans = list(data.spans) if isinstance(data, Blob) else []

    @classmethod
    def stock(cls, data, key, offset, reader=None):
        blob = cls(data)
        if blob.data:
            blob.spans.append(Span(0, len(blob.data), key, offset, reader))
        return blob

    def __len__(self):
        return len(self.data)

    def _within(self, start, end, moved=0):
        return [part for part in (span.cut(start, end, moved) for span in self.spans) if part]

    def _check_word(self, at):
        if not 0 <= at <= len(self.data) - 4:
            raise ValueError(f"no word at {at:#x} in a resource of {len(self.data):#x} bytes")

    def slice(self, start, end):
        part = Blob(self.data[start:end])
        part.spans = self._within(start, end, -start)
        return part

    def word(self, at):
        self._check_word(at)
        for span in self._within(at, at + 4):
            if span.reader:
                for i in range(span.end - span.start):
                    span.reader.read(span.key, span.offset + i)
        return int.from_bytes(self.data[at:at + 4], "little")

    def put(self, at, value):
        self._check_word(at)
        self.data[at:at + 4] = u32(value)
        self.spans = self._within(0, at) + self._within(at + 4, len(self.data))

    def append(self, other):
        other = other if isinstance(other, Blob) else Blob(other)
        for span in other._within(0, len(other), len(self)):
            if self.spans and self.spans[-1].continued_by(span):
                span = self.spans.pop()._replace(end=span.end)
            self.spans.append(span)
        self.data += other.data

    def runs(self):
        """(position, osos.bin offset, size) of each stock span."""
        return [(span.start, span.offset, span.end - span.start) for span in self.spans]

    def written_out(self):
        """The whole blob goes into the payload as it is, Apple's bytes too:
        a build without the firmware can't have that."""
        for span in self.spans:
            if span.reader:
                span.reader.literal(span.key)


def patched(blob, words):
    """A copy with some words replaced: {offset: value}."""
    copy = Blob(blob)
    for at, value in words.items():
        copy.put(at, value)
    return copy


# --- block lists ---------------------------------------------------------------
# A count, then for each block its size, its kind and its bytes, padded to 4.


def pack_block(kind, data):
    block = Blob(u32(len(data)) + u32(kind))
    block.append(data)
    block.append(bytes(-len(data) % 4))
    return block


def join_blocks(blocks):
    joined = Blob(u32(len(blocks)))
    for block in blocks:
        joined.append(pack_block(*block))
    return joined


def split_blocks(blob):
    """[(kind, Blob)] of a block list, which must be nothing but that."""
    def block(at):
        size = blob.word(at)
        end = at + 8 + size
        if end > len(blob):
            raise ValueError(f"the block at {at:#x} is longer than its resource")
        return (blob.word(at + 4), blob.slice(at + 8, end)), end + -end % 4

    blocks, at = [], 4
    for _ in range(blob.word(0)):
        found, at = block(at)
        blocks.append(found)
    if at != len(blob):
        raise ValueError(f"a block list ends at {at:#x} of {len(blob):#x} bytes")
    return blocks


# --- sources and events ----------------------------------------------------------


def source_block(domain, value, style=1):
    """What a view shows, as one block: `value` of `domain` (STRINGS,
    SETTINGS or a model's), drawn in `style`."""
    return SORC, struct.pack("<3I", domain, value, style)


def source(domain, value, style=1):
    return join_blocks([source_block(domain, value, style)])


def counted(records):
    return u32(len(records)) + b"".join(records)


def _text(text):
    data = text.encode("utf-8")
    return u32(len(data)) + data


def event(trigger, handler="", *steps):
    """An event of a screen or a layout: when `trigger` happens, the action
    `handler` runs (none: ""), then the navigator's steps, each its name and
    its arguments."""
    record = _text(trigger) + b"1" + _text(handler) + u32(len(steps))
    for name, *arguments in steps:
        record += _text(name) + counted([_text(argument) for argument in arguments])
    return record


def row_event(item, what, handler="", *steps):
    """An event of the list row with this item: "chosen", "delayedselected"."""
    return event(f"list.pid.{item}.{what}", handler, *steps)


# --- Apple's bank ------------------------------------------------------------------


class Bank:
    """The resource bank in a plaintext osos.bin: a header (version, where the
    data starts, how many kinds), a table entry per kind, and per kind a
    table of its resources. `index`: (kind, ID) -> (osos.bin offset, size)."""

    def __init__(self, image, offset, header):
        if struct.unpack_from("<3I", image, offset) != tuple(header):
            raise ValueError("resource bank does not match this firmware")
        self.image = image
        _, data, kinds = header
        self.index = {}
        for tag, count, _, table in self._table("<4I", offset + 12, kinds):
            kind = tag.to_bytes(4, "big").decode("ascii")
            for rid, start, size in self._table("<3I", offset + table, count):
                self.index[kind, rid] = offset + data + start, size
        if any(0 <= rid - FIRST_ID < ID_ROOM for _, rid in self.index):
            raise ValueError("a stock resource has an ID of ours")
        self._ids = None

    def _table(self, layout, start, rows):
        return struct.iter_unpack(layout, self.image[start:start + rows * struct.calcsize(layout)])

    def get(self, kind, rid):
        start, size = self.index[kind, rid]
        return Blob.stock(self.image[start:start + size], (kind, rid), start)

    def strings(self):
        """Stock 'Str ' text -> its ID (the lowest one with that text). Every
        language bank has the same IDs, so OSOS translates a row that points
        at one."""
        if self._ids is None:
            texts = {rid: self.image[start:start + size]
                     for (kind, rid), (start, size) in self.index.items() if kind == "Str "}
            self._ids = {bytes(texts[rid]).rstrip(b"\0").decode("utf-8", "replace"): rid
                         for rid in sorted(texts, reverse=True)}
        return self._ids
