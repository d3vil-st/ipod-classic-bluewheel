# SPDX-License-Identifier: GPL-3.0-or-later
"""firmware/<fw>/stock.json, what a recipe build knows of the stock firmware
without it (toolkit/stock.py, build.py --without-firmware):

- each Classic firmware has one, for the osos.bin firmware.json pins;
- a question it has no answer for fails, naming --describe-stock, rather
  than reading as zero;
- with the Apple inputs under inputs/ (prepare.py): it is current, i.e.
  describing the firmware again gives the same file. Skips without them
  (build.py --describe-stock also checks that replaying it generates the
  same menus as the firmware).
"""

import json
import sys
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT))

import build  # noqa: E402
from toolkit import menus, stock  # noqa: E402


def _descriptor(fw):
    return json.loads((ROOT / "firmware" / fw / "firmware.json").read_text())


def _inputs():
    return sorted(p for p in (ROOT / "inputs").glob("*") if p.is_dir())


class Stock(unittest.TestCase):
    def test_every_classic_firmware_is_described(self):
        for fw in build.CLASSIC:
            with self.subTest(fw=fw):
                known = stock.Stock(ROOT, fw, _descriptor(fw))
                self.assertTrue(known.data["resources"])
                self.assertTrue(known.data["strings"])
                if fw == build.ADDONS["lba48"]:
                    self.assertIn("bodies", known.lba48())

    def test_unknown_questions_fail(self):
        fw = build.CLASSIC[0]
        bank = stock.Stock(ROOT, fw, _descriptor(fw)).bank()
        with self.assertRaisesRegex(SystemExit, "--describe-stock"):
            bank.get("View", 0x7FFFFFFF)
        with self.assertRaisesRegex(SystemExit, "--describe-stock"):
            ("View", 0x7FFFFFFF) in bank.index  # noqa: B015
        # A byte of a known resource the generator never read.
        key, entry = next((k, e) for k, e in bank.resources.items()
                          if len(bank.known[k][1]) < e[1])
        unread = next(i for i in range(entry[1]) if entry[0] + i not in bank.known[key][1])
        blob = bank.get(*key)
        with self.assertRaisesRegex(SystemExit, "--describe-stock"):
            blob.word(unread - unread % 4)

    def test_strings_answer_any_text(self):
        """A text Apple has maps to its Str ID; any other text, such as a
        build's revision, is simply absent."""
        fw = build.CLASSIC[0]
        strings = stock.Stock(ROOT, fw, _descriptor(fw)).bank().strings()
        self.assertNotIn("no such text in any iPod firmware 7f3c", strings)

    def test_describing_again_changes_nothing(self):
        ran = 0
        for fw in build.CLASSIC:
            descriptor = _descriptor(fw)
            try:
                osos = build.find_input(_inputs(), descriptor["osos"], "osos")
            except SystemExit:
                continue
            real = menus.Bank(osos, descriptor["resource_bank"]["offset"],
                              descriptor["resource_bank"]["header"])
            recording = stock.RecordingBank(real)
            with tempfile.TemporaryDirectory() as tmp:
                for i, config in enumerate(build.menu_configs(fw, descriptor)):
                    out = Path(tmp) / str(i)
                    out.mkdir()
                    menus.generate(bank=recording, out=out, **config)
            committed = json.loads(stock.path(ROOT, fw).read_text())
            with self.subTest(fw=fw):
                self.assertEqual(json.loads(json.dumps(recording.describe())),
                                 {k: committed[k] for k in ("resources", "absent", "strings")},
                                 f"firmware/{fw}/stock.json is stale: "
                                 f"python3 build.py --describe-stock --fw {fw}")
            ran += 1
        if not ran:
            self.skipTest("Apple inputs not under inputs/ (see prepare.py)")


if __name__ == "__main__":
    unittest.main()
