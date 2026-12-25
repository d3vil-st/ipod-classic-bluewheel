# SPDX-License-Identifier: GPL-3.0-or-later
"""The framework's C on the host: our resources in OSOS's bank and the menu
rows changed there (src/core/bank.c, ui.c), the years album year keeps
(src/features/album_years.h) and the keys sysinfo adds (src/features/sysinfo.c).
Needs gcc."""

import shutil
import subprocess
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
HOST = ROOT / "tests/host"
# -O1 leaves out the osos.h calls a test has no stand-in for.
FLAGS = ["-std=gnu11", "-O1", "-g", "-Wall", "-Wextra", "-Werror",
         f"-I{HOST / 'fake'}", f"-I{ROOT / 'src/core'}"]


@unittest.skipUnless(shutil.which("gcc"), "needs gcc")
class Core(unittest.TestCase):
    def run_host(self, name):
        with tempfile.TemporaryDirectory() as tmp:
            binary = Path(tmp) / name
            for command in (["gcc", *FLAGS, str(HOST / f"{name}.c"), "-o", str(binary)], [str(binary)]):
                run = subprocess.run(command, capture_output=True, text=True)
                self.assertEqual(run.returncode, 0, run.stdout + run.stderr)

    def test_bank_and_rows(self):
        self.run_host("test_bank")

    def test_album_years(self):
        self.run_host("test_album_years")

    def test_sysinfo_keys(self):
        self.run_host("test_sysinfo")


if __name__ == "__main__":
    unittest.main()
