# SPDX-License-Identifier: GPL-3.0-or-later
"""The format badge's OSOS-free half (src/features/badge.h), compiled for the
host: a track's details in words, a letter for each of theirs, and every
format's badge inside its picture. Needs only gcc."""

import subprocess
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent


class Badge(unittest.TestCase):
    def test_words_and_picture(self):
        with tempfile.TemporaryDirectory() as directory:
            binary = Path(directory) / "test_badge"
            subprocess.run(["gcc", "-std=gnu11", "-Wall", "-Wextra", "-Werror", "-O1",
                            "-I", str(ROOT / "src/features"),
                            str(ROOT / "tests/host/test_badge.c"), "-o", str(binary)], check=True)
            run = subprocess.run([str(binary)], capture_output=True, text=True)
            self.assertEqual((run.returncode, run.stdout), (0, "ok\n"))


if __name__ == "__main__":
    unittest.main()
