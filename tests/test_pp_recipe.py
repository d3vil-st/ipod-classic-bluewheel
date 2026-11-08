# SPDX-License-Identifier: GPL-3.0-only
"""The iPod Video's recipes (build.py --fw 1.3 --emit-recipe, toolkit/recipe.py
emit_pp): replayed on Apple's osos and rsrc images, a recipe gives exactly
the osos.bin and rsrc.bin build.py writes, and a build without the firmware
writes the same recipe.

Builds the 1.3 feature sets (build.feature_sets("1.3"): core, bt, clicker,
sysinfo and their combinations), bt --demo, and the --debug builds (core
--debug, bt --debug) three ways: with the firmware (osos.bin, rsrc.bin and
the recipe), --recipe-only, and --without-firmware. Then:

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

BUILDS = ([(build.feature_set_name(s), []) for s in build.feature_sets("1.3")]
          + [("bt", ["--demo"]), ("core", ["--debug"]), ("bt", ["--debug"])])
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
            with ThreadPoolExecutor(len(BUILDS)) as pool:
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
        rows the menu splice adds are copied from the user's osos)."""
        for profile, flags in BUILDS:
            folder = self.folder("without", profile, flags)
            for path in sorted(folder.iterdir()):
                data = path.read_bytes()
                with self.subTest(file=f"{folder.name}/{path.name}"):
                    for at in range(0, max(0, len(data) - 63), 16):
                        window = data[at : at + 64]
                        if len(set(window)) < 16:
                            continue
                        self.assertNotIn(window, OSOS, f"at {at:#x}")
                        self.assertNotIn(window, RSRC, f"at {at:#x}")

    def test_sysinfo_names_the_build(self):
        """A sysinfo build carries its Bluewheel key, the version and the
        name's bitmask (build.PROFILE_BITS); only a --debug build carries a
        stamp (CFW Info's Hash line), which the recipe pins as
        goldens.bundle_stamp."""
        for profile, flags in BUILDS:
            built = self.folder("with", profile, flags)
            osos = (built / "osos.bin").read_bytes()
            stamp = json.loads((built / "recipe.json").read_text())["goldens"].get("bundle_stamp", "")
            name = profile + "".join("+" + f.lstrip("-") for f in flags)
            with self.subTest(profile=profile, flags=flags):
                self.assertNotIn(b"@@BUILD-HASH-16@", osos)
                self.assertEqual(stamp != "", "--debug" in flags)
                self.assertNotIn(b"BluewheelBuild", osos)
                self.assertNotIn(b"BluewheelVersion", osos)
                self.assertNotIn(b"BluewheelFeatures", osos)
                if "sysinfo" not in profile.split("+"):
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
