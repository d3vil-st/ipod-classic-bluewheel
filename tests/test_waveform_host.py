# SPDX-License-Identifier: GPL-3.0-or-later
"""src/features/waveform.c (the waveform seek bar), its OSOS-free part compiled for the host.

tests/host/test_waveform.c checks NTWV parsing and its refusals, the bars mapped onto screen columns (as they are,
the highest when shrinking, the nearest when stretching, other half heights scaled to 12) and the cache's path key.
Needs host gcc; no ARM toolchain, no Apple inputs.
"""

import shutil
import subprocess
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
SOURCES = [ROOT / "src/features/waveform.c", ROOT / "tests/host/test_waveform.c"]
FLAGS = ["-std=gnu11", "-O2", "-g", "-Wall", "-Wextra", "-Werror", "-DCFW_HOST_TEST",
         f"-I{ROOT / 'src/features'}"]
SANITIZE = ["-fsanitize=address,undefined", "-fno-sanitize-recover=all"]


@unittest.skipUnless(shutil.which("gcc"), "host gcc missing")
class WaveformHost(unittest.TestCase):
    def test_waveform(self):
        with tempfile.TemporaryDirectory() as tmp:
            binary = Path(tmp) / "test_waveform"
            command = ["gcc", *FLAGS, *map(str, SOURCES), "-o", str(binary)]
            built = subprocess.run(command + SANITIZE, capture_output=True, text=True)
            if built.returncode:  # no sanitizer runtimes on this host
                built = subprocess.run(command, capture_output=True, text=True)
            self.assertEqual(built.returncode, 0, built.stderr)
            run = subprocess.run([str(binary)], capture_output=True, text=True)
            self.assertEqual(run.returncode, 0, run.stdout + run.stderr)


if __name__ == "__main__":
    unittest.main()
