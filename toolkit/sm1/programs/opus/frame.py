# SPDX-License-Identifier: GPL-3.0-or-later
"""A whole CELT frame on the DSP: the band stage (bands.py), then per channel the denormalised spectrum scattered into
the transform's input order, the inverse MDCT with overlap-add (mdct.py), the comb post-filter, de-emphasis and 16-bit
output - all operations of one list.

The output end: the comb post-filter in place over the output history (a cross-faded stretch of 120 samples, then the
constant filter unrolled by 5), de-emphasis, rounding and saturation to 16 bits, the two channels interleaved into Y.
Signals are Q6 (16-bit full scale = 2^21): the 24-bit word keeps 4x full scale of headroom, the accumulator saturates.
"""
from . import bands
from .bands import NORM, SCR, Y_CONST, ld24
from .. import kernel, mdct
from ..common import SAR, SAR_RND, SHL_SAT, loop

# --- memory ---------------------------------------------------------------------------------------------------------
HIST, OVERLAP = 1026, 120
FFTBUF = NORM                                 # free once the bands are done
X_STATE, X_FFTSCR = SCR + 2, SCR + 4          # de-emphasis state (2); the radix-5 butterfly's scratch
OUT = (0x0D60, 0x0D60 + HIST + 960 + OVERLAP)
Y_PCM = 0x0080
Y_LIST = bands.Y_LIST                         # after the ring's two buffers: 4,096 words, then the pulse table
Y_TAB = bands.Y_PVQ_END
RING = ((0x0080, 6, 5), (0x0880, 8, 7))       # OSOS's two output buffers: (samples, length word, ready word)
# the frame's operations among the band stage's, by use: DENORM after the pulses, the others before END
OPS = bands.OPS[:2] + ["DENORM"] + bands.OPS[2:-1] + ["DENORMS", "IMDCT", "COMBX", "COMBC", "OUTPUT", "YSET"] + bands.OPS[-1:]
OPC = {n: i for i, n in enumerate(OPS)}
COEF = 27853                                  # the de-emphasis coefficient: 0.85, Q15
CONSTS = bands.CONSTS + [COEF]                # the constants in Y, from Y_CONST
Y_COEF = Y_CONST + len(CONSTS) - 1


# --- the kernels of the output end ----------------------------------------------------------------------------------
def WIN5(p, pre):
    return [("ld", f"{pre}{k}", p) for k in (4, 3, 2, 1, 0)] + [("padd", p, 3)]


XFADE = (WIN5(3, "a") + [("add", "sa1", "a1", "a3"), ("add", "sa0", "a0", "a4"),
                         ("dot", "A", None, None, [("a2", "g00"), ("sa1", "g01"), ("sa0", "g02")])] +
         WIN5(5, "b") + [("add", "sb1", "b1", "b3"), ("add", "sb0", "b0", "b4"),
                         ("dot", "B", None, None, [("b2", "g10"), ("sb1", "g11"), ("sb0", "g12")]),
                         ("ld", "omf", 12), ("ld", "f", 12), ("ld", "x", 7),
                         ("dot", "y", "x", "zero", [("A", "omf"), ("B", "f")]), ("st", "y", 2)])
XF_CONST = {"g00": 8, "g01": 10, "g02": 11, "g10": 12, "g11": 13, "g12": 14, "zero": 15}


def const5():
    names, ops = ["w0", "w1", "w2", "w3"], []
    for j in range(5):
        n = f"n{j}"
        v = names[-4:] + [n]
        ops += [("ld", n, 5), ("ld", f"x{j}", 7), ("add", f"s1_{j}", v[1], v[3]), ("add", f"s2_{j}", v[0], v[4]),
                ("dot", f"y{j}", f"x{j}", "zero", [(v[2], "g0"), (f"s1_{j}", "g1"), (f"s2_{j}", "g2")]), ("st", f"y{j}", 2)]
        names.append(n)
    return ops


CONST_PRE = {"w0": 1, "w1": 2, "w2": 3, "w3": 4, "g0": 10, "g1": 11, "g2": 12, "zero": 15}
CONST_FIX = {"n1": 1, "n2": 2, "n3": 3, "n4": 4}
DEEMPH = []
for c, ptr in ((0, 3), (1, 5)):
    DEEMPH += [("ld", f"x{c}", ptr), ("dot", f"t{c}", f"x{c}", "zero", [(f"m{c}", "coef")]),
               ("alu", f"o{c}", f"t{c}", SAR_RND, 6, 1, 0), ("alu", f"q{c}", f"o{c}", SHL_SAT, 8, 1, 0),
               ("alu", f"u{c}", f"q{c}", SAR, 8, 1, 0), ("sty", f"u{c}", 2)]
DE_PRE = {"m0": 1, "m1": 2, "coef": 10, "zero": 15}
DE_FIX = {"t0": 1, "t1": 2}


class Tables:
    """The Y tables of a stream: window, cross-fade, the two transform sizes of the frame length, the scatter tables."""

    def __init__(self, N=960):
        self.N, self.words = N, {bands.Y_PVQ: bands.PVQ_ROWS + [0] + bands.PVQ_TABLE}
        at = Y_TAB
        self.win = at
        self.words[at] = mdct.window_table()
        at += OVERLAP
        self.fade = at
        w = mdct.window(OVERLAP)
        self.words[at] = [mdct.q15(v) for i in range(OVERLAP) for v in (1 - w[i] * w[i], w[i] * w[i])]
        at += 2 * OVERLAP
        self.desc, self.dtab = {}, {}
        for n2 in sorted({N, 120}):
            self.desc[n2], t, at = mdct.tables(n2, at, self.win)
            self.words.update(t)
        # scatter tables: one per transform size (a transient frame's blocks share the short one)
        for n2 in sorted({N, 120}):
            self.dtab[n2] = at
            self.words[at] = self.scatter(n2)
            at += n2
        self.end = at
        assert at <= Y_CONST, hex(at)          # the tables end below the constants

    def scatter(self, n2):
        """For every coefficient of a transform of n2: its X address in the transform's input (pairs in
        digit-reversed order), in the first block."""
        order = mdct.order_of(n2)
        perm = {i: pos for pos, i in enumerate(order)}
        return [FFTBUF + (2 * perm[k // 2] if k % 2 == 0 else 2 * perm[(n2 - 1 - k) // 2] + 1) for k in range(n2)]


# --- the added handlers ---------------------------------------------------------------------------------------------
XFADE = [("ldy", op[1], 4) if op[0] == "ld" and op[2] == 12 else op for op in XFADE]


def handlers(A):
    # DENORM src, n, F (24 bits), scatter table: X[table[i]] <- src[i] * F
    # (two bins a pass, an odd one first; the next coefficient is loaded while this one's product is stored)
    A.label("h_DENORM")
    A.pldy(3, 3)
    A.by(1, 3, sel=5)
    ld24(A, 10, 2)
    A.aldy(4, 3)
    one = lambda: (A.mac(4, 2, 10, 0x14), A.ldx(2, 3), A.pldy(2, 4), A.stx(4, 2, step=5))
    A.ldx(2, 3)
    A.ldi(5, 1)
    A.and_(5, 1, 5)
    A.tst(4, 5, 4)
    A.brs(4, "denorm_q", slots=False)
    A.lsr(1, 1, 1)
    A.ar(1, 1)
    one()
    A.label("denorm_q")
    A.tst(4, 1, 4)
    A.brs(4, "next")
    loop(A, "denorm", lambda: (one(), A.mac(4, 2, 10, 0x14), A.ldx(2, 3)), lambda: (A.pldy(2, 4), A.stx(4, 2, step=5)))
    A.jmp("next")

    # DENORMS src, groups, F (24 bits), scatter table (of one short block), blocks, block length: the same for a
    # transient frame, whose coefficients come interleaved over the blocks
    A.label("h_DENORMS")
    A.pldy(3, 3)
    A.aldy(2, 3)
    ld24(A, 10, 2)
    A.aldy(4, 3)
    A.aldy(5, 3)
    A.tldy(5, 3)
    A.label("denorms_g")
    A.pldy(2, 4)
    A.amov(1, 5)
    loop(A, "denorms", lambda: (A.ldx(2, 3), A.mac(2, 2, 10, 0x14)), lambda: (A.stx(2, 2, step=5), A.pstep(2, 2, 2, 5)))
    A.cnt(2, 5)
    A.brc(5, "denorms_g")
    A.jmp("next")

    mdct.handler(A, X_FFTSCR)

    # COMBX at, at - T0 - 2, at - T1 - 2, fade table, 6 gains: 120 samples, the filter cross-faded from old to new
    A.label("h_COMBX")
    A.pldy(7, 3)
    A.pstep(2, 7)
    A.pldy(3, 3)
    A.pldy(5, 3)
    A.aldy(4, 3)
    for g in ("g00", "g01", "g02", "g10", "g11", "g12"):
        A.by(XF_CONST[g], 3, sel=3)
    A.ldi(XF_CONST["zero"], 0)
    A.timm(3, -4)
    A.aptr(1, OVERLAP)
    kernel.kloop(A, "combx", XFADE, pre=XF_CONST)
    A.jmp("next")

    # COMBC at, at - T - 2, n / 5, 3 gains: the constant filter, five samples per pass
    A.label("h_COMBC")
    A.pldy(7, 3)
    A.pstep(2, 7)
    A.pldy(5, 3)
    A.aldy(1, 3)
    for g in ("g0", "g1", "g2"):
        A.by(CONST_PRE[g], 3, sel=3)
    A.ldi(CONST_PRE["zero"], 0)
    for k in range(4):
        A.ldx(CONST_PRE[f"w{k}"], 5)
    kernel.kloop(A, "combc", const5(), pre=CONST_PRE, fix=CONST_FIX)
    A.jmp("next")

    # OUTPUT n, channel 0, channel 1, Y address: de-emphasis, 16-bit saturation, interleaved
    # YSET address, value: one Y word (the output ring's header)
    A.label("h_YSET")
    A.aldy(4, 3)
    A.by(2, 3, sel=5)
    A.sty(2, 4)
    A.jmp("next")

    A.label("h_OUTPUT")
    A.aldy(1, 3)
    A.pldy(3, 3)
    A.pldy(5, 3)
    A.aldy(2, 3)
    A.pimm(7, X_STATE)
    A.ldx(DE_PRE["m0"], 7)
    A.ldx(DE_PRE["m1"], 7)
    A.aptr(6, Y_COEF)
    A.by(DE_PRE["coef"], 6, sel=3)
    A.ldi(DE_PRE["zero"], 0)
    kernel.kloop(A, "output", DEEMPH, pre=DE_PRE, fix=DE_FIX)
    A.pimm(4, X_STATE)
    A.stx(DE_PRE["m0"], 4)
    A.stx(DE_PRE["m1"], 4)
    A.jmp("next")


def build(playback=False, parse_flag=None):
    """The whole frame's interpreter (bands.build with these handlers)."""
    return bands.build(more=handlers, playback=playback, parse_flag=parse_flag, ops=OPS)
