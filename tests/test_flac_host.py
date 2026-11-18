# SPDX-License-Identifier: GPL-3.0-or-later
"""src/flac (libffmpegFLAC, its wrapper and the OSOS audio source), compiled
for the host.

Covers our code around the decoder, not the decoder itself (flac_decoder.c
and ffmpeg/ are Rockbox's, unmodified): tests/host/test_flac.c decodes the
way the iPod does (frame by frame from one buffer) and checks STREAMINFO's
sample count and MD5 on a fixed clip (tests/host/clip.flac), the multichannel
downmix, the streams it must refuse and damaged ones; the audio source plays
and seeks against ffmpeg's own decode.
Needs host gcc and ffmpeg; no ARM toolchain, no Apple inputs.
"""

import shutil
import struct
import subprocess
import tempfile
import unittest
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
DECODER = [ROOT / "src/flac/flac.c", ROOT / "src/flac/flac_decoder.c"]
SOURCES = DECODER + [ROOT / "tests/host/flac_md5.c", ROOT / "tests/host/test_flac.c"]
# 0.5 s of 44.1 kHz 16-bit stereo, tones plus low noise, ffmpeg's encoder at
# -compression_level 8 (4608-sample blocks, the subset maximum). Made with:
#   ffmpeg -f lavfi -i "aevalsrc=0.45*sin(2*PI*440*t)+0.15*sin(2*PI*1250*t)+0.004*(random(0)-0.5)|0.35*sin(2*PI*660*t+1)+0.2*sin(2*PI*97*t)+0.004*(random(1)-0.5):s=44100:d=0.5" \
#          -c:a flac -sample_fmt s16 -compression_level 8 -fflags +bitexact -map_metadata -1 clip.flac
CLIP = ROOT / "tests/host/clip.flac"
# The audio source over a fake of Apple's file stream (flac_osos.h).
SOURCE = DECODER + [ROOT / "src/flac/flac_source.c", ROOT / "tests/host/test_flac_source.c"]
INCLUDES = [ROOT / "src/flac", ROOT / "src/flac/ffmpeg", ROOT / "tests/host"]
FLAGS = ["-std=gnu11", "-O2", "-g", "-Wall", "-Wextra", "-Werror"]
# Used when the host has the runtimes; the damaged-stream cases mean most then.
SANITIZE = ["-fsanitize=address,undefined", "-fno-sanitize-recover=all"]

# Tones per channel plus low noise, so LPC orders and Rice partitions vary.
TONES = [440, 660, 97, 1250, 3000, 55, 7000]


def signal(channels, rate, seconds):
    expressions = [f"0.4*sin(2*PI*{TONES[c]}*t)+0.1*sin(2*PI*{TONES[-1 - c]}*t+{c})"
                   f"+0.01*(random({c})-0.5)" for c in range(channels)]
    return f"aevalsrc={'|'.join(expressions)}:s={rate}:d={seconds}"


def ffmpeg(*args):
    subprocess.run(["ffmpeg", "-hide_banner", "-loglevel", "error", "-y", *map(str, args)],
                   check=True)


@unittest.skipUnless(shutil.which("gcc") and shutil.which("ffmpeg"), "host gcc or ffmpeg missing")
class FlacHost(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.tmp = tempfile.TemporaryDirectory()
        cls.dir = Path(cls.tmp.name)
        with ThreadPoolExecutor(2) as pool:
            binary = pool.submit(cls.build, "test_flac", SOURCES, [])
            source = pool.submit(cls.build, "test_flac_source", SOURCE,
                                 ["-DCFW_HOST_TEST", "-pthread"])
            cls.binary, cls.source_binary = binary.result(), source.result()

    @classmethod
    def build(cls, name, sources, defines):
        binary = cls.dir / name
        command = ["gcc", *FLAGS, *defines, *(f"-I{p}" for p in INCLUDES), *map(str, sources),
                   "-o", str(binary)]
        result = subprocess.run(command + SANITIZE, capture_output=True, text=True)
        if result.returncode:
            result = subprocess.run(command, capture_output=True, text=True)
        if result.returncode:
            raise AssertionError("host build failed:\n" + result.stderr)
        return binary

    @classmethod
    def tearDownClass(cls):
        cls.tmp.cleanup()

    def decode(self, path, pcm=None):
        command = [self.binary, path] + ([pcm] if pcm else [])
        return subprocess.run(command, capture_output=True, text=True, timeout=60)

    LAYOUTS = {1: "mono", 2: "stereo", 3: "3.0", 4: "quad", 5: "5.0", 6: "5.1"}

    def encode(self, name, channels, rate, bps, level, seconds=1.5):
        path = self.dir / f"{name}.flac"
        fmt = ["-sample_fmt", "s16"] if bps == 16 else ["-sample_fmt", "s32",
                                                         "-bits_per_raw_sample", "24"]
        ffmpeg("-f", "lavfi", "-i", signal(channels, rate, seconds),
               "-af", f"aformat=channel_layouts={self.LAYOUTS[channels]}", "-c:a", "flac", *fmt,
               "-compression_level", level, path)
        return path

    def reference16(self, path, channels):
        """ffmpeg's decode, cut to 16 bits the way cfw_flac_pcm16 does, as
        interleaved stereo (mono duplicated)."""
        raw = self.dir / f"{path.stem}.raw"
        ffmpeg("-i", path, "-f", "s32le", "-c:a", "pcm_s32le", raw)
        samples = struct.unpack(f"<{raw.stat().st_size // 4}i", raw.read_bytes())
        if channels == 1:
            samples = [s for s in samples for _ in range(2)]
        return struct.pack(f"<{len(samples)}h", *(s >> 16 for s in samples))

    def test_downmixes_multichannel(self):
        for channels in (3, 4, 5, 6):
            with self.subTest(channels):
                path = self.encode(f"multi-{channels}", channels, 48000, 16, 5)
                result = self.decode(path)
                self.assertEqual(result.returncode, 0, result.stdout + result.stderr)

    def test_clip(self):
        result = self.decode(CLIP)
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assertEqual(result.stdout.split(), ["44100", "16", "2", "5"])

    def test_refuses_unsupported(self):
        for rate in (88200, 96000):
            with self.subTest(rate):
                result = self.decode(self.encode(f"hi-{rate}", 2, rate, 16, 5, 0.2))
                self.assertEqual(result.stdout.split(), ["open", "-3"])
        junk = self.dir / "junk.flac"
        junk.write_bytes(b"RIFF" + bytes(100))
        self.assertEqual(self.decode(junk).stdout.split(), ["open", "-1"])

    def test_survives_damage(self):
        clean = (CLIP).read_bytes()
        cases = {"truncated": clean[: len(clean) * 2 // 3],
                 "flipped": clean[:20000] + bytes([clean[20000] ^ 0x5a]) + clean[20001:],
                 "zeroed": clean[:9000] + bytes(4000) + clean[13000:]}
        for name, data in cases.items():
            with self.subTest(name):
                path = self.dir / f"{name}.flac"
                path.write_bytes(data)
                result = self.decode(path)
                # A clean refusal, never a crash (ASan/UBSan abort with 1 too,
                # so require the driver's own report).
                self.assertEqual(result.returncode, 1, result.stdout + result.stderr)
                self.assertRegex(result.stdout, r"^(decode|samples|md5) ")


    def source(self, path, seeks=(), audio=None):
        """Run the source driver on `path`; `audio` is the plain FLAC to take
        the reference from when `path` carries something ffmpeg won't read."""
        audio = audio or path
        reference = self.dir / f"{path.stem}.ref"
        channels = int(subprocess.run(
            ["ffprobe", "-v", "error", "-select_streams", "a:0", "-show_entries",
             "stream=channels", "-of", "csv=p=0", audio],
            capture_output=True, text=True, check=True).stdout.strip())
        reference.write_bytes(self.reference16(audio, channels))
        return subprocess.run([self.source_binary, path, reference, *map(str, seeks)],
                              capture_output=True, text=True, timeout=120)

    SEEKS = (0, 1, 999, 1000, 1234, 2500, 3333, 4999, 5000, 9999, 100000)

    def test_source_plays_and_seeks(self):
        cases = (("s16", 2, 44100, 16), ("mono", 1, 44100, 16), ("s24", 2, 48000, 24),
                 ("r22", 2, 22050, 16), ("ch3", 3, 44100, 16))

        def run(case):
            name, channels, rate, bps = case
            path = self.encode(f"src-{name}", channels, rate, bps, 8, seconds=5.2)
            if channels <= 2:
                return self.source(path, self.SEEKS)
            # Downmixed: compare with the decoder's own output, not ffmpeg's.
            pcm = self.dir / f"src-{name}.pcm"
            self.decode(path, pcm)
            reference = self.dir / f"src-{name}.ref"
            reference.write_bytes(pcm.read_bytes())
            return subprocess.run([self.source_binary, path, reference, *map(str, self.SEEKS)],
                                  capture_output=True, text=True, timeout=120)

        # Each case has its own files, so they run side by side.
        with ThreadPoolExecutor(len(cases)) as pool:
            results = list(pool.map(run, cases))
        for (name, *_), result in zip(cases, results):
            with self.subTest(name):
                self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
                self.assertTrue(result.stdout.startswith("ok "), result.stdout)


if __name__ == "__main__":
    unittest.main()
