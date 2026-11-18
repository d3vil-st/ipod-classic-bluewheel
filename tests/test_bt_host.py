# SPDX-License-Identifier: GPL-3.0-or-later
"""Bluetooth worker (src/bt/bt*.c) behaviour, compiled for the host against tests/host/fake.c.

Builds tests/host/test_bt.c with the host gcc and runs every scenario in its
own process (the worker keeps static state). Needs only gcc and pthreads: no
toolchain, no Apple inputs. Run one scenario by hand with
`<tmp>/test_bt NAME`; DUMP=1 prints the Debug page in debug_lines_fit.
"""

import os
import shutil
import subprocess
import tempfile
import unittest
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
HOST = ROOT / "tests" / "host"
SOURCES = [*(ROOT / "src/bt" / name for name in (
               "bt.c", "bt_menu.c", "bt_devices.c", "bt_power.c", "bt_debug.c")),
           HOST / "fake/bluetooth_bindings.c", HOST / "fake.c", HOST / "test_bt.c"]
INCLUDES = [HOST / "fake", HOST, ROOT / "src/bt", ROOT / "src/core"]
# The fakes truncate long strings into fixed buffers on purpose.
FLAGS = ["-std=gnu11", "-O1", "-g", "-pthread", "-Wall", "-Wextra", "-Werror",
         "-Wno-format-truncation"]


@unittest.skipUnless(shutil.which("gcc"), "host gcc not found")
class BtHost(unittest.TestCase):
    """Every scenario, against the worker as release / debug builds compile it."""
    DEFINES = []

    @classmethod
    def setUpClass(cls):
        cls.tmp = tempfile.TemporaryDirectory()
        cls.binary = Path(cls.tmp.name) / "test_bt"
        command = ["gcc", *FLAGS, *cls.DEFINES, *(f"-I{p}" for p in INCLUDES),
                   *map(str, SOURCES), "-o", str(cls.binary)]
        result = subprocess.run(command, capture_output=True, text=True)
        if result.returncode:
            raise AssertionError("host build failed:\n" + result.stderr)
        listing = subprocess.run([cls.binary, "--list"], capture_output=True, text=True,
                                 check=True)
        cls.names = listing.stdout.split()

    @classmethod
    def tearDownClass(cls):
        cls.tmp.cleanup()

    def test_scenarios(self):
        self.assertGreater(len(self.names), 0)

        def run(name):
            return subprocess.run([self.binary, name], capture_output=True, text=True,
                                  timeout=120, env=dict(os.environ))

        # One process per scenario, so they run side by side.
        with ThreadPoolExecutor(os.cpu_count()) as pool:
            results = list(pool.map(run, self.names))
        for name, result in zip(self.names, results):
            with self.subTest(name):
                self.assertEqual(result.returncode, 0, result.stderr)


class BtHostDebug(BtHost):
    """The same as build.py --debug compiles it: the Debug and Log pages."""
    DEFINES = ["-DCFW_DEBUG_UI=1"]


@unittest.skipUnless(shutil.which("gcc"), "host gcc not found")
class BtDemo(unittest.TestCase):
    """build.py --demo's pretend module (src/bt/bt_demo.c): the module's lines
    for the worker's commands, at their times."""

    def test_demo_module(self):
        with tempfile.TemporaryDirectory() as tmp:
            binary = Path(tmp) / "test_demo"
            command = ["gcc", *FLAGS, *(f"-I{p}" for p in INCLUDES),
                       str(HOST / "test_demo.c"), str(ROOT / "src/bt/bt_demo.c"), "-o", str(binary)]
            build = subprocess.run(command, capture_output=True, text=True)
            self.assertEqual(build.returncode, 0, build.stderr)
            result = subprocess.run([binary], capture_output=True, text=True, timeout=60)
            self.assertEqual(result.returncode, 0, result.stderr)

    def test_demo_flow(self):
        """The real worker against it, as the Classic builds both: on, search,
        connect, a failed connect, the Device page by a hold, forget, off."""
        sources = [s for s in SOURCES if s.name not in ("fake.c", "test_bt.c")]
        for defines in ([], ["-DCFW_DEBUG_UI=1"]):
            with self.subTest(defines=defines), tempfile.TemporaryDirectory() as tmp:
                binary = Path(tmp) / "demo_flow"
                command = ["gcc", *FLAGS, *defines, "-DFAKE_DEMO_UART",
                           *(f"-I{p}" for p in INCLUDES), *map(str, sources),
                           str(HOST / "fake.c"), str(ROOT / "src/bt/bt_demo.c"),
                           str(HOST / "test_demo_flow.c"), "-o", str(binary)]
                build = subprocess.run(command, capture_output=True, text=True)
                self.assertEqual(build.returncode, 0, build.stderr)
                result = subprocess.run([binary], capture_output=True, text=True, timeout=120)
                self.assertEqual(result.returncode, 0, result.stderr)


if __name__ == "__main__":
    unittest.main()
