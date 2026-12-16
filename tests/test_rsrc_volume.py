# SPDX-License-Identifier: GPL-3.0-or-later
"""Files in directories of the rsrc volume (toolkit/bundle.py add_rsrc_path):
what is written into a FAT16 volume made by mkfs.fat checks out with fsck.fat
and reads back with mtools (skips without them)."""

import shutil
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT))

from toolkit import bundle  # noqa: E402

FAT_TOOLS = all(shutil.which(tool) for tool in ("mkfs.fat", "fsck.fat", "mtype", "mdir"))


@unittest.skipUnless(FAT_TOOLS, "mkfs.fat, fsck.fat or mtools missing")
class Volume(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        self.path = Path(self.tmp.name) / "rsrc.fat"
        self.path.write_bytes(bytes(16 << 20))
        subprocess.run(["mkfs.fat", "-F", "16", "-s", "4", str(self.path)], check=True,
                       capture_output=True)
        self.volume = bytearray(self.path.read_bytes())

    def add(self, path, data):
        bundle.add_rsrc_path(self.volume, path, data, span=(0, len(self.volume)))

    def check(self, files):
        self.path.write_bytes(self.volume)
        fsck = subprocess.run(["fsck.fat", "-n", str(self.path)], capture_output=True, text=True)
        self.assertEqual(fsck.returncode, 0, fsck.stdout + fsck.stderr)
        for path, data in files.items():
            got = subprocess.run(["mtype", "-i", str(self.path), "::" + path],
                                 capture_output=True)
            self.assertEqual(got.returncode, 0, got.stderr)
            self.assertEqual(got.stdout, data, path)

    def test_files_in_directories(self):
        files = {"plugins/simpleiap.bwp": bytes(range(200)),
                 "plugins/sysinfo.bwp": b"\x5a" * 5000,  # three clusters
                 "plugins_of_another_kind/formats.bwp": b"off",
                 "plugins/empty.bwp": b""}
        for path, data in files.items():
            self.add(path, data)
        self.check(files)
        # The two directories' aliases differ, as do two files with one stem's head.
        listing = subprocess.run(["mdir", "-i", str(self.path), "::"], capture_output=True,
                                 text=True).stdout
        self.assertIn("PLUGIN~1", listing)
        self.assertIn("PLUGIN~2", listing)

    def test_replacing_frees_the_old_file(self):
        self.add("plugins/a.bwp", b"\x01" * 9000)
        self.check({"plugins/a.bwp": b"\x01" * 9000})
        free = self.free()
        self.add("plugins/a.bwp", b"\x02" * 100)
        self.check({"plugins/a.bwp": b"\x02" * 100})
        self.assertEqual(self.free(), free + 4 * 2048)  # five clusters, now one

    def free(self):
        volume = bundle._Fat16(self.volume, (0, len(self.volume)))
        return sum(volume.cluster for n in range(2, volume.clusters + 2) if volume.fat(n) == 0)

    def test_a_directory_grows(self):
        # 40 files of three entries each: more than a cluster of 64 entries.
        files = {f"plugins/plugin_number_{i:02}.bwp": bytes([i]) * (i + 1)
                 for i in range(40)}
        for path, data in files.items():
            self.add(path, data)
        self.check(files)


if __name__ == "__main__":
    unittest.main()
