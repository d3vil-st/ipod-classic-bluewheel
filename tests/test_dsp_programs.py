# SPDX-License-Identifier: GPL-3.0-or-later
"""The DSP programs of the additional formats (toolkit/sm1/programs) and their assembler (toolkit/sm1).

Each generator must make the image that was checked on a device (its SHA-256 in toolkit/sm1/programs: a change to a
program is a new check there, then a new hash; the build takes no other), and reading its listing and writing it
again must give the same program. The C headers the ARM is built with must be the generators'.
No toolchain and no Apple inputs needed.
"""

import hashlib
import struct
import unittest
from pathlib import Path

from toolkit.sm1 import listing, programs
from toolkit.sm1.programs.opus import joined as opus
from toolkit.sm1.programs.vorbis import joined as vorbis

ROOT = Path(__file__).resolve().parent.parent
MAGIC = {"flac": b"SM1D", "opus": b"SM1Q", "vorbis": b"SM1V"}


class DspPrograms(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.listings = {name: programs.listing(name) for name in programs.GENERATORS}

    def test_generators_make_the_checked_images(self):
        for name, text in self.listings.items():
            data = listing.image(text)
            self.assertEqual(data[:4], MAGIC[name], name)
            words = struct.unpack_from("<I", data, 4)[0]
            # (the driver loads a main program at word 0x100, ours over Apple's: that much less room)
            self.assertLessEqual(0x100 + words, 0x4000, f"{name}: more than the DSP's program memory above the load address")
            self.assertEqual(hashlib.sha256(data).hexdigest(), programs.CHECKED[name], name)

    def test_a_listing_read_and_written_is_the_same_program(self):
        for name, text in self.listings.items():
            asm, info = listing.read(text)
            again = listing.write(asm, info["image"], info["base"], y=info["y"], x=info["x"])
            self.assertEqual(listing.image(again), listing.image(text), name)
            # every instruction is an operation of the assembler: none is given as bare words
            self.assertNotIn(".word", text, name)

    def test_the_arms_view_of_a_program_is_its_generators(self):
        """python3 -m toolkit.sm1 layout <which> <header> after a change to a generator."""
        self.assertEqual(vorbis.layout(), (ROOT / "src/formats/vorbis_layout.h").read_text())
        self.assertEqual(opus.parse_layout(), (ROOT / "src/formats/opus_layout.h").read_text())


if __name__ == "__main__":
    unittest.main()
