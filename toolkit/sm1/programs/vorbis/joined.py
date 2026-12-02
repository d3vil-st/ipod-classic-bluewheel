# SPDX-License-Identifier: GPL-3.0-or-later
"""The Vorbis program: the packet decoder (decoder.py, compiled, with runtime.py) and the renderer of a block's
operation list (renderer.py) as one program, and what the firmware needs to drive it.

The renderer's entry 0 sets the status word, then reads the flag (Y) - not 0: the decoder runs on the packet in Y,
writes the residues and the list and jumps back to the renderer, which runs the list.

Memory. Y: behind the renderer's tables the packet, the flag, the decoder's arrays and cells, its stack. The stream's
setup table (decoder.py describes it) is too large for Y: it lies in program memory, behind the code. A program's
words are dealt over four banks of 0x4000 bytes; the first P_CODE bytes of each are the code's, and four entries of
the memory map lay the rest of the banks, one after the other, at the halfword addresses from TABLE on.

What the ARM does (src/formats/formats.c):
  once a track: the table (vorbis_setup.c) into the banks;
  every packet: its bytes, three halfwords of 0, its length, the output buffer's turn, flag 1; and the block before
      to 0 for one that follows no other (a track's first, a seek's). A packet longer than PKT_BYTES goes as one
      byte that says "not audio": a moment of silence.

    python3 -m toolkit.sm1 generate vorbis <vorbis.sm1>      its listing (the build makes the image the same way)
    python3 -m toolkit.sm1 layout vorbis <layout.h>          src/formats/vorbis_layout.h
"""
import json
from pathlib import Path

from . import decoder, renderer, runtime
from ..common import flat, runs
from ..opus import compiler
from ..opus import rangedec as R
from ... import listing as listing_text
from ...asm import Asm

Y_PKT = renderer.Y_END
Y_FLAG = Y_PKT + len(decoder.PKT)
Y_WORK = Y_FLAG + 1
Y_LIMIT = 0x3F50                              # (the status word and the driver's own are above)
STACK = 64
P_FIRST = 0x100                               # where the driver loads a main program: its first word's number
P_CODE = 0x1400                               # bytes of a bank that are the code's: 4 * P_CODE / 4 words in all
BANK = 0x4000
BANK_PAGES = (BANK - P_CODE) // 0x100         # halfword pages (0x80 halfwords) behind the code in a bank
TABLE = 0x4000                                # the setup table's halfword address
TABLE_WORDS = 4 * BANK_PAGES * 0x80
MAP_ENTRY = 13                                # the first of the four memory map entries (Y space: 10 .. 17)
assert TABLE + TABLE_WORDS <= 0x10000 and TABLE_WORDS <= 0x8000   # (a leaf's payload is 15 bits)

# (what the tracer's packets may not have shown: values read from the table or the post array as they are)
UNSIGNED = ["residue.vq", "floor_posts.bk", "render_point.y0", "render_point.y1", "floor_segments.hy"]


def kinds():
    """The storage of the decoder's variables: {qualified name: "u16" / "w24"} for those that are not signed 16-bit
    words, from the ranges their values had in the model over test streams (ranges.json)."""
    out = {k: "u16" for k in UNSIGNED}
    for k, (lo, hi) in json.loads((Path(__file__).resolve().parent / "ranges.json").read_text()).items():
        if k.startswith("["):
            continue
        if lo >= 0 and hi > 32767:
            out[k] = "u16" if hi <= 65535 else "w24"
        elif lo < -32768 or hi > 32767:
            out[k] = "w24"
    return out


def compiled():
    """(Asm of the decoder alone, its compiler). Sets the divide's and the list's addresses (the Opus runtime's module
    variables)."""
    A, P = Asm(), decoder
    # (the cells' and arrays' first values are the module's: as before a stream's first packet, whatever the model ran)
    P.prev_n = P.ring = 0
    for arr in vars(P).values():
        if isinstance(arr, compiler.Arr) and not arr.rom and not getattr(arr, "external", False):
            for i in range(len(arr)):
                arr[i] = 0
    P.TABU.mem, P.TABU.addr = "Y", TABLE
    P.VAL.mem, P.VAL.addr = "Y", TABLE
    P.PKT.mem, P.PKT.addr = "Y", Y_PKT
    P.LIST.mem, P.LIST.addr = "Y", renderer.Y_LIST
    P.RES.mem, P.RES.addr = "X", P.X_DATA0
    at = Y_WORK
    R.RECIP = R.MEM = True
    R.RTAB_X = None                           # (no reciprocal table in this program's memory: Newton steps)
    R.Y_RSEED = at
    at += 64
    scratch = at
    at += 3
    for name in sorted(k for k, v in vars(P).items() if isinstance(v, compiler.Arr)):
        arr = getattr(P, name)
        if not getattr(arr, "external", False):
            arr.mem, arr.addr, at = "Y", at, at + len(arr)
    stack = Y_LIMIT - STACK
    rt = runtime.runtime(Y_PKT, scratch, TABLE, P.BOOKS_AT, P.X_DATA0, renderer.Y_LIST)
    C = compiler.Compiler(A, P, at, 0x1A00, kinds(), rt, None, stack)
    C.compile("decode_packet")
    assert C.y_next <= stack, f"Y cells end at {C.y_next:#x}, the stack starts at {stack:#x}"
    return A, C


def program():
    """(Asm of the whole program, the decoder's compiler)."""
    D, C = compiled()
    A = renderer.program(playback=True, parse_flag=Y_FLAG)
    A.label("parse")
    A.endnop()
    for it in D.items:
        if isinstance(it, tuple):
            A.items.append((it[0], "p." + it[1]))
            continue
        if getattr(it, "target", None) is not None:
            it.target = "p." + it.target
        A.items.append(it)
    A.label("p.$end")
    A.endnop()
    A.jmp("render")
    assert P_FIRST + len(A.assemble(base=0)) <= P_CODE, "the code runs into the setup table's memory"
    return A, C


def cells(C):
    """{name: Y address} of the decoder's cells the ARM writes: the packet's length, the block before, the turn."""
    out = {}
    for name, cell in (("BYTES", C.cell("decode_packet.nbytes")), ("BEFORE", C.cells["prev_n"]), ("RING", C.cells["ring"])):
        assert cell[0] == "Y", name
        out[name] = cell[1]
    return out


def image(C):
    """{Y address: halfword}: the renderer's tables, the decoder's cells and arrays, the divide's seeds, the flag."""
    y = flat(renderer.tables()[0])
    py, px = C.image()
    assert not px
    y.update(py)
    y.update({R.Y_RSEED + i: v for i, v in enumerate(R.RSEED)})
    y[Y_FLAG] = 0
    return y


def layout():
    """src/formats/vorbis_layout.h: the renderer's side, then the decoder's."""
    A, C = program()
    at = cells(C)
    h = renderer.layout().rstrip("\n").split("\n")
    assert h[-1] == "#endif"
    h[-1:] = [
        "/* The program's own packet decoder: the packet's bytes go to SM1V_Y_PKT (two a halfword, the first one low,",
        "   three halfwords of 0 behind them), its length to SM1V_Y_BYTES, then SM1V_Y_FLAG = 1. The block before",
        "   (its coefficients, 0: none) and the output buffer's turn are the decoder's, in SM1V_Y_BEFORE and",
        "   SM1V_Y_RING. The stream's setup table lies in program memory, behind the code's SM1V_P_CODE bytes of each",
        "   of the four banks: the SM1V_BANK_PAGES pages of bank b are the halfword pages SM1V_TABLE / 0x80 +",
        "   b * SM1V_BANK_PAGES .. of the memory map's entry SM1V_MAP_ENTRY + b. */",
        f"#define SM1V_Y_PKT {Y_PKT:#x}",
        f"#define SM1V_PKT_BYTES {decoder.PKT_BYTES}",
        f"#define SM1V_Y_FLAG {Y_FLAG:#x}",
        f"#define SM1V_Y_BYTES {at['BYTES']:#x}",
        f"#define SM1V_Y_BEFORE {at['BEFORE']:#x}",
        f"#define SM1V_Y_RING {at['RING']:#x}",
        f"#define SM1V_P_CODE {P_CODE:#x}",
        f"#define SM1V_BANK_PAGES {BANK_PAGES:#x}",
        f"#define SM1V_TABLE {TABLE:#x}",
        f"#define SM1V_TABLE_WORDS {TABLE_WORDS:#x}",
        f"#define SM1V_MAP_ENTRY {MAP_ENTRY}",
        f"#define SM1V_BOOKS_AT {decoder.BOOKS_AT}           /* the table: where the books' entries begin */",
        f"#define SM1V_FAST {decoder.FAST}               /* bits of a book's fast table */",
        "#endif"]
    return "\n".join(h) + "\n"


# --- the decoder as its model (decoder.py run as Python): what the ARM writes, and a packet's decode ----------------
def model_table(table):
    """The stream's setup table (the ARM's: src/formats/vorbis_setup.c) into the model; a new stream."""
    for i, w in enumerate(table):
        list.__setitem__(decoder.TABU, i, w)
        list.__setitem__(decoder.VAL, i, w - 0x10000 if w & 0x8000 else w)
    decoder.prev_n = decoder.ring = 0


def model_packet(data):
    """A packet's bytes into the model's PKT and through it: (the sample pairs its start hands over, the list)."""
    padded = bytes(data) + bytes(len(data) & 1)
    for i in range(0, len(padded), 2):
        list.__setitem__(decoder.PKT, i >> 1, padded[i] | padded[i + 1] << 8)
    for i in range(3):
        list.__setitem__(decoder.PKT, (len(padded) >> 1) + i, 0)
    pairs = decoder.decode_packet(len(data))
    return pairs, list.__getitem__(decoder.LIST, slice(0, decoder.list_pos()))


def model_residue(channel, count):
    """A channel's residue as the model left it: `count` words of 24 bits."""
    return [v & 0xFFFFFF for v in list.__getitem__(decoder.RES, slice(1024 * channel, 1024 * channel + count))]


TITLE = """The Vorbis program: a packet's decoder (bits to residues and the block's operation list) and the
renderer of the list - channel coupling, the floor, the inverse MDCT, window and overlap, 16-bit output.
Written by the generators (toolkit/sm1/programs/vorbis); toolkit/sm1 assembles it."""


def listing():
    """The program with its tables as the text the build assembles (build.py dsp_images)."""
    A, C = program()
    return listing_text.write(A, "SM1V", 0, y=runs(image(C)), title=TITLE)
