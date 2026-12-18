# SPDX-License-Identifier: GPL-3.0-or-later
"""Built images against tests/golden.json: no unintended change.

Builds every profile on both firmwares (plus 1.1.2 `bt --with lba48`) with a
pinned CFW Info revision and compares the sha256 of osos.bin and
CFW_EXTRA.BIN with the manifest. A mismatch means the bytes changed: if that
was intended, review it and record the new hashes with

    UPDATE_GOLDEN=1 python3 -m unittest discover -s tests -k images

Needs the ARM toolchain and the Apple inputs under inputs/ (prepare.py); the
test skips without them. The manifest holds hashes only, no Apple bytes.

Also checks the high section (payload.lds.S, toolkit/image.py
place_high) by replaying OSOS's start-up relocator on each built image (a
model of its three copies, using the literals in the image itself, after
checking the relocator code is stock but for the one length word).
"""

import hashlib
import json
import os
import shutil
import struct
import subprocess
import sys
import tempfile
import unittest
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT))

from toolkit import compile  # noqa: E402

GOLDEN = ROOT / "tests" / "golden.json"
REVISION = "golden"
BUILDS = [
    ("2.0.4", "core", []), ("2.0.4", "bt", []), ("2.0.4", "albumyear", []),
    ("2.0.4", "clicker", []), ("2.0.4", "resampler", []), ("2.0.4", "clock24", []),
    ("1.1.2", "core", []), ("1.1.2", "bt", []), ("1.1.2", "bt", ["lba48"]),
    ("1.1.2", "albumyear", []), ("1.1.2", "clicker", []), ("1.1.2", "resampler", []),
    ("1.1.2", "lba", []),
    ("2.0.4", "full", []), ("1.1.2", "full", []),
    ("2.0.4", "full", ["debug"]), ("1.1.2", "full", ["debug"]),  # build.py --debug
    ("2.0.4", "formats", []), ("1.1.2", "formats", []),
    ("2.0.4", "ble", []), ("1.1.2", "ble", []),
    ("2.0.4", "sysinfo", []), ("1.1.2", "sysinfo", []),  # the opt-in Bluewheel key
    ("1.1.2", "core", ["high"]),  # build.py --high: the high-section device canary
    ("2.0.5", "core", []), ("2.0.5", "bt", []), ("2.0.5", "albumyear", []),
    ("2.0.5", "clicker", []), ("2.0.5", "resampler", []), ("2.0.5", "clock24", []),
    ("2.0.5", "full", []), ("2.0.5", "full", ["debug"]), ("2.0.5", "formats", []),
    ("2.0.5", "ble", []), ("2.0.5", "sysinfo", []),
    # The plugins' base (its plugins are pinned by firmware/goldens.json, in its recipe).
    ("2.0.4", "base", []), ("2.0.5", "base", []), ("1.1.2", "base", ["lba48"]),
]


def _inputs_present():
    for fw in ("2.0.4", "2.0.5", "1.1.2"):
        pin = json.loads((ROOT / "firmware" / fw / "firmware.json").read_text())["osos"]
        found = any(p.is_file() and p.stat().st_size == pin["bytes"]
                    for d in (ROOT / "inputs").glob("*") if d.is_dir() for p in d.iterdir())
        if not found:
            return False
    return True


def _toolchain_present():
    return any(shutil.which(prefix + "gcc") for prefix in ("arm-none-eabi-", "arm-elf-eabi-"))


def _find_osos(fw, descriptor):
    pin = descriptor["osos"]
    for directory in sorted((ROOT / "inputs").glob("*")):
        for path in directory.iterdir() if directory.is_dir() else []:
            if path.is_file() and path.stat().st_size == pin["bytes"]:
                data = path.read_bytes()
                if hashlib.sha256(data).hexdigest() == pin["sha256"]:
                    return data
    raise AssertionError(f"stock {fw} osos.bin not found")


def _sha256(path):
    return hashlib.sha256(path.read_bytes()).hexdigest() if path.exists() else None


@unittest.skipIf(os.environ.get("BLUEWHEEL_IMAGES_CHECKED") == "1",
                 "release.py ran it already (step 2, UPDATE_GOLDEN)")
@unittest.skipUnless((ROOT / "inputs").is_dir() and _inputs_present(),
                     "Apple inputs not under inputs/ (see prepare.py)")
@unittest.skipUnless(_toolchain_present(), "ARM toolchain not found")
class Images(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.out = tempfile.TemporaryDirectory()
        cls.failed, cls.symbols = [], {}
        # The builds' scratch trees in the test's own folder (not the checkout's .work, where an older build's
        # payload could stand in for this one's), each deleted once its symbols are read and the two payload
        # blobs the relocation check compares are kept beside the build's output.
        work = Path(cls.out.name) / "work"
        env = {k: v for k, v in os.environ.items() if k != "BLUEWHEEL_CLEAN_WORK"}
        env["BLUEWHEEL_WORK"] = str(work)

        def build(fw, profile, addons):
            command = [sys.executable, str(ROOT / "build.py"), profile, "--fw", fw,
                       "--revision", REVISION, "--out", cls.out.name]
            for addon in addons:
                command += (["--high"] if addon == "high" else ["--debug"] if addon == "debug"
                            else ["--with", addon])
            result = subprocess.run(command, cwd=ROOT, capture_output=True, text=True, env=env)
            name = "+".join([profile, *addons])
            tree = work / fw / name
            elf = tree / "payload" / "payload.elf"
            symbols = compile.symbols(None, elf) if not result.returncode and elf.exists() else None
            kept = Path(cls.out.name) / "kept" / fw / name
            kept.mkdir(parents=True, exist_ok=True)
            for blob in ("payload.bin", "payload.high.bin"):
                if (tree / "payload" / blob).exists():
                    shutil.copy2(tree / "payload" / blob, kept / blob)
            shutil.rmtree(tree, ignore_errors=True)
            return result, symbols

        # Each build has its own scratch tree and output folder: they run side by side.
        with ThreadPoolExecutor(os.cpu_count()) as pool:
            results = list(pool.map(lambda b: build(*b), BUILDS))
        for (fw, profile, addons), (result, symbols) in zip(BUILDS, results):
            name = "+".join([profile, *addons])
            if result.returncode:
                cls.failed.append(f"{fw}/{name}:\n{result.stdout}{result.stderr}")
                continue
            if symbols is not None:
                cls.symbols[f"{fw}/{name}"] = symbols

    @classmethod
    def tearDownClass(cls):
        cls.out.cleanup()

    def folder(self, key):
        return Path(self.out.name) / key

    def test_images_match_golden(self):
        golden = json.loads(GOLDEN.read_text()) if GOLDEN.exists() else {}
        actual = {}
        for fw, profile, addons in BUILDS:
            key = f"{fw}/{'+'.join([profile, *addons])}"
            if (self.folder(key) / "osos.bin").exists():
                actual[key] = {"osos.bin": _sha256(self.folder(key) / "osos.bin"),
                               "CFW_EXTRA.BIN": _sha256(self.folder(key) / "CFW_EXTRA.BIN")}
        self.assertFalse(self.failed, "build failed:\n" + "\n".join(self.failed))
        if os.environ.get("UPDATE_GOLDEN"):
            GOLDEN.write_text(json.dumps(actual, indent=2, sort_keys=True) + "\n")
            self.skipTest(f"wrote {GOLDEN.relative_to(ROOT)}")
        for key, hashes in actual.items():
            with self.subTest(key):
                self.assertIn(key, golden, "not in golden.json; run with UPDATE_GOLDEN=1")
                self.assertEqual(hashes, golden[key],
                                 "image bytes changed; if intended, UPDATE_GOLDEN=1")

    def test_high_section_lands_after_relocation(self):
        """Replay the relocator on every image that has a high section."""
        checked = 0
        for key, symbols in self.symbols.items():
            if "__high_start" not in symbols:
                continue
            fw = key.split("/")[0]
            with self.subTest(key):
                checked += 1
                self.check_relocation(fw, key, symbols)
        self.assertGreater(checked, 0, "no build with a high section")

    def check_relocation(self, fw, key, symbols):
        descriptor = json.loads((ROOT / "firmware" / fw / "firmware.json").read_text())
        stock = _find_osos(fw, descriptor)
        built = (self.folder(key) / "osos.bin").read_bytes()
        load = descriptor["load_offset"]
        tail = descriptor["relocator_tail"]["offset"]
        source, dest, _ = descriptor["relocator_tail"]["words"]
        # The IRAM part (relocator included) is stock but for the length word.
        self.assertEqual(built[:tail + 8], stock[:tail + 8])
        self.assertEqual(built[tail + 12:load], stock[tail + 12:load])
        self.assertEqual((len(built) + 0x800) % 0x100000, 0, "IMG1 size not whole MiB")
        self.assertLessEqual(len(built) + 0x800, 0xC00000)
        # The relocator's copies, with the literals the image carries.
        src, dst, length = struct.unpack_from("<3I", built, tail)
        self.assertEqual((src, dst), (source, dest))
        ram = bytearray(built[load:load + src])            # body run 1 -> 0x08000000
        ram += built[load + src:load + src + length]        # run 2 -> dest
        self.assertEqual(len(ram), dest + length - 0x08000000)

        def at(address, size):
            return bytes(ram[address - 0x08000000:address - 0x08000000 + size])

        high = symbols["__high_end"] - symbols["__high_start"]
        kept = Path(self.out.name) / "kept" / key
        self.assertEqual(at(symbols["__high_start"], high), (kept / "payload.high.bin").read_bytes())
        low = (kept / "payload.bin").read_bytes()
        self.assertEqual(at(symbols["__payload_start"], len(low)), low)
        # Stock body unchanged outside our writes, up to the stock end.
        stock_end = dest + descriptor["relocator_tail"]["words"][2]
        start = symbols["__payload_start"] - 0x08000000
        self.assertEqual(ram[:start][:0x1000], stock[load:load + 0x1000])
        self.assertLess(stock_end, symbols["__high_start"])
        self.assertLessEqual(descriptor["bss_end"], symbols["__high_start"])
        # The heap starts past CFW_EXTRA's window; CFW_EXTRA past the high section.
        if not (self.folder(key) / "CFW_EXTRA.BIN").exists():
            return  # core+high: no CFW_EXTRA
        extra = (self.folder(key) / "CFW_EXTRA.BIN").read_bytes()
        load_addr = struct.unpack_from("<I", extra, 8)[0]
        self.assertGreaterEqual(load_addr, symbols["__high_end"])
        self.assertTrue(struct.pack("<I", load_addr) in low,
                        "loader does not carry CFW_EXTRA's load address")



if __name__ == "__main__":
    unittest.main()
