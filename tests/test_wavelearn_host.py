# SPDX-License-Identifier: GPL-3.0-or-later
"""src/features/wavelearn.c (a track's waveform learnt from its playback), compiled for the host.

tests/host/test_wavelearn.c checks the levels (dB from sums of squares), the bars against the tools' formula for
tracks of several lengths, the record's header, the growing bar, a seek and a short track. Needs host gcc; no ARM
toolchain, no Apple inputs.
"""

import shutil
import subprocess
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
SOURCES = [ROOT / "src/features/wavelearn.c", ROOT / "tests/host/test_wavelearn.c"]
FLAGS = ["-std=gnu11", "-O2", "-g", "-Wall", "-Wextra", "-Werror", "-DCFW_HOST_TEST",
         f"-I{ROOT / 'src/features'}"]
SANITIZE = ["-fsanitize=address,undefined", "-fno-sanitize-recover=all"]


@unittest.skipUnless(shutil.which("gcc"), "host gcc missing")
class WavelearnHost(unittest.TestCase):
    def test_wavelearn(self):
        with tempfile.TemporaryDirectory() as tmp:
            binary = Path(tmp) / "test_wavelearn"
            command = ["gcc", *FLAGS, *map(str, SOURCES), "-o", str(binary), "-lm"]
            built = subprocess.run(command + SANITIZE, capture_output=True, text=True)
            if built.returncode:  # no sanitizer runtimes on this host
                built = subprocess.run(command, capture_output=True, text=True)
            self.assertEqual(built.returncode, 0, built.stderr)
            run = subprocess.run([str(binary)], capture_output=True, text=True)
            self.assertEqual(run.returncode, 0, run.stdout + run.stderr)


if __name__ == "__main__":
    unittest.main()
