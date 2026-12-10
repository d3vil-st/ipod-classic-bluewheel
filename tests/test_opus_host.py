# SPDX-License-Identifier: GPL-3.0-or-later
"""src/formats/source_ogg.c (the Ogg audio source of the additional formats), compiled for
the host.

tests/host/test_opus_source.c calls the source's slots the way OSOS's track
loader does, over a fake of Apple's buffered file stream: the whole track is
read and every packet record compared with the stream's packets (taken from
the Ogg file here, page by page), then it seeks and reads on from there.
Needs host gcc and an ffmpeg with libopus; no ARM toolchain, no Apple inputs.
"""

import shutil
import struct
import subprocess
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
SOURCES = [ROOT / "src/formats/source_ogg.c", ROOT / "src/formats/vorbis_setup.c", ROOT / "tests/host/test_opus_source.c"]
INCLUDES = [ROOT / "src/flac", ROOT / "src/formats", ROOT / "tests/host"]
FLAGS = ["-std=gnu11", "-O2", "-g", "-Wall", "-Wextra", "-Werror", "-DCFW_HOST_TEST"]
SANITIZE = ["-fsanitize=address,undefined", "-fno-sanitize-recover=all"]
# Tones and low noise, stereo: enough for the encoder to vary its packets.
SIGNAL = ("aevalsrc=0.4*sin(2*PI*440*t)+0.2*sin(2*PI*1250*t)+0.01*(random(0)-0.5)|"
          "0.3*sin(2*PI*660*t+1)+0.2*sin(2*PI*97*t)+0.01*(random(1)-0.5):s=48000:d={seconds}")


def has_libopus():
    if not shutil.which("ffmpeg"):
        return False
    out = subprocess.run(["ffmpeg", "-hide_banner", "-encoders"], capture_output=True, text=True).stdout
    return "libopus" in out


def ogg_packets(path):
    """The packets of an Ogg file's one stream, by its lacing values."""
    data = Path(path).read_bytes()
    at, packets, current = 0, [], b""
    while at + 27 <= len(data):
        assert data[at:at + 4] == b"OggS"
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


@unittest.skipUnless(shutil.which("gcc") and has_libopus(), "host gcc or an ffmpeg with libopus missing")
class OpusSourceHost(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.tmp = tempfile.TemporaryDirectory()
        cls.dir = Path(cls.tmp.name)
        cls.binary = cls.build("test_opus_source")
        # as the firmwares with OSOS's power boost bound build it: the DSP at 36 MHz where a stream needs it
        cls.fast_binary = cls.build("test_opus_source_36", "-DCFW_HOST_SM1_FAST")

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

    def clip(self, name, seconds, *options):
        """An Ogg Opus file and its audio packets as the driver reads them."""
        path = self.dir / f"{name}.opus"
        subprocess.run(["ffmpeg", "-hide_banner", "-loglevel", "error", "-y", "-f", "lavfi", "-i",
                        SIGNAL.format(seconds=seconds), "-c:a", "libopus", "-b:a", "96k", *options, str(path)],
                       check=True)
        packets = ogg_packets(path)
        self.assertEqual(packets[0][:8], b"OpusHead")
        self.assertEqual(packets[1][:8], b"OpusTags")
        listing = self.dir / f"{name}.pkts"
        listing.write_bytes(b"".join(struct.pack("<I", len(p)) + p for p in packets[2:]))
        return path, listing, len(packets) - 2

    def run_source(self, path, listing, *seeks, binary=None):
        result = subprocess.run([str(binary or self.binary), str(path), str(listing), *map(str, seeks)],
                                capture_output=True, text=True)
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        return result.stdout.split()

    def test_plays_and_seeks(self):
        path, listing, count = self.clip("tones", 40)
        out = self.run_source(path, listing, 0, 1, 500, 9999, 20000, 39000, 39990, 3, 31234)
        self.assertEqual(out[0], "ok")
        self.assertEqual(int(out[1]), count)
        self.assertAlmostEqual(int(out[2]), 40000, delta=40)
        self.assertEqual(out[3], "0")                  # 96 kb/s: OSOS's 27 MHz

    def test_long_comment_header(self):
        """OpusTags over several pages (a tag longer than a page) is passed over."""
        path, listing, count = self.clip("tagged", 5, "-metadata", "comment=" + "x" * 100000)
        out = self.run_source(path, listing, 0, 2500)
        self.assertEqual(int(out[1]), count)

    def test_refuses_what_the_dsp_program_does_not_render(self):
        """Speech modes and frames that are not 20 ms would play as silence; without the boost (a firmware with no
        faster DSP) a stream above 176 kb/s would fall behind: such a track does not open (one of 160 kb/s does)."""
        path, listing, _ = self.clip("cbr160", 3, "-b:a", "160k", "-vbr", "off")
        result = subprocess.run([str(self.binary), str(path), str(listing)], capture_output=True, text=True)
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        for name, options in (("speech", ("-application", "voip", "-b:a", "12k", "-ac", "1")),
                              ("speech2", ("-application", "voip", "-b:a", "16k")),
                              ("short", ("-frame_duration", "10")),
                              ("long", ("-frame_duration", "60")),
                              ("cbr192", ("-b:a", "192k", "-vbr", "off")),
                              ("fast", ("-b:a", "256k", "-vbr", "off"))):
            path, listing, _ = self.clip(name, 3, *options)
            result = subprocess.run([str(self.binary), str(path), str(listing)], capture_output=True, text=True)
            self.assertNotEqual(result.returncode, 0, name)
            self.assertIn("open failed", result.stdout, name)

    def test_faster_dsp_above_176_kbps(self):
        """Where the firmware has the boost, every packet of a stream says the DSP's speed it needs: 27 MHz up to
        176 kb/s on average, 36 up to 320, 54 above (where every 20 ms frame keeps pace): no bit rate is refused."""
        for name, options, speed in (("cbr160", ("-b:a", "160k", "-vbr", "off"), "0"),
                                     ("cbr192", ("-b:a", "192k", "-vbr", "off"), "1"),
                                     ("cbr256", ("-b:a", "256k", "-vbr", "off"), "1"),
                                     ("vbr256", ("-b:a", "256k"), "1"),
                                     ("cbr256-mono", ("-b:a", "256k", "-vbr", "off", "-ac", "1"), "1"),
                                     ("cbr310", ("-b:a", "310k", "-vbr", "off"), "1"),
                                     ("cbr400", ("-b:a", "400k", "-vbr", "off"), "2"),
                                     ("cbr510", ("-b:a", "510k", "-vbr", "off"), "2")):
            with self.subTest(name):
                path, listing, count = self.clip(name, 3, *options)
                out = self.run_source(path, listing, 0, 1500, binary=self.fast_binary)
                self.assertEqual((out[0], int(out[1]), out[3]), ("ok", count, speed))
        path, listing, _ = self.clip("short", 3, "-frame_duration", "10")
        result = subprocess.run([str(self.fast_binary), str(path), str(listing)], capture_output=True, text=True)
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("open failed", result.stdout)

    def test_mono(self):
        path, listing, count = self.clip("mono", 5, "-ac", "1")
        out = self.run_source(path, listing, 0, 2500)
        self.assertEqual(int(out[1]), count)

    def test_refuses_what_is_not_opus(self):
        other = self.dir / "other.opus"
        other.write_bytes(b"OggS" + bytes(200))
        empty = self.dir / "none.pkts"
        empty.write_bytes(b"")
        result = subprocess.run([str(self.binary), str(other), str(empty)], capture_output=True, text=True)
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("open failed", result.stdout)


if __name__ == "__main__":
    unittest.main()
