# SPDX-License-Identifier: GPL-3.0-or-later
"""sysinfo on 1.3, run: the end of OSOS 1.3's SysInfoExtended builder
(0x175c74, firmware/1.3/sites.h) in an ARM emulator, on the stock osos and
on a sysinfo build of it.

From the builder's last three close_dict calls (0x177420) to the writer's
end (0x1487c4), with an empty writer: the stock image closes the dicts and
the plist; the build's adds one key, Bluewheel (the version, the build's name
as a bitmask and a development build's commit, joined by "+"), at depth 1
before the top dict closes, exactly as the Classic's does
(src/features/sysinfo.c). Apple's code does the formatting (add_string
0x148550, snprintf, the writer), so this is the text the iPod serves in its
VPD pages.

Needs unicorn (pip install unicorn), the ARM toolchain and the 1.3 osos
under inputs/; skips without.
"""

import hashlib
import json
import re
import shutil
import struct
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT))
import build  # noqa: E402
DESCRIPTOR = json.loads((ROOT / "firmware" / "1.3" / "firmware.json").read_text())

try:
    import unicorn
    from unicorn import arm_const
except ImportError:
    unicorn = None


def _find(pin):
    for directory in sorted((ROOT / "inputs").glob("*")):
        for path in sorted(directory.iterdir()) if directory.is_dir() else []:
            if path.is_file() and path.stat().st_size == pin["bytes"]:
                data = path.read_bytes()
                if hashlib.sha256(data).hexdigest() == pin["sha256"]:
                    return data
    return None


OSOS = _find(DESCRIPTOR["osos"])

TAIL, STOP = 0x177420, 0x10400000  # the builder's last closes; a return address of ours
ADD_STRING, CLOSE_DICT, END = 0x148550, 0x148640, 0x1487c4


def plist_tail(osos):
    """What the builder's tail writes (text) and the writer calls it makes."""
    mu = unicorn.Uc(unicorn.UC_ARCH_ARM, unicorn.UC_MODE_ARM)
    mu.mem_map(0, 0x800000)
    mu.mem_write(0, bytes(osos))
    mu.mem_map(0x10000000, 0x1000000)  # SDRAM: the writer, its buffer, the stack
    writer, buf, indent, stack = 0x10100000, 0x10200000, 0x10300000, 0x10f00000
    mu.mem_write(indent, b"\t\0")
    mu.mem_write(0x10821648, struct.pack("<I", indent))  # the indent strings' table
    # The writer as 0x148864 sets it up: vtable, buffer, capacity, used, overflow.
    mu.mem_write(writer, struct.pack("<5I", 0x668838, buf, 0x4000, 0, 0))
    mu.reg_write(arm_const.UC_ARM_REG_R4, writer - 0xc)
    mu.reg_write(arm_const.UC_ARM_REG_SP, stack)
    mu.mem_write(stack + 0x6c + 8 * 4, struct.pack("<I", STOP))  # the epilogue's pc
    calls = []

    def cstr(address):
        data = bytes(mu.mem_read(address, 96))
        return data[: data.index(0)].decode()

    def hook(uc, address, size, _):
        r = [uc.reg_read(getattr(arm_const, f"UC_ARM_REG_R{i}")) for i in range(4)]
        if address == ADD_STRING:
            calls.append(("add_string", cstr(r[1]), cstr(r[2]), r[3]))
        elif address == CLOSE_DICT:
            calls.append(("close_dict", r[1]))
        elif address == END:
            calls.append(("end",))

    mu.hook_add(unicorn.UC_HOOK_CODE, hook)
    mu.emu_start(TAIL, STOP, count=200000)
    used, overflow = struct.unpack("<II", mu.mem_read(writer + 0xc, 8))
    assert overflow == 0
    return bytes(mu.mem_read(buf, used)).decode(), calls


@unittest.skipUnless(unicorn, "unicorn is not installed")
@unittest.skipUnless(OSOS is not None, "the 1.3 osos is not under inputs/")
@unittest.skipUnless(shutil.which("arm-none-eabi-gcc"), "ARM toolchain not found")
class SysInfo13(unittest.TestCase):
    def test_stock_tail(self):
        text, calls = plist_tail(OSOS)
        self.assertEqual(text, "\t\t</dict>\n\t</dict>\n</dict>\n</plist>")
        self.assertEqual(calls, [("close_dict", 2), ("close_dict", 1), ("close_dict", 0), ("end",)])

    def test_sysinfo_key(self):
        with tempfile.TemporaryDirectory() as tmp:
            for profile, revision, value in (
                    ("sysinfo", "v9.9.9", "v9.9.9+256"),
                    ("clicker+sysinfo", "v9.9.9", "v9.9.9+272"),
                    ("clicker+sysinfo", "v9.9.9+dev-abcdef0-dirty",
                     "v9.9.9+272+dev-abcdef0-dirty")):
                out = Path(tmp) / revision
                run = subprocess.run([sys.executable, str(ROOT / "build.py"), profile, "--fw", "1.3",
                                      "--emit-recipe", "--revision", revision,
                                      "--out", str(out)], cwd=ROOT, capture_output=True, text=True)
                self.assertEqual(run.returncode, 0, run.stdout + run.stderr)
                built = out / "1.3" / profile
                recipe = json.loads((built / "recipe.json").read_text())
                text, calls = plist_tail((built / "osos.bin").read_bytes())
                with self.subTest(profile=profile, revision=revision):
                    self.assertEqual(recipe["bluewheel_version"], revision)
                    self.assertEqual(recipe["goldens"].get("bundle_stamp", ""), "")
                    self.assertEqual(calls, [
                        ("close_dict", 2), ("close_dict", 1),
                        ("add_string", "Bluewheel", value, 1),
                        ("close_dict", 0), ("end",)])
                    key = f"\t<key>Bluewheel</key>\n\t<string>{value}</string>\n"
                    self.assertEqual(text, "\t\t</dict>\n\t</dict>\n" + key + "</dict>\n</plist>")
                    # What the key adds to the plist (it stays under 0x3c10):
                    # 41 bytes plus the value (the three keys before took 161
                    # plus the version and the mask's digits).
                    self.assertEqual(len(key), 41 + len(value))
                    # As installers read the key (wheelhouse's ParseSysInfo, flash.py).
                    found = re.search(r"<key>Bluewheel</key>\s*<string>([^<]+)<", text)
                    version, mask, *dev = found.group(1).split("+")
                    self.assertEqual(build.profile_name(int(mask)), profile)
                    self.assertEqual("+".join([version, *dev]), revision)

if __name__ == "__main__":
    unittest.main()
