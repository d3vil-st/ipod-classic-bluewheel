# SPDX-License-Identifier: GPL-3.0-or-later
"""The Opus program: the renderer of a frame's operation list (bands.py, frame.py) and the parser of CELT frames
(parser.py, compiled) as one program, and what the firmware needs to drive it.

The renderer's entry 0 sets the status word, then reads the parse flag (Y) - not 0: the parser runs (packet and
tables in X, the decoder's state where the last frame left it), writes the list at SM1_Y_LIST and jumps back to the
renderer, which renders the list.

What the ARM does per packet (src/formats/formats.c): [at a track's start or a seek: the decoder's starting state]
the X tables, the packet (PKT_PAD zeros, its bytes, 32 zeros), length and end, the channels it codes (1 or 2: its
TOC's stereo bit), flag 1. A frame of length 0 or 1 plays as silence.

    python3 -m toolkit.sm1 generate opus <opus.sm1>          its listing (the build makes the image the same way)
    python3 -m toolkit.sm1 layout opus <header>              src/formats/opus_layout.h
"""
from . import bands, compiled, frame, optimise
from . import rangedec as R
from .layout import SM1_Y_PVQ
from ..common import runs
from ... import listing as listing_text

MAGIC = 0x51314D53                            # 'SM1Q'
Y_FLAG = compiled.Y_TAIL + 79                    # (R.Y_ENDW .. + 4 below it, the arrays from Y_TAIL + 80)
PKT_AFTER = 32
MAX_SM1 = compiled.PKT_ROOM                     # the longest packet the program parses (a CELT frame's longest)
BASE = 0                                      # the calls' targets count from the address the DSP is started at, not
                                              # from program word 0: the program's own word offsets
P_FIRST = 0x100                               # where the driver loads a main program (Apple's; ours goes over it)


def program():
    """(Asm of the whole program, the parser's compiler, the renderer's tables)."""
    P, C = compiled.build()
    A = frame.build(playback=True, parse_flag=Y_FLAG)
    pre = "p."

    def ren(lbl):
        return pre + lbl
    A.label("parse")
    A.endnop()
    for it in P.items:
        if isinstance(it, tuple):
            A.items.append((it[0], ren(it[1])))
            continue
        if getattr(it, "target", None) is not None:
            it.target = ren(it.target)
        A.items.append(it)
    A.label(ren("$end"))
    A.endnop()
    A.jmp("render")
    optimise.optimise_all(A)                    # (the renderer's free delay slots; the parser's are done)
    return A, C, frame.Tables()


def images(C, T):
    """(Y {address: halfword} of the renderer's tables and the parser's Y data, X {address: word} the parser's
    tables in the frame area, the X kept area's start values)."""
    y = {}
    for a, words in T.words.items():
        for i, w in enumerate(words):
            y[a + i] = w
    for i, w in enumerate(frame.CONSTS):
        y[bands.Y_CONST + i] = w
    py, px = C.image()
    py.update({R.Y_CORR + i: v for i, v in enumerate(R.CORR)})
    py.update({R.Y_RSEED + i: v for i, v in enumerate(R.RSEED)})
    py[Y_FLAG] = 0
    assert all(compiled.Y_TAIL <= a < SM1_Y_PVQ or compiled.Y_HIGH <= a < compiled.Y_HIGH_END for a in py)
    assert all(not compiled.Y_HIGH <= a < compiled.Y_HIGH_END for a in y), "the renderer's tables reach Y_HIGH"
    y.update(py)
    xf = {a: v for a, v in px.items() if compiled.X_FRAME <= a < compiled.X_FRAME_END}
    # the rows a 20 ms frame reads (LM = 3; the only frames SM1 parses; the caps of one and of two channels): the ARM
    # writes these tables before every start, and its writes are slow (~165 ns a word)
    for name, lo, hi in (("E_PROB", 252, 336), ("CACHE_CAPS", 126, 168)):
        arr = C.arrays[name]
        for i in range(len(arr)):
            if not lo <= i < hi:
                xf.pop(arr.addr + i, None)
    # the reciprocal table goes with the frame's tables (the firmware writes those before every frame the DSP parses)
    xf.update({compiled.X_RTAB + i: v for i, v in enumerate(R.RTAB)})
    xk = {a: v for a, v in px.items() if compiled.X_KEEP <= a < compiled.X_KEEP_END}
    return y, xf, xk


def state_map(C):
    """[(name, memory, address, count, signed)] of what is handed over."""
    out = []
    for g in compiled.PERSIST_CELLS:
        m, a, k = C.cells[g]
        out.append((g, m, a, 1, k != "u16"))
    for n in compiled.PERSIST_ARRAYS:
        arr = C.arrays[n]
        out.append((n, getattr(arr, "mem", "Y"), arr.addr, len(arr), arr.signed))
    return out


def parse_layout():
    """src/formats/opus_layout.h: where the ARM puts a packet for the program and the decoder's starting state."""
    A, C, T = program()
    h = ["/* SPDX-License-Identifier: GPL-3.0-or-later */",
         "/* The Opus program's memory as the ARM sees it: where a packet goes and where the decoder keeps its state.",
         "   Written by the program's generator (python3 -m toolkit.sm1 layout opus <this file>): the two must come",
         "   from the same run. */",
         "#ifndef OPUS_LAYOUT_H", "#define OPUS_LAYOUT_H",
         f"#define SM1P_MAGIC {MAGIC:#x}u",
         f"#define SM1P_MAX_BYTES {MAX_SM1}",
         f"#define SM1P_Y_FLAG {Y_FLAG:#x}",
         f"#define SM1P_X_PKT {R.Y_PKT:#x}",
         f"#define SM1P_PKT_PAD {compiled.PKT_PAD}",
         f"#define SM1P_PKT_AFTER {PKT_AFTER}"]
    for p in ("length", "end"):
        m, a, k = C.cell(f"decode_frame.{p}")
        assert m == "X"
        h.append(f"#define SM1P_X_{p.upper()} {a:#x}")
    m, a, k = C.cell("ch")
    h.append(f"#define SM1P_{m}_CH {a:#x}  /* the channels the frame codes: 1 or 2 */")
    for name, m, a, n, signed in state_map(C):
        h.append(f"#define SM1P_{m}_{name.upper()} {a:#x}{'' if n == 1 else f'  /* {n} words */'}")
    h.append("#endif")
    return "\n".join(h) + "\n"


TITLE = """The Opus program: a parser of CELT frames and the renderer of the operation list it writes.
Written by the generators (toolkit/sm1/programs/opus); toolkit/sm1 assembles it."""


def listing():
    """The program with its tables as the text the build assembles (build.py dsp_images)."""
    A, C, T = program()
    assert P_FIRST + len(A.assemble(base=BASE)) <= 0x4000, "more than the program memory above the load address"
    y, xf, xk = images(C, T)
    return listing_text.write(A, "SM1Q", BASE, y=runs(y), x=runs(xf, 0xFFFFFF), title=TITLE)
