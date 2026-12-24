# SPDX-License-Identifier: GPL-3.0-or-later
"""The battery percent plugin's OSOS-free half (src/features/battery.h),
compiled for the host: the percent over the battery's voltage, how it may
move (a start, playing with the disk's sags, the charger, the cable out), and
the picture's shape. Needs only gcc."""

import subprocess
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent


class Battery(unittest.TestCase):
    def test_percent_and_picture(self):
        with tempfile.TemporaryDirectory() as directory:
            binary = Path(directory) / "test_battery"
            subprocess.run(["gcc", "-std=gnu11", "-Wall", "-Wextra", "-Werror", "-O1",
                            "-I", str(ROOT / "src/features"),
                            str(ROOT / "tests/host/test_battery.c"), "-o", str(binary)], check=True)
            run = subprocess.run([str(binary)], capture_output=True, text=True)
            self.assertEqual((run.returncode, run.stdout), (0, "ok\n"))


if __name__ == "__main__":
    unittest.main()
