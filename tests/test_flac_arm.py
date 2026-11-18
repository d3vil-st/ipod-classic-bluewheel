# SPDX-License-Identifier: GPL-3.0-or-later
"""The iPod's FLAC decoder as ARM code: Rockbox's arm.S kernels (LPC filters,
Rice reader, stereo decorrelation) and the decoder's ARM paths, which the
host tests (test_flac_host.py, portable C) never run.

tests/host/flac_arm.c drives src/flac built with the payload's flags for the
ARM926 (toolkit/compile.py: driver Thumb, decoder ARM, flac_arm.S) and runs
in Unicorn's ARM926 model. Each stream must pass its own STREAMINFO MD5 check
(1..2 channels) and give the host C build's 16-bit output byte for byte. The
streams cover 16 and 24 bits, mono, every stereo mode (one decorrelation
kernel each), LPC orders up to 32 and a multichannel downmix.

Needs the ARM toolchain, host gcc, ffmpeg and the Python module unicorn
(pip install unicorn); skipped without them. No Apple inputs.
"""

import importlib.util
import shutil
import struct
import subprocess
import sys
import tempfile
import unittest
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT))
from toolkit import compile  # noqa: E402

try:
    import unicorn
    from unicorn import arm_const
except ImportError:
    unicorn = None

_spec = importlib.util.spec_from_file_location("test_flac_host", Path(__file__).with_name(
    "test_flac_host.py"))
flac_host = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(flac_host)

PREFIX = next((p for p in ("arm-none-eabi-", "arm-elf-eabi-") if shutil.which(p + "gcc")), None)
SOURCES = [ROOT / "tests/host/flac_arm.c", ROOT / "src/flac/flac.c",
           ROOT / "src/flac/flac_decoder.c", ROOT / "src/flac/flac_arm.S",
           ROOT / "tests/host/flac_md5.c"]
INCLUDES = [ROOT / "src/flac", ROOT / "src/flac/ffmpeg", ROOT / "tests/host"]
LINKER = """ENTRY(flac_arm_run)
SECTIONS {
    . = 0x10000;
    .text : { *(.text*) *(.rodata*) }
    .data : { *(.data*) }
    . = ALIGN(8);
    .bss (NOLOAD) : { *(.bss*) *(COMMON) }
}
"""
# The emulator's memory: code at 0x10000, then the stream, the output, the
# report, the stack; returning to DONE ends the run.
MEMORY = 64 << 20
DATA, PCM, REPORT, STACK, DONE = 0x0100000, 0x1000000, 0x3f00000, 0x3ff0000, 0x1000
STEPS = {1: "open", 2: "decode", 3: "samples", 4: "md5", 5: "decoder space"}


@unittest.skipUnless(PREFIX and shutil.which("gcc") and shutil.which("ffmpeg") and unicorn,
                     "ARM toolchain, host gcc, ffmpeg or unicorn missing")
class FlacArm(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.tmp = tempfile.TemporaryDirectory()
        cls.dir = Path(cls.tmp.name)
        script = cls.dir / "flac_arm.lds"
        script.write_text(LINKER)
        blob = compile.build(compile.find_toolchain(PREFIX), SOURCES, script, [], INCLUDES,
                             cls.dir / "arm", "flac_arm")
        cls.code, cls.entry = blob.code, blob.symbols["flac_arm_run"]
        # The reference: the host's portable C build of the same frame loop.
        cls.c_binary = cls.dir / "test_flac"
        subprocess.run(["gcc", *flac_host.FLAGS, *(f"-I{p}" for p in flac_host.INCLUDES),
                        *map(str, flac_host.SOURCES), "-o", str(cls.c_binary)], check=True)

    @classmethod
    def tearDownClass(cls):
        cls.tmp.cleanup()

    def run_arm(self, data):
        """(step, code, frames, samples, the 16-bit output) of the ARM build."""
        emu = unicorn.Uc(unicorn.UC_ARCH_ARM, unicorn.UC_MODE_ARM)
        emu.ctl_set_cpu_model(arm_const.UC_CPU_ARM_926)
        emu.mem_map(0, MEMORY)
        emu.mem_write(0x10000, self.code)
        emu.mem_write(DATA, data)
        for register, value in ((arm_const.UC_ARM_REG_R0, DATA),
                                (arm_const.UC_ARM_REG_R1, len(data)),
                                (arm_const.UC_ARM_REG_R2, PCM),
                                (arm_const.UC_ARM_REG_R3, REPORT),
                                (arm_const.UC_ARM_REG_SP, STACK),
                                (arm_const.UC_ARM_REG_LR, DONE)):
            emu.reg_write(register, value)
        emu.emu_start(self.entry, DONE, timeout=120 * 1000 * 1000)
        step, code, frames, samples = struct.unpack("<iiII", emu.mem_read(REPORT, 16))
        return step, code, frames, samples, bytes(emu.mem_read(PCM, 4 * samples))

    def check(self, path):
        step, code, frames, samples, pcm = self.run_arm(path.read_bytes())
        self.assertEqual(step, 0, f"{STEPS.get(step, step)} {code} after {frames} frames")
        reference = self.dir / f"{path.stem}.c.pcm"
        result = subprocess.run([self.c_binary, path, reference], capture_output=True,
                                text=True, timeout=60)
        self.assertEqual(result.returncode, 0, result.stdout)
        self.assertEqual(len(pcm), reference.stat().st_size)
        self.assertTrue(pcm == reference.read_bytes(), "the ARM build's output differs from C's")

    def encode(self, name, channels, bps, level, *options, rate=44100, seconds=1.0):
        path = self.dir / f"{name}.flac"
        fmt = ["-sample_fmt", "s16"] if bps == 16 else ["-sample_fmt", "s32",
                                                         "-bits_per_raw_sample", "24"]
        flac_host.ffmpeg("-f", "lavfi", "-i", flac_host.signal(channels, rate, seconds),
                         "-af", f"aformat=channel_layouts={flac_host.FlacHost.LAYOUTS[channels]}",
                         "-c:a", "flac", *fmt, "-compression_level", level, *options, path)
        return path

    def test_clip(self):
        self.check(flac_host.CLIP)

    def test_streams(self):
        cases = [("s16-l8", 2, 16, 8), ("s24-l8", 2, 24, 8), ("mono", 1, 16, 8),
                 ("s16-order32", 2, 16, 12), ("s24-order32", 2, 24, 12),
                 ("s16-order12", 2, 16, 8, "-max_prediction_order", "12"),
                 ("s16-fixed", 2, 16, 2), ("ch3", 3, 16, 5)]
        cases += [(f"s16-{mode}", 2, 16, 8, "-ch_mode", mode)
                  for mode in ("indep", "left_side", "right_side", "mid_side")]
        cases += [(f"s24-{mode}", 2, 24, 8, "-ch_mode", mode)
                  for mode in ("left_side", "mid_side")]
        with ThreadPoolExecutor() as pool:
            paths = list(pool.map(lambda case: self.encode(*case), cases))
        for case, path in zip(cases, paths):
            with self.subTest(case[0]):
                self.check(path)


if __name__ == "__main__":
    unittest.main()
