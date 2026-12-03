# SPDX-License-Identifier: GPL-3.0-or-later
"""python3 -m toolkit.sm1 assemble <program.sm1> <image out>
python3 -m toolkit.sm1 generate <program> <program.sm1 out>      (programs: flac, opus, vorbis)
python3 -m toolkit.sm1 layout <which> <header out>               (the ARM's view of a program's memory: opus,
                                                                  vorbis)"""
import importlib
import sys
from pathlib import Path

from . import listing, programs

# the C headers the ARM's side is built with: (module, function)
LAYOUTS = {"opus": ("opus.joined", "parse_layout"), "vorbis": ("vorbis.joined", "layout")}


def call(where):
    module, function = where
    return getattr(importlib.import_module(f".programs.{module}", __package__), function)()


if len(sys.argv) == 4 and sys.argv[1] == "assemble":
    Path(sys.argv[3]).write_bytes(listing.image(Path(sys.argv[2]).read_text()))
elif len(sys.argv) == 4 and sys.argv[1] == "generate" and sys.argv[2] in programs.GENERATORS:
    Path(sys.argv[3]).write_text(programs.listing(sys.argv[2]))
elif len(sys.argv) == 4 and sys.argv[1] == "layout" and sys.argv[2] in LAYOUTS:
    Path(sys.argv[3]).write_text(call(LAYOUTS[sys.argv[2]]))
else:
    raise SystemExit(__doc__)
