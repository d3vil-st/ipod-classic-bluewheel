# SPDX-License-Identifier: GPL-3.0-or-later
"""The FLAC source of the additional formats (src/formats/source_flac.c) on the host: it hands the DSP's decoder each
frame whole, so the checks are on which streams it takes, on the frames (the file's bytes, in order, to the end),
their filler packets and times, and on seeking. tests/host/test_dsp_flac_source.c is the driver."""

import shutil
import subprocess
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
SOURCES = [ROOT / "src/formats/source_flac.c", ROOT / "tests/host/test_dsp_flac_source.c"]
INCLUDES = [ROOT / "src/flac", ROOT / "src/formats", ROOT / "tests/host"]
FLAGS = ["-std=gnu11", "-O2", "-g", "-Wall", "-Wextra", "-Werror", "-DCFW_HOST_TEST"]
SANITIZE = ["-fsanitize=address,undefined", "-fno-sanitize-recover=all"]
TONES = [440, 660, 97, 1250, 3000, 55, 7000]
# The rates the iPod's codec has clocks for.
RATES = (8000, 11025, 12000, 16000, 22050, 24000, 32000, 44100, 48000)


def signal(channels, rate, seconds, noise=0.01):
    # (random(c) starts every channel on the same numbers: channel c takes every (c+1)th of its own)
    expressions = [f"0.4*sin(2*PI*{TONES[c]}*t)+0.1*sin(2*PI*{TONES[-1 - c]}*t+{c})"
                   f"+{noise}*({'random(%d)*0+' % c * c}random({c})-0.5)" for c in range(channels)]
    return f"aevalsrc={'|'.join(expressions)}:s={rate}:d={seconds}"


@unittest.skipUnless(shutil.which("gcc") and shutil.which("ffmpeg"), "host gcc or ffmpeg missing")
class FlacDspSourceHost(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.tmp = tempfile.TemporaryDirectory()
        cls.dir = Path(cls.tmp.name)
        cls.binary = cls.build("test_dsp_flac_source")
        # as the firmwares with OSOS's power boost bound build it: the DSP at 36 MHz where a frame needs it
        cls.fast_binary = cls.build("test_dsp_flac_source_36", "-DCFW_HOST_SM1_FAST")

    @classmethod
    def build(cls, name, *defines):
        binary = cls.dir / name
        command = ["gcc", *FLAGS, *defines, *(f"-I{p}" for p in INCLUDES), *map(str, SOURCES), "-o", str(binary)]
        result = subprocess.run(command + SANITIZE, capture_output=True, text=True)
        if result.returncode:
            result = subprocess.run(command, capture_output=True, text=True)
        if result.returncode:
            raise AssertionError("host build failed:\n" + result.stderr)
        return binary

    @classmethod
    def tearDownClass(cls):
        cls.tmp.cleanup()

    def encode(self, name, channels=2, rate=44100, bps=16, seconds=1.0, noise=0.01, block=4096, order=None):
        path = self.dir / f"{name}.flac"
        # (order: every LPC subframe of that order, past the FLAC subset's 12 too)
        lpc = ["-lpc_type", "levinson", "-min_prediction_order", str(order), "-max_prediction_order", str(order),
               "-strict", "-2"] if order else []
        subprocess.run(["ffmpeg", "-hide_banner", "-loglevel", "error", "-y", "-f", "lavfi", "-i",
                        signal(channels, rate, seconds, noise), "-c:a", "flac",
                        "-sample_fmt", "s16" if bps == 16 else "s32", *([] if bps == 16 else ["-bits_per_raw_sample", "24"]),
                        "-frame_size", str(block), *lpc, str(path)],
                       check=True)
        return path

    def run_source(self, path, *seeks, binary=None):
        return subprocess.run([str(binary or self.binary), str(path), *map(str, seeks)], capture_output=True, text=True)

    def played(self, path, *seeks, binary=None):
        """The driver's numbers for a track it took: frames, packets, duration in ms, rate, frames that need 36 MHz,
        frames that need 54 MHz."""
        result = self.run_source(path, *seeks, binary=binary)
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        out = result.stdout.split()
        self.assertEqual(out[0], "ok", result.stdout)
        return [int(v) for v in out[1:]]

    def refused(self, path, binary=None):
        result = self.run_source(path, binary=binary)
        self.assertNotEqual(result.returncode, 0, path.name)
        self.assertIn("open failed", result.stdout, path.name)

    def test_whole_track_and_seeks(self):
        """Ten seconds, so that a Read does not hold the track (several Reads, and seeks beyond the first)."""
        path = self.encode("whole", seconds=10.0)
        frames, packets, duration, rate, _, _ = self.played(path, 0, 1, 2500, 9990, 5000, 40)
        self.assertEqual((duration, rate), (10000, 44100))
        self.assertEqual(frames, -(-441000 // 4096))
        # (four starts of the DSP for a frame of 4,096 samples, fewer for the last)
        self.assertEqual(packets, -(-441000 // 1024))

    def test_rates_the_ipod_has_clocks_for(self):
        for rate in RATES:
            with self.subTest(rate):
                self.assertEqual(self.played(self.encode(f"rate-{rate}", rate=rate), 500)[3], rate)

    def test_refuses_other_rates(self):
        """Above 48 kHz, and a rate the codec has no clock for: the track does not open (it would play at another
        rate's speed)."""
        for rate in (88200, 96000, 37800, 40000, 44056):
            with self.subTest(rate):
                self.refused(self.encode(f"rate-{rate}", rate=rate, seconds=0.3))

    def test_sample_sizes_and_channels(self):
        for name, channels, bps in (("mono", 1, 16), ("s24", 2, 24), ("mono24", 1, 24)):
            with self.subTest(name):
                self.played(self.encode(name, channels=channels, bps=bps, rate=48000), 700)
        self.refused(self.encode("three", channels=3, seconds=0.3))

    def test_block_sizes(self):
        """A frame gets a start of the DSP for every 1,024 samples it holds; blocks above 4,096 are refused."""
        for block, per_frame in ((1152, 2), (576, 1), (4096, 4), (2304, 3)):
            with self.subTest(block):
                path = self.encode(f"block-{block}", seconds=2.0, block=block)
                frames, packets, _, _, _, _ = self.played(path, 1000)
                whole, rest = divmod(88200, block)
                self.assertEqual(frames, whole + (1 if rest else 0))
                self.assertEqual(packets, whole * per_frame + -(-rest // 1024))
        self.refused(self.encode("block-8192", seconds=0.5, block=8192))

    def test_refuses_frames_longer_than_the_players_input(self):
        """24-bit noise does not compress: its frames of 4,096 samples pass 0x5f00 bytes, OSOS's input buffer."""
        self.refused(self.encode("noise24", bps=24, rate=48000, noise=1.5, seconds=0.5))
        self.played(self.encode("noise16", rate=48000, noise=1.5, seconds=0.5))

    def test_refuses_predictors_the_dsp_does_not_decode_in_time(self):
        """A stereo track whose predictor order costs the DSP more than 90 % of real time at its rate does not open
        (the program's time grows with the order above 12; more for 24-bit samples); mono, or a lower rate, does."""
        for name, rate, bps, order, channels, takes in (
                ("24-48-o18", 48000, 24, 18, 2, True), ("24-48-o19", 48000, 24, 19, 2, False),
                ("24-44-o21", 44100, 24, 21, 2, True), ("24-44-o22", 44100, 24, 22, 2, False),
                ("24-32-o32", 32000, 24, 32, 2, True), ("24-48-o32-mono", 48000, 24, 32, 1, True),
                ("16-48-o30", 48000, 16, 30, 2, True), ("16-48-o31", 48000, 16, 31, 2, False),
                ("16-44-o32", 44100, 16, 32, 2, True), ("24-48-o12", 48000, 24, 12, 2, True)):
            with self.subTest(name):
                path = self.encode(name, channels=channels, rate=rate, bps=bps, order=order, seconds=3.0)
                if takes:
                    self.played(path, 1500)
                else:
                    self.refused(path)

    def test_faster_dsp_for_the_frames_that_need_it(self):
        """Where the firmware has the boost: every stereo order opens, and the hook gives each frame the lowest of
        27 / 36 / 54 MHz that decodes it in time at its rate and sample size - none of a track in time at 27 MHz."""
        for name, rate, bps, order, channels, speed in (
                ("24-48-o18", 48000, 24, 18, 2, 0), ("24-48-o19", 48000, 24, 19, 2, 36),
                ("24-48-o28", 48000, 24, 28, 2, 36), ("24-48-o29", 48000, 24, 29, 2, 54),
                ("24-48-o32", 48000, 24, 32, 2, 54),
                ("24-44-o21", 44100, 24, 21, 2, 0), ("24-44-o22", 44100, 24, 22, 2, 36),
                ("24-44-o31", 44100, 24, 31, 2, 36), ("24-44-o32", 44100, 24, 32, 2, 54),
                ("16-48-o30", 48000, 16, 30, 2, 0), ("16-48-o32", 48000, 16, 32, 2, 36),
                ("16-44-o32", 44100, 16, 32, 2, 0), ("24-48-o32-mono", 48000, 24, 32, 1, 0),
                ("24-48-o12", 48000, 24, 12, 2, 0)):
            with self.subTest(name):
                path = self.encode(name, channels=channels, rate=rate, bps=bps, order=order, seconds=3.0)
                frames, _, _, _, at36, at54 = self.played(path, 1500, binary=self.fast_binary)
                wanted = at36 if speed == 36 else at54 if speed == 54 else at36 + at54
                if speed:
                    self.assertGreaterEqual(wanted, frames - 1)     # (the last, short frame may differ)
                    self.assertGreater(wanted, 0)
                else:
                    self.assertEqual(wanted, 0)

    def test_tag_before_the_stream(self):
        plain = self.encode("tagged-in")
        tagged = self.dir / "tagged.flac"
        body = b"TIT2" + bytes(60)
        size = len(body)
        tag = b"ID3\x04\x00\x00" + bytes([size >> 21 & 0x7f, size >> 14 & 0x7f, size >> 7 & 0x7f, size & 0x7f]) + body
        tagged.write_bytes(tag + plain.read_bytes())
        self.assertEqual(self.played(tagged, 300), self.played(plain, 300))

    def test_refuses_what_is_not_flac(self):
        junk = self.dir / "junk.flac"
        junk.write_bytes(b"OggS" + bytes(300))
        self.refused(junk)


if __name__ == "__main__":
    unittest.main()
