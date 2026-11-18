# SPDX-License-Identifier: GPL-3.0-or-later
"""What a recipe build needs to know about the stock firmware, so it can run
without it: firmware/<fw>/stock.json.

A recipe (build.py --emit-recipe) is our bytes plus offsets and hashes; the
stock firmware only answers questions while it is built:

- the menu generator (toolkit/menus.py) clones stock resources: which ones
  exist, where they sit in osos.bin, and the few words of each it reads
  (block counts, sizes, kinds, IDs) to find its way around them. The bytes
  themselves stay out of the payload (a heap-push build copies them from the
  user's firmware at runtime), so their content is never needed;
- it reuses a stock string's ID when Apple already has the text: a table of
  sha256(text) -> ID answers that for any text, without the text;
- lba48 (1.1.2) records the sha256 of the 2.0.4 code it copies.

`build.py --describe-stock` records exactly those answers from the real
firmware while generating the menus of every recipe build, writes
stock.json, and checks that replaying it generates the same C; a build with
`--without-firmware` then replays them, and fails (StockGap) on a question
it has no answer for, which means stock.json needs describing again (after
a .ui change that clones another resource).

The checks that need the firmware's bytes (the payload's dead zone is zero,
each hook site holds the instruction it expects) are left to the build with
the firmware and to the installer, which runs them on the user's firmware.
"""

import hashlib
import json
import struct

from . import image
from .resource import Blob

SCHEMA = "bluewheel-stock-v1"


class StockGap(SystemExit):
    """stock.json has no answer: describe the firmware again."""

    def __init__(self, fw, what):
        super().__init__(f"firmware/{fw}/stock.json doesn't know {what}: describe the stock "
                         f"firmware again (python3 build.py --describe-stock --fw {fw})")


def _key(kind, rid):
    return f"{kind}:{rid:#x}"


def _unkey(text):
    kind, rid = text.split(":", 1)
    return kind, int(rid, 16)


def string_hash(text):
    return hashlib.sha256(text.encode("utf-8")).hexdigest()[:24]


def _runs(offsets):
    """Sorted offsets -> [(start, length)] of consecutive ones."""
    runs = []
    for offset in sorted(offsets):
        if runs and runs[-1][0] + runs[-1][1] == offset:
            runs[-1][1] += 1
        else:
            runs.append([offset, 1])
    return runs


# --- recording, against the real firmware ----------------------------------------


class _RecordingIndex:
    def __init__(self, bank):
        self.bank = bank

    def __contains__(self, key):
        found = key in self.bank.real.index
        (self.bank.present if found else self.bank.absent).add(key)
        return found


class RecordingBank:
    """menus.Bank, noting every question the generator asks of it."""

    def __init__(self, real):
        self.real = real
        self.index = _RecordingIndex(self)
        self.present, self.absent = set(), set()
        self.reads = {}  # key -> osos.bin offsets read

    def get(self, kind, rid):
        key = (kind, rid)
        start, size = self.real.index[key]
        self.present.add(key)
        return Blob.stock(self.real.image[start : start + size], key, start, self)

    def read(self, key, offset):
        self.reads.setdefault(key, set()).add(offset)

    def literal(self, key):
        kind, rid = key
        raise SystemExit(f"{kind} {rid:#x}: a build that isn't heap-push puts stock bytes in "
                         "the payload, which stock.json can't describe")

    def strings(self):
        return self.real.strings()

    def describe(self):
        """The answers, as stock.json's "bank" and "strings" sections."""
        resources = {}
        for key in sorted(self.present):
            start, size = self.real.index[key]
            known = {}  # offset in the resource -> the bytes read there
            for offset, length in _runs(self.reads.get(key, ())):
                known[f"{offset - start:#06x}"] = bytes(self.real.image[offset : offset + length]).hex()
            resources[_key(*key)] = {"offset": start, "size": size, "known": known}
        return {
            "resources": resources,
            "absent": [_key(*key) for key in sorted(self.absent)],
            "strings": {string_hash(text): rid for text, rid in sorted(self.real.strings().items())},
        }


# --- replaying, without the firmware ---------------------------------------------


class _DescribedIndex:
    def __init__(self, bank):
        self.bank = bank

    def __contains__(self, key):
        if key in self.bank.resources:
            return True
        if key in self.bank.absent:
            return False
        raise StockGap(self.bank.fw, f"whether {key[0]} {key[1]:#x} exists")


class _DescribedStrings:
    def __init__(self, table):
        self.table = table

    def __contains__(self, text):
        return string_hash(text) in self.table

    def __getitem__(self, text):
        return self.table[string_hash(text)]


class DescribedBank:
    """menus.Bank from stock.json: the bytes the generator never reads are
    zero, and reading one fails."""

    def __init__(self, fw, data):
        self.fw = fw
        self.resources, self.known = {}, {}
        for text, entry in data["resources"].items():
            key = _unkey(text)
            self.resources[key] = (entry["offset"], entry["size"])
            content, known = bytearray(entry["size"]), set()
            for offset, hex_bytes in entry["known"].items():
                offset, chunk = int(offset, 16), bytes.fromhex(hex_bytes)
                content[offset : offset + len(chunk)] = chunk
                known.update(range(entry["offset"] + offset, entry["offset"] + offset + len(chunk)))
            self.known[key] = (bytes(content), known)
        self.absent = {_unkey(text) for text in data["absent"]}
        self.index = _DescribedIndex(self)
        self._strings = _DescribedStrings(data["strings"])

    def get(self, kind, rid):
        key = (kind, rid)
        if key not in self.resources:
            raise StockGap(self.fw, f"{kind} {rid:#x}")
        start, size = self.resources[key]
        return Blob.stock(self.known[key][0], key, start, self)

    def read(self, key, offset):
        if offset not in self.known[key][1]:
            kind, rid = key
            raise StockGap(self.fw, f"byte {offset - self.resources[key][0]:#x} of {kind} {rid:#x}")

    def literal(self, key):
        kind, rid = key
        raise SystemExit(f"{kind} {rid:#x}: only a heap-push build can do without the stock "
                         "firmware (the others copy its bytes into the payload)")

    def strings(self):
        return self._strings


# --- stock.json ---------------------------------------------------------------------


def path(root, fw):
    return root / "firmware" / fw / "stock.json"


def write(root, fw, descriptor, bank, lba48=None):
    data = {
        "schema": SCHEMA,
        "firmware": fw,
        "osos_sha256": descriptor["osos"]["sha256"],
        "note": "What a recipe build needs to know about the stock firmware (toolkit/stock.py). "
                "Written by build.py --describe-stock; no Apple content beyond the few words "
                "the menu generator reads (block counts, sizes, kinds, IDs).",
        **bank.describe(),
    }
    if lba48 is not None:
        data["lba48"] = lba48
    path(root, fw).write_text(json.dumps(data, indent=1, sort_keys=True) + "\n")
    return data


class Stock:
    """firmware/<fw>/stock.json, loaded."""

    def __init__(self, root, fw, descriptor):
        file = path(root, fw)
        if not file.exists():
            raise SystemExit(f"{file} is missing: describe the stock firmware "
                             f"(python3 build.py --describe-stock --fw {fw})")
        self.fw = fw
        self.data = json.loads(file.read_text())
        if self.data.get("schema") != SCHEMA:
            raise SystemExit(f"{file}: not a {SCHEMA} file")
        if self.data["osos_sha256"] != descriptor["osos"]["sha256"]:
            raise SystemExit(f"{file} describes another osos.bin than firmware.json pins")

    def bank(self):
        return DescribedBank(self.fw, self.data)

    def lba48(self):
        if "lba48" not in self.data:
            raise StockGap(self.fw, "the lba48 patch")
        return self.data["lba48"]


def stand_in(descriptor, hooks):
    """A zero osos.bin of the stock size holding only what we already know:
    the bytes each hook expects at its site (src/, sites.h) and the
    relocator literals (firmware.json). The build runs its usual placement
    on it for the checks that need no Apple bytes (sizes, ranges, overlaps,
    branch reach, the body size); the result is never written out."""
    data = bytearray(descriptor["osos"]["bytes"])
    tail = descriptor["relocator_tail"]
    data[tail["offset"] : tail["offset"] + 12] = struct.pack("<3I", *tail["words"])
    for hook in hooks:
        offset = hook.address - image.RUNTIME_BASE + descriptor["load_offset"]
        data[offset : offset + len(hook.before)] = hook.before
    return bytes(data)
