# SPDX-License-Identifier: GPL-3.0-or-later
"""The iPod Video's recipes (build.py --fw 1.3 --emit-recipe, toolkit/recipe.py
emit_pp): replayed on Apple's osos and rsrc images, a recipe gives exactly
the osos.bin and rsrc.bin build.py writes, and a build without the firmware
writes the same recipe.

Builds core, each 1.3 feature on its own, full (every feature), bt --demo
and the --debug builds (core, bt, full) three ways: with the firmware
(osos.bin, rsrc.bin and the recipe), --recipe-only, and --without-firmware,
as tests/test_images.py picks the Classic's. Every set is built both ways and
checked against firmware/goldens.json by a release (release.py: build.py
--record-goldens, then --verify-goldens --without-firmware), so this does
not build all of them again. Then:

- toolkit/recipe.apply_pp on the stock images gives the built osos.bin and
  rsrc.bin (rsrc: the stock image when the build adds nothing), and the
  goldens the recipe names;
- the recipe directories match (goldens.fingerprint), so firmware/goldens.json
  pins a build without the firmware.

Needs the ARM toolchain and the 1.3 images under inputs/ (the osos and rsrc of
a 5.5G's firmware partition, or of Apple's iPod_25.1.3.ipsw); skips without.
"""

import hashlib
import json
import os
import shutil
import subprocess
import sys
import tempfile
import unittest
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT))
import build  # noqa: E402
from toolkit import goldens, recipe  # noqa: E402

BUILDS = ([("core", []), *((f, []) for f in build.PP_FEATURES["1.3"]), ("full", [])]
          + [("bt", ["--demo"]), ("core", ["--debug"]), ("bt", ["--debug"]),
             ("full", ["--debug"])])
DESCRIPTOR = json.loads((ROOT / "firmware" / "1.3" / "firmware.json").read_text())


def _find(pin):
    for directory in sorted((ROOT / "inputs").glob("*")):
        for path in sorted(directory.iterdir()) if directory.is_dir() else []:
            if path.is_file() and path.stat().st_size == pin["bytes"]:
                data = path.read_bytes()
                if hashlib.sha256(data).hexdigest() == pin["sha256"]:
                    return data
    return None


OSOS, RSRC = _find(DESCRIPTOR["osos"]), _find(DESCRIPTOR["rsrc"])


class StockIndex:
    """Where a 64-byte run of the stock images is, without scanning them: the
    images' 16-byte chunks at every 8-byte-aligned offset. A run at offset s
    holds, for its alignment k = -s mod 8, the chunks at k, k + 8, .. k + 48;
    the one with the fewest places is looked up and each place compared.
    Built once per test run (1.5 s)."""
    KEY, STEP, RUN = 16, 8, 64
    _built = None

    def __new__(cls, images):
        if cls._built is None or cls._built.images is not images:
            self = super().__new__(cls)
            self.images, self.places = images, {}
            for n, data in enumerate(images):
                for at in range(0, len(data) - cls.KEY + 1, cls.STEP):
                    self.places.setdefault(data[at : at + cls.KEY], []).append((n, at))
            cls._built = self
        return cls._built

    def find(self, run):
        """(image, offset) of `run` (RUN bytes) in the images, or None."""
        for k in range(self.STEP):
            offsets = range(k, self.RUN - self.KEY + 1, self.STEP)
            at = min(offsets, key=lambda o: len(self.places.get(run[o : o + self.KEY], ())))
            for n, place in self.places.get(run[at : at + self.KEY], ()):
                start = place - at
                if start >= 0 and self.images[n][start : start + self.RUN] == run:
                    return n, start
        return None


@unittest.skipUnless(OSOS is not None and RSRC is not None,
                     "the 1.3 osos and rsrc images are not under inputs/")
@unittest.skipUnless(shutil.which("arm-none-eabi-gcc"), "ARM toolchain not found")
class PPRecipes(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.tmp = tempfile.TemporaryDirectory()
        cls.failed = []
        root = Path(cls.tmp.name)

        def build(job):
            mode, (profile, flags) = job
            extra = {"with": ["--emit-recipe"], "recipe-only": ["--emit-recipe", "--recipe-only"],
                     "without": ["--without-firmware"]}[mode]
            return subprocess.run([sys.executable, str(ROOT / "build.py"), profile, "--fw", "1.3",
                                   *flags, *extra, "--revision", "pp-recipe-test",
                                   "--out", str(root / mode)],
                                  cwd=ROOT, capture_output=True, text=True)

        jobs = [(mode, b) for mode in ("with", "recipe-only", "without") for b in BUILDS]
        # One build at a time per output name: .work/1.3/<name> is shared.
        for mode in ("with", "recipe-only", "without"):
            with ThreadPoolExecutor(os.cpu_count()) as pool:
                mine = [j for j in jobs if j[0] == mode]
                for job, result in zip(mine, pool.map(build, mine)):
                    if result.returncode:
                        cls.failed.append(f"{job}:\n{result.stdout}{result.stderr}")

    @classmethod
    def tearDownClass(cls):
        cls.tmp.cleanup()

    def folder(self, mode, profile, flags):
        name = profile + "".join("+" + f.lstrip("-") for f in flags)
        return Path(self.tmp.name) / mode / "1.3" / name

    def test_builds(self):
        self.assertFalse(self.failed, "\n".join(self.failed))

    def test_recipe_replays_the_build(self):
        for profile, flags in BUILDS:
            with self.subTest(profile=profile, flags=flags):
                built = self.folder("with", profile, flags)
                osos, rsrc = recipe.apply_pp(built, OSOS, RSRC)
                self.assertEqual(osos, (built / "osos.bin").read_bytes())
                want_rsrc = built / "rsrc.bin"
                self.assertEqual(rsrc, want_rsrc.read_bytes() if want_rsrc.exists() else RSRC)
                g = json.loads((built / "recipe.json").read_text())["goldens"]
                self.assertEqual(g["patched_osos_sha256"], hashlib.sha256(osos).hexdigest())
                self.assertEqual(g["patched_rsrc_sha256"], hashlib.sha256(rsrc).hexdigest())

    def test_recipe_needs_no_firmware(self):
        for profile, flags in BUILDS:
            with self.subTest(profile=profile, flags=flags):
                only = goldens.fingerprint(self.folder("recipe-only", profile, flags))
                without = goldens.fingerprint(self.folder("without", profile, flags))
                self.assertEqual(only, without)
                self.assertNotIn("osos.bin", without)

    def test_recipe_carries_no_stock_bytes(self):
        """No 64-byte run of a recipe file is in Apple's osos or rsrc (the
        rows the menu splice adds are copied from the user's osos). Each
        file once, however many builds carry it; the stock images through
        an index (StockIndex), not a scan of 12 MB per window."""
        stock = StockIndex((OSOS, RSRC))
        seen = set()
        for profile, flags in BUILDS:
            folder = self.folder("without", profile, flags)
            for path in sorted(folder.iterdir()):
                data = path.read_bytes()
                digest = hashlib.sha256(data).digest()
                if digest in seen:
                    continue
                seen.add(digest)
                with self.subTest(file=f"{folder.name}/{path.name}"):
                    for at in range(0, max(0, len(data) - 63), 16):
                        window = data[at : at + 64]
                        if len(set(window)) < 16:
                            continue
                        self.assertIsNone(stock.find(window), f"at {at:#x}")

    def test_stock_index_finds_stock_runs(self):
        """StockIndex finds a 64-byte run at any offset of either image."""
        stock = StockIndex((OSOS, RSRC))
        for n, image in enumerate((OSOS, RSRC)):
            for at in range(0, len(image) - 64, len(image) // 97 + 1):
                with self.subTest(image=n, at=at):
                    self.assertIsNotNone(stock.find(image[at : at + 64]))

    def test_sysinfo_names_the_build(self):
        """A sysinfo build carries its Bluewheel key, the version and the
        name's bitmask (build.PROFILE_BITS); only a --debug build carries a
        stamp (CFW Info's Hash line), which the recipe pins as
        goldens.bundle_stamp."""
        for profile, flags in BUILDS:
            built = self.folder("with", profile, flags)
            osos = (built / "osos.bin").read_bytes()
            stamp = json.loads((built / "recipe.json").read_text())["goldens"].get("bundle_stamp", "")
            # full names itself by its features (build.sysinfo_defines).
            features = (build.full_preset("1.3") if profile == "full"
                        else profile.split("+"))
            name = "+".join([*features, *(f.lstrip("-") for f in flags)])
            with self.subTest(profile=profile, flags=flags):
                self.assertNotIn(b"@@BUILD-HASH-16@", osos)
                self.assertEqual(stamp != "", "--debug" in flags)
                self.assertNotIn(b"BluewheelBuild", osos)
                self.assertNotIn(b"BluewheelVersion", osos)
                self.assertNotIn(b"BluewheelFeatures", osos)
                if "sysinfo" not in features:
                    self.assertNotIn(b"Bluewheel\0", osos)
                    continue
                value = f"pp-recipe-test+{build.profile_mask(name)}"
                for text in (b"Bluewheel\0", value.encode() + b"\0"):
                    self.assertIn(text, osos)
                # The name is a bitmask (build.PROFILE_BITS), not a string.
                self.assertNotIn(b"\0" + name.encode() + b"\0", osos)

    def test_stock_images_are_refused(self):
        built = self.folder("with", "core", [])
        with self.assertRaises(SystemExit):
            recipe.apply_pp(built, OSOS[:-1] + b"\1", RSRC)


if __name__ == "__main__":
    unittest.main()
