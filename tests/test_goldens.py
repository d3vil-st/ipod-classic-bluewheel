# SPDX-License-Identifier: GPL-3.0-or-later
"""Committed goldens (toolkit/goldens.py): a build without the firmware
takes the goldens a build with it recorded, for exactly the same build, and
nothing otherwise. No toolchain or Apple inputs needed."""

import json
import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent))
from toolkit import goldens  # noqa: E402

GOLDENS = {"patched_osos_sha256": "a" * 64, "firmware_mse_sha256": "b" * 64,
           "bundle_stamp": "c" * 16}


def make(root, fw, name, version, goldens_filled, blob=b"payload", generator="bluewheel 1234"):
    d = Path(root) / fw / name
    d.mkdir(parents=True)
    g = dict(GOLDENS) if goldens_filled else {"patched_osos_sha256": "", "firmware_mse_sha256": ""}
    (d / "recipe.json").write_text(json.dumps({
        "firmware": fw, "profile": name, "bluewheel_version": version,
        "generator": generator, "goldens": g, "hooks": [1, 2]}))
    (d / "payload.bin").write_bytes(blob)
    return d / "recipe.json"


class Goldens(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        self.prev = goldens.PATH
        goldens.PATH = Path(self.tmp.name) / "goldens.json"
        self.addCleanup(setattr, goldens, "PATH", self.prev)
        with_fw = Path(self.tmp.name) / "with"
        make(with_fw, "2.0.4", "bt+sysinfo", "v1-2-gabc", True)
        self.assertEqual(goldens.collect(with_fw, "v1-2-gabc"), 1)

    def test_same_build_gets_the_goldens(self):
        # Another commit (docs) changes the generator line, not the build.
        r = make(Path(self.tmp.name) / "ci", "2.0.4", "bt+sysinfo", "v1-2-gabc", False,
                 generator="bluewheel 5678")
        self.assertIsNone(goldens.fill(r, "v1-2-gabc"))
        self.assertEqual(json.loads(r.read_text())["goldens"], GOLDENS)

    def test_different_bytes_get_none(self):
        r = make(Path(self.tmp.name) / "ci", "2.0.4", "bt+sysinfo", "v1-2-gabc", False,
                 blob=b"another compiler")
        self.assertIn("payload.bin", goldens.fill(r, "v1-2-gabc"))
        self.assertEqual(json.loads(r.read_text())["goldens"]["firmware_mse_sha256"], "")

    def test_other_version_gets_none(self):
        r = make(Path(self.tmp.name) / "ci", "2.0.4", "bt+sysinfo", "v1-3-gdef", False)
        self.assertIn("is for v1-2-gabc", goldens.fill(r, "v1-3-gdef"))

    def test_unknown_set_gets_none(self):
        r = make(Path(self.tmp.name) / "ci", "2.0.4", "clicker+sysinfo", "v1-2-gabc", False)
        self.assertIn("has no 2.0.4/clicker+sysinfo", goldens.fill(r, "v1-2-gabc"))

    def test_ipod_video_goldens_name_the_rsrc_image(self):
        """A 1.3 recipe's second golden is its rsrc image (recipe.emit_pp),
        recorded and filled like the Classic's bundle."""
        pp = {"patched_osos_sha256": "d" * 64, "patched_rsrc_sha256": "e" * 64}

        def make_pp(root, filled):
            d = Path(root) / "1.3" / "clicker"
            d.mkdir(parents=True)
            g = dict(pp) if filled else {k: "" for k in pp}
            (d / "recipe.json").write_text(json.dumps({
                "firmware": "1.3", "profile": "clicker", "bluewheel_version": "v1-2-gabc",
                "generator": "x", "goldens": g}))
            (d / "payload.bin").write_bytes(b"pp")
            return d / "recipe.json"

        both = Path(self.tmp.name) / "both"
        make(both, "2.0.4", "bt+sysinfo", "v1-2-gabc", True)
        make_pp(both, True)
        self.assertEqual(goldens.collect(both, "v1-2-gabc"), 2)
        recorded = json.loads(goldens.PATH.read_text())["recipes"]
        self.assertNotIn("firmware_mse_sha256", recorded["1.3/clicker"])
        self.assertNotIn("patched_rsrc_sha256", recorded["2.0.4/bt+sysinfo"])
        r = make_pp(Path(self.tmp.name) / "ci", False)
        self.assertIsNone(goldens.fill(r, "v1-2-gabc"))
        self.assertEqual(json.loads(r.read_text())["goldens"], pp)
        empty = Path(self.tmp.name) / "empty"
        make_pp(empty, False)
        with self.assertRaises(SystemExit):
            goldens.collect(empty, "v1-2-gabc")

    def test_verify_reproduced(self):
        """--verify-goldens: the same sets with the same bytes pass, with
        the goldens computed (firmware) or taken from the file (CI)."""
        again = Path(self.tmp.name) / "again"
        make(again, "2.0.4", "bt+sysinfo", "v1-2-gabc", True, generator="bluewheel 5678")
        self.assertEqual(goldens.verify(again, "v1-2-gabc", True), ([], 1))
        ci = Path(self.tmp.name) / "ci"
        r = make(ci, "2.0.4", "bt+sysinfo", "v1-2-gabc", False)
        self.assertIsNone(goldens.fill(r, "v1-2-gabc"))
        self.assertEqual(goldens.verify(ci, "v1-2-gabc", False), ([], 1))

    def test_verify_finds_every_difference(self):
        other = Path(self.tmp.name) / "other"
        make(other, "2.0.4", "bt+sysinfo", "v1-2-gabc", False, blob=b"another compiler")
        make(other, "2.0.4", "clicker+sysinfo", "v1-2-gabc", True)
        problems, count = goldens.verify(other, "v1-2-gabc", False)
        self.assertEqual(count, 2)
        self.assertTrue(any("bt+sysinfo: payload.bin differ" in p for p in problems), problems)
        self.assertTrue(any("bt+sysinfo: patched_osos_sha256 none" in p for p in problems),
                        problems)
        self.assertIn("2.0.4/clicker+sysinfo: built, not recorded", problems)
        missing = Path(self.tmp.name) / "missing"
        make(missing, "2.0.4", "core", "v1-2-gabc", True)
        problems, _ = goldens.verify(missing, "v1-2-gabc", True)
        self.assertIn("2.0.4/bt+sysinfo: recorded, not built", problems)
        problems, _ = goldens.verify(other, "v1-3-gdef", False)
        self.assertEqual(problems, ["goldens.json is for v1-2-gabc, this build is v1-3-gdef"])
        self.assertEqual(goldens.recorded_version(), "v1-2-gabc")
        # A firmware build with other goldens (another bundle) fails too.
        changed = Path(self.tmp.name) / "changed"
        r = make(changed, "2.0.4", "bt+sysinfo", "v1-2-gabc", True)
        data = json.loads(r.read_text())
        data["goldens"]["firmware_mse_sha256"] = "f" * 64
        r.write_text(json.dumps(data))
        problems, _ = goldens.verify(changed, "v1-2-gabc", True)
        self.assertEqual(problems, ["2.0.4/bt+sysinfo: firmware_mse_sha256 ffffffffffffffff, "
                                    "recorded bbbbbbbbbbbbbbbb"])


if __name__ == "__main__":
    unittest.main()
