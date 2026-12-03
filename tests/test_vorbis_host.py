# SPDX-License-Identifier: GPL-3.0-or-later
"""The Vorbis side of the additional formats on the host: the setup reader (src/formats/vorbis_setup.c), the DSP
program's packet decoder and the Ogg source's Vorbis path.

tests/host/test_vorbis_table.c writes the setup table the firmware makes and the stream's packets. The decoder's
model (toolkit/sm1/programs/vorbis/decoder.py) decodes every packet from that table; tests/host/test_vorbis_render.c
carries out what it made - each packet's residues and operation list - with a float model of the program's renderer
(vorbis_model.h) and compares the sound with ffmpeg's decode of the file, also from a packet that follows no other
(a seek: the lead-in, then the stream's samples in place). The compiled decoder, in the simulator, must make what
its model makes. tests/host/test_opus_source.c (TEST_VORBIS) checks the source's packets, their times and seeks.
Needs host gcc and an ffmpeg with libvorbis; no ARM toolchain, no Apple inputs.
"""

import shutil
import struct
import subprocess
import tempfile
import unittest
from pathlib import Path

from toolkit.sm1.asm import State
from toolkit.sm1.programs.opus import rangedec
from toolkit.sm1.programs.vorbis import decoder, joined, renderer

ROOT = Path(__file__).resolve().parent.parent
INCLUDES = [ROOT / "src/formats", ROOT / "tests/host"]
FLAGS = ["-std=gnu11", "-O2", "-g", "-Wall", "-Wextra", "-Werror"]
SETUP = ROOT / "src/formats/vorbis_setup.c"
# Tones and low noise with a click every 0.4 s: the encoder switches to short blocks around the clicks.
SIGNAL = ("aevalsrc=0.4*sin(2*PI*440*t)+0.2*sin(2*PI*1250*t)+0.01*(random(0)-0.5)+0.6*lt(mod(t\\,0.4)\\,0.001)|"
          "0.3*sin(2*PI*660*t+1)+0.2*sin(2*PI*97*t)+0.01*(random(1)-0.5)+0.5*lt(mod(t+0.13\\,0.4)\\,0.001):s={rate}:d={seconds}")


def has_libvorbis():
    if not shutil.which("ffmpeg"):
        return False
    out = subprocess.run(["ffmpeg", "-hide_banner", "-encoders"], capture_output=True, text=True).stdout
    return "libvorbis" in out


def ogg_packets(path):
    """The packets of an Ogg file's one stream, by its lacing values."""
    data = Path(path).read_bytes()
    at, packets, current = 0, [], b""
    while at + 27 <= len(data):
        segments = data[at + 26]
        lacing = data[at + 27:at + 27 + segments]
        at += 27 + segments
        for size in lacing:
            current += data[at:at + size]
            at += size
            if size < 255:
                packets.append(current)
                current = b""
    return packets


@unittest.skipUnless(shutil.which("gcc") and has_libvorbis(), "host gcc or an ffmpeg with libvorbis missing")
class VorbisHost(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.tmp = tempfile.TemporaryDirectory()
        cls.dir = Path(cls.tmp.name)
        include = [f"-I{p}" for p in INCLUDES]
        builds = {
            "table": [SETUP, ROOT / "tests/host/test_vorbis_table.c"],
            "render": [ROOT / "tests/host/test_vorbis_render.c"],
            "source": [ROOT / "src/formats/source_ogg.c", ROOT / "tests/host/test_opus_source.c", SETUP],
        }
        for name, sources in builds.items():
            defines = ["-DCFW_HOST_TEST", "-DTEST_VORBIS", "-Wno-unused-function"] if name == "source" else []
            command = ["gcc", *FLAGS, *defines, *include, *map(str, sources), "-lm", "-o", str(cls.dir / name)]
            result = subprocess.run(command, capture_output=True, text=True)
            if result.returncode:
                raise AssertionError("host build failed:\n" + result.stderr)

    @classmethod
    def tearDownClass(cls):
        cls.tmp.cleanup()

    def clip(self, name, seconds, rate=44100, quality="5", mono=False):
        ogg, pcm = self.dir / f"{name}.ogg", self.dir / f"{name}.pcm"
        subprocess.run(["ffmpeg", "-hide_banner", "-loglevel", "error", "-y", "-f", "lavfi", "-i",
                        SIGNAL.format(seconds=seconds, rate=rate), *(("-ac", "1") if mono else ()),
                        "-c:a", "libvorbis", "-q:a", quality, str(ogg)], check=True)
        # (a mono stream comes out on both channels)
        subprocess.run(["ffmpeg", "-hide_banner", "-loglevel", "error", "-y", "-i", str(ogg),
                        *(("-af", "pan=stereo|c0=c0|c1=c0") if mono else ()), "-f", "s16le", "-c:a", "pcm_s16le",
                        str(pcm)], check=True)
        return ogg, pcm

    def front_end(self, ogg):
        """(the setup table, [packet bytes]) of a stream: test_vorbis_table.c's file."""
        dump = ogg.with_suffix(".dump")
        result = subprocess.run([str(self.dir / "table"), str(ogg), str(dump)], capture_output=True, text=True)
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        words = dump.read_bytes()
        at = 0

        def take(n):
            nonlocal at
            at += 4 * n
            return list(struct.unpack_from(f"<{n}I", words, at - 4 * n))
        table = take(take(1)[0])
        packets = []
        while at < len(words):
            size = take(1)[0]
            packets.append(words[at:at + size])
            at += (size + 3) & ~3
        return table, packets

    def render(self, ogg, pcm, seek=None):
        """The model's decode of every packet (from `seek` on as from a seek too), rendered and compared with
        ffmpeg's: test_vorbis_render.c's report, and the blocks' sizes seen."""
        table, packets = self.front_end(ogg)
        self.assertLessEqual(len(table), joined.TABLE_WORDS)
        joined.model_table(table)
        out, sizes = [], set()
        for k, data in enumerate(packets):
            if k == seek:
                decoder.prev_n = 0                          # (what the firmware writes for a seek: no block before)
            first = decoder.prev_n == 0
            pairs, made = joined.model_packet(data)
            count = decoder.prev_n
            sizes.add(count)
            residues = joined.model_residue(0, 1024) + joined.model_residue(1, 1024)
            out.append(struct.pack(f"<4I{len(made)}I2048I", int(first), count, pairs, len(made), *made, *residues))
        model = ogg.with_suffix(".model")
        model.write_bytes(b"".join(out))
        result = subprocess.run([str(self.dir / "render"), str(model), str(pcm)], capture_output=True, text=True)
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assertIn("ok", result.stdout)
        return result.stdout, sizes

    def test_decoder_against_ffmpeg(self):
        """The firmware's setup table and the DSP decoder's model on it, every packet: ffmpeg's sound."""
        for name, options in (("d5", {}), ("d9", dict(quality="9")), ("d0", dict(quality="0")),
                              ("dmono", dict(mono=True)), ("d48", dict(rate=48000, quality="3"))):
            with self.subTest(name):
                ogg, pcm = self.clip(name, 3, **options)
                out, sizes = self.render(ogg, pcm)
                self.assertEqual(sizes, {128, 1024}, out)     # (the clicks made short blocks)

    def test_seek(self):
        ogg, pcm = self.clip("seek", 3)
        for packet in (7, 60):
            out, _ = self.render(ogg, pcm, seek=packet)
            self.assertIn("2 lead-ins", out)

    def test_dsp_decoder_program(self):
        """The compiled decoder in the simulator: a stream's first blocks as its model decodes them."""
        ogg, _ = self.clip("dsim", 1)
        table, packets = self.front_end(ogg)
        program, compiler = joined.compiled()
        program.label("$stop")
        program.stop()
        machine = State()
        machine.y.update(compiler.image()[0])
        machine.y.update({rangedec.Y_RSEED + i: v for i, v in enumerate(rangedec.RSEED)})
        machine.y.update({joined.TABLE + i: w for i, w in enumerate(table)})
        for address in range(0x2000):
            machine.x[address] = 0
        at = joined.cells(compiler)
        joined.model_table(table)
        for k, data in enumerate(packets[:6]):
            pairs, made = joined.model_packet(data)
            count = decoder.prev_n
            padded = data + b"\0" * (len(data) & 1)
            for i in range(0, len(padded), 2):
                machine.y[joined.Y_PKT + i // 2] = padded[i] | padded[i + 1] << 8
            for i in range(3):
                machine.y[joined.Y_PKT + len(padded) // 2 + i] = 0
            machine.y[at["BYTES"]] = len(data)
            program.run(machine, limit=20_000_000)
            self.assertEqual(machine.r[1], pairs, k)
            self.assertEqual([machine.y.get(renderer.Y_LIST + i) for i in range(len(made))], made, k)
            for c in range(2):
                if decoder.NONZERO[c]:
                    got = [machine.x[renderer.X_DATA[0] + 1024 * c + i] & 0xFFFFFF for i in range(count)]
                    self.assertEqual(got, joined.model_residue(c, count), (k, c))
            self.assertEqual((machine.y[at["BEFORE"]], machine.y[at["RING"]]), (count, (k + 1) & 1), k)

    def source(self, ogg, *seeks):
        listing = ogg.with_suffix(".pkts")
        listing.write_bytes(b"".join(struct.pack("<I", len(p)) + p for p in ogg_packets(ogg)[3:]))
        return subprocess.run([str(self.dir / "source"), str(ogg), str(listing), *map(str, seeks)],
                              capture_output=True, text=True)

    def test_source(self):
        """The Ogg source's packets (headers on the first, exact time stamps), seeks; mono too."""
        for name, mono in (("source", False), ("smono", True)):
            with self.subTest(name):
                ogg, _ = self.clip(name, 6, mono=mono)
                result = self.source(ogg, 900, 3000, 5200)
                self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
                self.assertIn("ok", result.stdout)
                self.assertIn("time stamps within 0 ms", result.stdout)
                self.assertEqual(result.stdout.count("seek "), 3, result.stdout)

    def test_refuses_a_rate_the_ipod_has_no_clock_for(self):
        ogg, _ = self.clip("r40", 1, rate=40000)
        result = self.source(ogg)
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("open failed", result.stdout)


if __name__ == "__main__":
    unittest.main()
