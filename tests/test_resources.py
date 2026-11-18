# SPDX-License-Identifier: GPL-3.0-or-later
"""Segmented UI resources replay to the bytes they stand for.

For every heap-push profile (segmented resources, src/core/resources.c)
this generates the UI resources twice from the user's own osos.bin: once
whole and once segmented. Each segmented resource is then rebuilt the way
cfw_install_resources does on the device -- its literal bytes plus spans
copied from the loaded OSOS image -- and must equal the whole one, and no
literal byte may be one the generator copied from a stock resource.

Needs the Apple inputs under inputs/ (prepare.py); skips without them.
"""

import hashlib
import json
import re
import sys
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT))

import build  # noqa: E402
from toolkit import menus  # noqa: E402

_ARRAY = re.compile(r"static const (unsigned char|uint32_t) (resource_\d+(?:_segments)?)\[\] = \{(.*?)\};",
                    re.S)
_ENTRY = re.compile(r"\{(0x[0-9a-f]+), (0x[0-9a-f]+), (sizeof\(resource_\d+\)|\d+), (resource_\d+), "
                    r"(resource_\d+_segments|0), (\d+)\}")


def _find_osos(fw):
    pin = json.loads((ROOT / "firmware" / fw / "firmware.json").read_text())["osos"]
    for directory in sorted((ROOT / "inputs").glob("*")):
        if not directory.is_dir():
            continue
        for path in directory.iterdir():
            if path.is_file() and path.stat().st_size == pin["bytes"]:
                data = path.read_bytes()
                if hashlib.sha256(data).hexdigest() == pin["sha256"]:
                    return data
    return None


def _generate(fw, profile, debug, segmented, out):
    descriptor = json.loads((ROOT / "firmware" / fw / "firmware.json").read_text())
    osos = _find_osos(fw)
    bank = menus.Bank(osos, descriptor["resource_bank"]["offset"],
                      descriptor["resource_bank"]["header"])
    ui = [build.SRC / "ui" / n for n in [*(["cfw_info.ui"] if debug else []), *profile.get("ui", [])]]
    icons = (build.STATUSBAR_ICONS if "CFW_FEATURE_BT_STATUSBAR" in profile.get("defines", [])
             else None)
    menus.generate(ui, bank, descriptor["resources"], out,
                   {"revision": "test", "hash": menus.BUILD_HASH}, segmented=segmented,
                   load_offset=descriptor["load_offset"], statusbar_icons=icons, debug=debug,
                   ble=fw in profile.get("ble", []))
    return (out / "ui_resources.c").read_text(), osos, descriptor["load_offset"]


def _parse(source):
    """(kind, id) -> (size, literal bytes, segment words or None)."""
    arrays = {}
    for ctype, name, body in _ARRAY.findall(source):
        body = re.sub(r"\(([^)]*)\)", r"\1", body)
        values = [int(v, 0) for v in re.findall(r"0x[0-9a-fA-F]+|\d+", body)]
        arrays[name] = bytes(values) if ctype == "unsigned char" else values
    out = {}
    for kind, rid, size, data, segments, count in _ENTRY.findall(source):
        literal = arrays[data]
        words = arrays[segments] if segments != "0" else None
        size = len(literal) if size.startswith("sizeof") else int(size)
        out[int(kind, 16), int(rid, 16)] = (size, literal, words, int(count))
    return out


def _replay(literal, words, image, load_offset):
    """resources.c assemble(): literal runs and copies from the OSOS image."""
    out, position, i = bytearray(), 0, 0
    while i < len(words):
        size = words[i] & 0x7FFFFFFF
        if words[i] & 0x80000000:
            offset = words[i + 1] - menus.RUNTIME_BASE + load_offset
            out += image[offset:offset + size]
            i += 2
        else:
            out += literal[position:position + size]
            position += size
            i += 1
    # An all-span resource has no literal bytes; _bytes then emits one 0
    # so the C array is not empty.
    if position != len(literal) and not (position == 0 and literal == b"\0"):
        raise AssertionError(f"unused literal bytes ({position} of {len(literal)} used)")
    return bytes(out)


def _heap_push_builds():
    for name, profile in sorted(build.PROFILES.items()):
        if profile.get("sources") is None or "CFW_HEAP_PUSH_ONLY" not in profile.get("defines", []):
            continue
        for fw in profile.get("firmwares", build.CLASSIC):
            if fw in build.CLASSIC:
                for debug in (False, True):
                    yield fw, name, profile, debug


class SegmentedResources(unittest.TestCase):
    def test_segmented_resources_replay_to_whole(self):
        ran = 0
        for fw, name, profile, debug in _heap_push_builds():
            if _find_osos(fw) is None:
                continue
            with self.subTest(fw=fw, profile=name, debug=debug), \
                    tempfile.TemporaryDirectory() as whole_dir, \
                    tempfile.TemporaryDirectory() as seg_dir:
                whole_src, image, load_offset = _generate(fw, profile, debug, False, Path(whole_dir))
                seg_src, _, _ = _generate(fw, profile, debug, True, Path(seg_dir))
                whole, segmented = _parse(whole_src), _parse(seg_src)
                self.assertEqual(whole.keys(), segmented.keys())
                for key, (size, literal, words, count) in segmented.items():
                    expected = whole[key][1]
                    self.assertEqual(size, len(expected), f"{key}: declared size")
                    if words is None:
                        self.assertEqual(literal, expected, f"{key}: whole resource")
                        continue
                    flagged = sum(1 for w in words if w & 0x80000000)
                    self.assertEqual(count, len(words) - flagged, f"{key}: segment count")
                    self.assertEqual(_replay(literal, words, image, load_offset), expected,
                                     f"{key}: replay")
                ran += 1
        if not ran:
            self.skipTest("Apple inputs not under inputs/ (see prepare.py)")

    def test_no_stock_bytes_in_segmented_literals(self):
        """With segmentation every byte copied from a stock resource is a span,
        so none is left in the payload's literals -- Views included."""
        ran = 0
        for fw, name, profile, debug in _heap_push_builds():
            osos = _find_osos(fw)
            if osos is None:
                continue
            with self.subTest(fw=fw, profile=name, debug=debug):
                descriptor = json.loads((ROOT / "firmware" / fw / "firmware.json").read_text())
                bank = menus.Bank(osos, descriptor["resource_bank"]["offset"],
                                  descriptor["resource_bank"]["header"])
                captured = []
                original = menus.resources_c

                def capture(m, segmented, load_offset, l10n=None):
                    captured.append(m)
                    return original(m, segmented, load_offset, l10n)

                menus.resources_c = capture
                try:
                    with tempfile.TemporaryDirectory() as out:
                        ui = [build.SRC / "ui" / n
                              for n in [*(["cfw_info.ui"] if debug else []), *profile.get("ui", [])]]
                        icons = (build.STATUSBAR_ICONS
                                 if "CFW_FEATURE_BT_STATUSBAR" in profile.get("defines", []) else None)
                        menus.generate(ui, bank, descriptor["resources"], Path(out),
                                       {"revision": "test", "hash": menus.BUILD_HASH},
                                       segmented=True, load_offset=descriptor["load_offset"],
                                       statusbar_icons=icons, debug=debug,
                                       ble=fw in profile.get("ble", []))
                finally:
                    menus.resources_c = original
                whole = [(kind, hex(rid)) for (kind, rid), blob in captured[0].added.items()
                         if any(True for _ in blob.runs())
                         and not menus.is_segmented(kind, blob, True)]
                self.assertEqual(whole, [], "resources emitted whole despite stock bytes")
                ran += 1
        if not ran:
            self.skipTest("Apple inputs not under inputs/ (see prepare.py)")


if __name__ == "__main__":
    unittest.main()
