# SPDX-License-Identifier: GPL-3.0-or-later
"""FLAC, Opus and Vorbis in SysInfoExtended's AudioCodecs (src/formats/codecs.c),
run: OSOS's own code that writes the dictionary, in an ARM emulator, on the
stock osos.bin and with the formats feature's hook in it.

OSOS makes the device info (its block of 0x3500 bytes and the writer) and
writes AudioCodecs, so the text is what the iPod serves in its VPD pages. The
C++ library's new[] and delete[] are the test's, which also sees to it that
nothing is written to a block that was freed.

Needs unicorn (pip install unicorn), the ARM toolchain and the stock firmware
under inputs/; skips without.
"""

import json
import os
import plistlib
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
sys.path.insert(0, str(ROOT / "tests"))
import build  # noqa: E402
from test_resources import _find_osos  # noqa: E402
from toolkit import compile, image  # noqa: E402

try:
    import unicorn
    from unicorn import arm_const as reg
except ImportError:
    unicorn = None

RAM, IRAM, HEAP, STACK, STOP = 0x08000000, 0x22000000, 0x30000000, 0x31000000, 0x32000000
ROOM = 15360  # codecs.c PLIST_ROOM
COMMON = {"Mono": True, "Stereo": True, "Multichannel": False, "MaximumSampleRate": 48000}
OURS = {"FLAC": {**COMMON, "MaximumBitDepth": 24, "MaximumBitDepthUntruncated": 16},
        "Opus": COMMON, "Vorbis": COMMON}


def defines(fw):
    text = "".join((ROOT / "firmware" / fw / name).read_text() for name in ("bindings.h", "sites.h"))
    return {k: int(v, 16) for k, v in re.findall(r"#define (OSOS_\w+)\s+(0x[0-9a-f]+)u?", text)}


class Machine:
    def __init__(self, fw, elf=None):
        self.names, lo = defines(fw), json.loads(
            (ROOT / "firmware" / fw / "firmware.json").read_text())["load_offset"]
        osos = _find_osos(fw)
        self.uc = uc = unicorn.Uc(unicorn.UC_ARCH_ARM, unicorn.UC_MODE_ARM)
        uc.mem_map(RAM, 0x2000000)
        uc.mem_write(RAM, osos[lo:])
        for base in (IRAM, HEAP, STACK, STOP):
            uc.mem_map(base, 0x100000)
        uc.mem_write(IRAM, osos[0x800:lo])
        self.close = self.names["OSOS_SYSINFO_CODECS_CLOSE_CALL"]
        # The device info's constructor: "mov r1, #0x3500" is its third instruction.
        size = struct.pack("<I", 0xE3A01C35)
        at = osos.index(size, self.close - RAM + lo)
        self.constructor = at - lo + RAM - 8
        if elf:
            data = elf.read_bytes()
            for name, (offset, bytes_, kind) in compile._elf_sections(data).items():
                address = self.section_address(data, name)
                if address and kind == 1 and not name.startswith((".comment", ".ARM")):
                    uc.mem_write(address, data[offset:offset + bytes_])
            hook = compile.symbols(None, elf)["cfw_formats_codecs_close"]
            uc.mem_write(self.close, struct.pack("<I", image.arm_bl(self.close, hook)))
        self.next, self.live, self.fail_new, self.stray = HEAP + 0x1000, {}, False, []
        uc.hook_add(unicorn.UC_HOOK_CODE, self.new, begin=self.names["OSOS_BLOCK_NEW"],
                    end=self.names["OSOS_BLOCK_NEW"])
        uc.hook_add(unicorn.UC_HOOK_CODE, self.delete, begin=self.names["OSOS_BLOCK_DELETE"],
                    end=self.names["OSOS_BLOCK_DELETE"])
        uc.hook_add(unicorn.UC_HOOK_MEM_WRITE, self.write, begin=HEAP + 0x1000, end=HEAP + 0xFFFFF)
        self.info = HEAP + 0x100
        self.run(self.constructor, r0=self.info)

    @staticmethod
    def section_address(data, wanted):
        shoff, = struct.unpack_from("<I", data, 0x20)
        size, count, names = struct.unpack_from("<HHH", data, 0x2E)
        heads = [struct.unpack_from("<10I", data, shoff + i * size) for i in range(count)]
        for head in heads:
            start = heads[names][4] + head[0]
            if data[start:data.index(b"\0", start)].decode() == wanted:
                return head[3]

    def new(self, uc, *_):
        size, block = uc.reg_read(reg.UC_ARM_REG_R0), 0
        if not self.fail_new:
            block, self.next = self.next, self.next + (size + 0xFF & ~0xFF)
            self.live[block] = size
        uc.reg_write(reg.UC_ARM_REG_R0, block)
        uc.reg_write(reg.UC_ARM_REG_PC, uc.reg_read(reg.UC_ARM_REG_LR))

    def delete(self, uc, *_):
        del self.live[uc.reg_read(reg.UC_ARM_REG_R0)]  # not one of its blocks: KeyError
        uc.reg_write(reg.UC_ARM_REG_PC, uc.reg_read(reg.UC_ARM_REG_LR))

    def write(self, uc, access, address, size, value, _):
        if not any(b <= address and address + size <= b + n for b, n in self.live.items()):
            self.stray.append(address)

    def run(self, start, stop=STOP, **registers):
        for name, value in registers.items():
            self.uc.reg_write(getattr(reg, f"UC_ARM_REG_{name.upper()}"), value)
        self.uc.reg_write(reg.UC_ARM_REG_SP, STACK + 0x80000)
        self.uc.reg_write(reg.UC_ARM_REG_LR, STOP)
        self.uc.emu_start(start, stop, count=5000000)
        assert self.uc.reg_read(reg.UC_ARM_REG_PC) == stop

    @property
    def writer(self):
        """(text's address, size, used, missing)"""
        return struct.unpack("<4I", self.uc.mem_read(self.info + 0x10, 16))

    def fill(self, used):
        """As if `used` bytes were written before AudioCodecs."""
        self.uc.mem_write(self.writer[0], b" " * used + b"\0")
        self.uc.mem_write(self.info + 0x18, struct.pack("<I", used))

    def codecs(self):
        start = self.close - 0x340  # "ldr r7, =48000"
        word, = struct.unpack("<I", self.uc.mem_read(start, 4))
        assert word & 0xFFFFF000 == 0xE59F7000, hex(word)
        self.run(start, self.close + 4, r0=1, r4=self.info)
        text, _, used, _ = self.writer
        data = bytes(self.uc.mem_read(text, used + 1))
        assert data[-1] == 0 and 0 not in data[:-1]
        return data[:-1].decode()


def parsed(text):
    return plistlib.loads(f'<plist version="1.0"><dict>{text}</dict></plist>'.encode())["AudioCodecs"]


@unittest.skipUnless(unicorn, "unicorn is not installed")
@unittest.skipUnless(shutil.which("arm-none-eabi-gcc"), "ARM toolchain not found")
class Codecs(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.firmwares = [fw for fw in build.CLASSIC if _find_osos(fw)]
        if not cls.firmwares:
            raise unittest.SkipTest("no stock firmware in inputs/")
        cls.tmp = tempfile.TemporaryDirectory()
        cls.addClassCleanup(cls.tmp.cleanup)
        cls.elf = {}
        for fw in cls.firmwares:
            work = Path(cls.tmp.name) / "work"
            run = subprocess.run(
                [sys.executable, str(ROOT / "build.py"), "formats", "--fw", fw, "--emit-recipe",
                 "--without-firmware", "--revision", "test", "--out", str(Path(cls.tmp.name) / "out")],
                env={**os.environ, "BLUEWHEEL_WORK": str(work), "BLUEWHEEL_CLEAN_WORK": "0"},
                capture_output=True, text=True)
            assert run.returncode == 0, run.stdout + run.stderr
            cls.elf[fw] = work / fw / "formats/payload/payload.elf"

    def each(self):
        for fw in self.firmwares:
            with self.subTest(fw=fw):
                stock = Machine(fw)
                yield stock, stock.codecs(), Machine(fw, self.elf[fw])

    def test_ours_follow_apples(self):
        for stock, before, ipod in self.each():
            after = ipod.codecs()
            self.assertEqual(parsed(after), {**parsed(before), **OURS})
            self.assertNotIn("FLAC", before)
            # Apple's text is as it was: ours goes in before the last close.
            tail = before[before.rindex("</dict>"):]
            self.assertTrue(after.startswith(before[:-len(tail)]) and after.endswith(tail))
            self.assertLess(len(after) - len(before), 700)

    def test_the_block_grows_once(self):
        for stock, before, ipod in self.each():
            old = ipod.writer[0]
            ipod.fill(12000)  # more than an iPod has there; Apple's block would overflow later
            self.assertEqual(parsed(ipod.codecs()), {**parsed(before), **OURS})
            text, size, used, missing = ipod.writer
            self.assertEqual((size, missing), (ROOM, 0))
            self.assertEqual(ipod.live, {text: ROOM})  # the first block is freed, the new one is not
            self.assertNotEqual(text, old)
            self.assertEqual(struct.unpack("<3I", ipod.uc.mem_read(ipod.info, 12))[1:], (text, ROOM))
            ipod.fill(0)  # the next query writes it again, into the same block
            ipod.codecs()
            self.assertEqual(ipod.writer[:2], (text, ROOM))
            self.assertEqual(ipod.stray, [])

    def test_no_memory_changes_nothing(self):
        for stock, before, ipod in self.each():
            ipod.fail_new = True
            self.assertEqual(ipod.codecs(), before)
            self.assertEqual((ipod.writer[1], ipod.stray), (0x3500, []))


if __name__ == "__main__":
    unittest.main()
