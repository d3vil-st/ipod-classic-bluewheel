# SPDX-License-Identifier: GPL-3.0-or-later
"""The inverse MDCT with overlap-add as one operation of a list-run program, for any frame size: the code is generic
(pre-rotation, radix-4 / 2 / 3 / 5 passes chosen per pass, post-rotation, windowed mirror), a descriptor in Y gives a
size its counts, steps and tables; all pointers are relative to the data and output bases, so a frame of several
short transforms is the same code run once per block. Twiddles and window are Q15 words in Y.

    IMDCT descriptor, data base, out base, blocks, data step, out step

The transform: pre-rotation into digit-reversed order, an N/4-point complex FFT of decimation-in-time passes,
post-rotation, and the windowed overlap-add (CELT's, which Vorbis's is too with the window over the whole block).
"""
import math

from . import kernel
from ..asm import M

RD = [3, 5, 7, 9, 11]                         # the pointers a pass reads its legs through
WR = [2, 4, 6, 8, 10]                         # and writes them through
OVERLAP = 120
TW_A = 4                                      # the address register the twiddle stream is read through
H3 = 15                                       # the data register of the radix-3 pass's constant
# the radix-5 pass's four constants: Y words of their own (between the Opus program's constants and its scratch), read
# through an address register set for each butterfly
K5, K_A, Y_K5 = ("k1", "k2", "k3", "k4"), 7, 0x3F54
K5_WORDS = [math.cos(2 * math.pi / 5), math.cos(4 * math.pi / 5), math.sin(2 * math.pi / 5), math.sin(4 * math.pi / 5)]


def factors(n):
    """Stage radices, innermost first: all the 2s, then 3, then 5 (n = 60, 120, 240, 480)."""
    f = []
    for p in (2, 3, 5):
        while n % p == 0:
            f.append(p)
            n //= p
    assert n == 1
    return f


def digit_reverse(n, fac):
    """perm[i] = the position input i goes to, so that DIT passes with radices `fac` (innermost first) give the DFT."""
    def rec(idx, fs):
        # the positions (in order) of a sub-transform over the index list idx
        if not fs:
            return idx
        p = fs[-1]                        # the last pass combines p interleaved sub-sequences
        out = []
        for j in range(p):
            out += rec(idx[j::p], fs[:-1])
        return out
    order = rec(list(range(n)), fac)      # order[pos] = input index placed at pos
    perm = [0] * n
    for pos, i in enumerate(order):
        perm[i] = pos
    return perm


def trig(N):
    return [math.cos(2 * math.pi * (i + 0.125) / N) for i in range(N // 2)]


def window(overlap):
    return [math.sin(0.5 * math.pi * math.sin(0.5 * math.pi * (i + 0.5) / overlap) ** 2) for i in range(overlap)]


def q15(v):
    return max(-32768, min(32767, int(round(v * 32768)))) & 0xFFFF


def in_y(ops):
    """A kernel's X twiddle loads (pointer 12) as Y loads."""
    return [("ldy", op[1], TW_A) if op[0] == "ld" and op[2] == 12 else op for op in ops]


POST = [("ld", "zr", 3), ("ld", "zi", 3), ("ldy", "t0", 4), ("ldy", "t1", 5),
        ("rot_i", "yr", "zr", "zi", "t0", "t1"), ("rot_r", "yi", "zi", "zr", "t1", "t0"),
        ("ld", "wr", 5), ("ld", "wi", 5), ("padd", 5, 3), ("ldyd", "t2", 7), ("ldyd", "t3", 2),
        ("rot_i", "yr2", "wr", "wi", "t2", "t3"), ("rot_r", "yi2", "wi", "wr", "t3", "t2"),
        ("st", "yr", 2), ("std", "yi", 4), ("st", "yi2", 2), ("std", "yr2", 4)]
TDAC = in_y([("ld", "x2", 3), ("ld", "x1", 5), ("padd", 5, 4), ("ld", "w1", 12), ("ld", "w2", 12),
             ("lin", "lo", "x2", "w2", "x1", "w1", -1), ("lin", "hi", "x2", "w1", "x1", "w2", 1),
             ("st", "lo", 2), ("std", "hi", 4)])


def fifth():
    """One radix-5 butterfly: loads, twiddles (X loads through pointer 12), the five-point DFT, stores. Its four
    constants k1 .. k4 are loads of their own."""
    TW = 12
    ops = [("ld", "t0r", RD[0]), ("ld", "t0i", RD[0])]
    for j in range(1, 5):
        ops += [("ld", f"x{j}r", RD[j]), ("ld", f"x{j}i", RD[j]), ("ld", f"c{j}", TW), ("ld", f"s{j}", TW),
                ("rot_r", f"t{j}r", f"x{j}r", f"x{j}i", f"c{j}", f"s{j}"), ("rot_i", f"t{j}i", f"x{j}r", f"x{j}i", f"c{j}", f"s{j}")]
    SCR, SCB = 14, 15                # scratch pointer and its base: b and d wait in memory while P and Q are formed
    ops += [("add", "ar", "t1r", "t4r"), ("add", "ai", "t1i", "t4i"), ("sub", "br", "t1r", "t4r"), ("sub", "bi", "t1i", "t4i"),
            ("add", "cr", "t2r", "t3r"), ("add", "ci", "t2i", "t3i"), ("sub", "dr", "t2r", "t3r"), ("sub", "di", "t2i", "t3i"),
            ("pset", SCR, SCB), ("st", "br", SCR), ("st", "bi", SCR), ("st", "dr", SCR), ("st", "di", SCR),
            ("add", "u0r", "ar", "cr"), ("add", "u0i", "ai", "ci"), ("add", "o0r", "t0r", "u0r"), ("add", "o0i", "t0i", "u0i"),
            ("st", "o0r", WR[0]), ("st", "o0i", WR[0]),
            ("ld", "k1", TW), ("ld", "k2", TW),                                  # cos(2 pi / 5), cos(4 pi / 5)
            ("lin", "pr0", "ar", "k1", "cr", "k2", 1), ("lin", "pi0", "ai", "k1", "ci", "k2", 1),
            ("lin", "qr0", "ar", "k2", "cr", "k1", 1), ("lin", "qi0", "ai", "k2", "ci", "k1", 1),
            ("add", "pr", "t0r", "pr0"), ("add", "pi", "t0i", "pi0"), ("add", "qr", "t0r", "qr0"), ("add", "qi", "t0i", "qi0"),
            ("pset", SCR, SCB), ("ld", "b2r", SCR), ("ld", "b2i", SCR), ("ld", "d2r", SCR), ("ld", "d2i", SCR),
            ("ld", "k3", TW), ("ld", "k4", TW),                                  # sin(2 pi / 5), sin(4 pi / 5)
            ("lin", "rr", "b2r", "k3", "d2r", "k4", 1), ("lin", "ri", "b2i", "k3", "d2i", "k4", 1),
            # out1 = P - iR = (pr + ri, pi - rr) ; out4 = (pr - ri, pi + rr)
            ("add", "o1r", "pr", "ri"), ("st", "o1r", WR[1]), ("sub", "o1i", "pi", "rr"), ("st", "o1i", WR[1]),
            ("sub", "o4r", "pr", "ri"), ("st", "o4r", WR[4]), ("add", "o4i", "pi", "rr"), ("st", "o4i", WR[4]),
            ("lin", "sr", "b2r", "k4", "d2r", "k3", -1), ("lin", "si", "b2i", "k4", "d2i", "k3", -1),
            # out2 = Q - iS ; out3 = Q + iS
            ("add", "o2r", "qr", "si"), ("st", "o2r", WR[2]), ("sub", "o2i", "qi", "sr"), ("st", "o2i", WR[2]),
            ("sub", "o3r", "qr", "si"), ("st", "o3r", WR[3]), ("add", "o3i", "qi", "sr"), ("st", "o3i", WR[3])]
    return ops


def window_table(overlap=OVERLAP):
    w = window(overlap)
    out = []
    for i in range(overlap // 2):
        out += [q15(w[i]), q15(w[overlap - 1 - i])]
    return out


def radices(n):
    """The passes' radices, innermost first: the twos in pairs (a radix-4 pass costs half of two radix-2 passes), a
    single two left over, then 3 and 5."""
    f = factors(n)
    twos = f.count(2)
    return [4] * (twos // 2) + [2] * (twos % 2) + [p for p in f if p != 2]


def stages(n):
    """[(code, p, m, groups)]: code = the radix, or 1 for the first pass when its radix is 4 (the twiddles are all
    1: no products, and the groups of four lie one after the other, so it is one loop over the whole array)."""
    out, m = [], 1
    for p in radices(n):
        out.append((1 if (p, m) == (4, 1) else p, p, m, n // (m * p)))
        m *= p
    assert out[0][0] == 1, n                  # the pre-rotation is part of that pass
    return out


def twiddles(p, m):
    """A pass's stream: per k the (cos, -sin) pairs of legs 1 .. p-1, then the radix's constants."""
    out = []
    for k in range(m):
        for j in range(1, p):
            a = 2 * math.pi * j * k / (p * m)
            out += [q15(math.cos(a)), q15(-math.sin(a))]
    return out


def butterfly(code):
    """The kernel of one butterfly of a pass (X twiddle loads through pointer 12: in_y turns them into Y loads)."""
    if code == 5:
        # with the radix's four constants read from their own place in Y instead of the twiddle stream
        ops = []
        for op in fifth():
            if op[0] == "ld" and op[1] in K5:
                ops += ([("aimm", K_A, Y_K5)] if op[1] == K5[0] else []) + [("ldy", op[1], K_A)]
            else:
                ops.append(op)
        return ops
    if code == 3:
        # out0 = t0 + (t1 + t2); m = t0 - (t1 + t2) / 2; d = t1 - t2; out1 = m - i h d, out2 = m + i h d, with
        # h = sin(2 pi / 3) in a register of its own
        ops = []
        for j in (1, 2):
            ops += [("ld", f"x{j}r", RD[j]), ("ld", f"x{j}i", RD[j]), ("ld", f"c{j}", 12), ("ld", f"s{j}", 12),
                    ("rot_r", f"t{j}r", f"x{j}r", f"x{j}i", f"c{j}", f"s{j}"), ("rot_i", f"t{j}i", f"x{j}r", f"x{j}i", f"c{j}", f"s{j}")]
        return ops + [("ld", "t0r", RD[0]), ("ld", "t0i", RD[0]),
                      ("add", "sr", "t1r", "t2r"), ("add", "si", "t1i", "t2i"), ("sub", "dr", "t1r", "t2r"), ("sub", "di", "t1i", "t2i"),
                      ("add", "o0r", "t0r", "sr"), ("add", "o0i", "t0i", "si"), ("st", "o0r", WR[0]), ("st", "o0i", WR[0]),
                      ("half", "hr", "sr"), ("half", "hi", "si"), ("sub", "mr", "t0r", "hr"), ("sub", "mi", "t0i", "hi"),
                      ("dot", "er", None, None, [("di", "h")]), ("dot", "ei", None, None, [("dr", "h")]),
                      ("add", "o1r", "mr", "er"), ("sub", "o1i", "mi", "ei"), ("sub", "o2r", "mr", "er"), ("add", "o2i", "mi", "ei"),
                      ("st", "o1r", WR[1]), ("st", "o1i", WR[1]), ("st", "o2r", WR[2]), ("st", "o2i", WR[2])]
    if code == 2:
        return [("ld", "x1r", RD[1]), ("ld", "x1i", RD[1]), ("ld", "c1", 12), ("ld", "s1", 12),
                ("rot_r", "t1r", "x1r", "x1i", "c1", "s1"), ("rot_i", "t1i", "x1r", "x1i", "c1", "s1"),
                ("ld", "t0r", RD[0]), ("ld", "t0i", RD[0]),
                ("add", "o0r", "t0r", "t1r"), ("sub", "o1r", "t0r", "t1r"), ("add", "o0i", "t0i", "t1i"), ("sub", "o1i", "t0i", "t1i"),
                ("st", "o0r", WR[0]), ("st", "o1r", WR[1]), ("st", "o0i", WR[0]), ("st", "o1i", WR[1])]
    # four points: a = t0 + t2, b = t0 - t2, c = t1 + t3, d = t1 - t3; out0 = a + c, out2 = a - c, out1 = b - i d,
    # out3 = b + i d
    if code == 1:
        # the first pass: its four points come straight from the pre-rotation (two coefficients and a twiddle pair
        # each, in the order the scatter left them), the twiddles of the pass itself being 1
        ops = []
        for j in range(4):
            ops += [("ld", f"x{j}a", RD[0]), ("ld", f"x{j}b", RD[0]), ("ld", f"c{j}", 12), ("ld", f"s{j}", 12),
                    ("rot_r", f"t{j}r", f"x{j}a", f"x{j}b", f"c{j}", f"s{j}"), ("rot_i", f"t{j}i", f"x{j}a", f"x{j}b", f"c{j}", f"s{j}")]
    else:
        ops = []
        for j in (1, 2, 3):
            ops += [("ld", f"x{j}r", RD[j]), ("ld", f"x{j}i", RD[j]), ("ld", f"c{j}", 12), ("ld", f"s{j}", 12),
                    ("rot_r", f"t{j}r", f"x{j}r", f"x{j}i", f"c{j}", f"s{j}"), ("rot_i", f"t{j}i", f"x{j}r", f"x{j}i", f"c{j}", f"s{j}")]
        ops += [("ld", "t0r", RD[0]), ("ld", "t0i", RD[0])]
    for q in "ri":
        ops += [("add", "a" + q, "t0" + q, "t2" + q), ("sub", "b" + q, "t0" + q, "t2" + q),
                ("add", "c" + q, "t1" + q, "t3" + q), ("sub", "d" + q, "t1" + q, "t3" + q)]
    ops += [("add", "o0r", "ar", "cr"), ("add", "o0i", "ai", "ci"), ("add", "o1r", "br", "di"), ("sub", "o1i", "bi", "dr"),
            ("sub", "o2r", "ar", "cr"), ("sub", "o2i", "ai", "ci"), ("sub", "o3r", "br", "di"), ("add", "o3i", "bi", "dr")]
    for j in range(4):
        ops += [("st", f"o{j}r", WR[0 if code == 1 else j]), ("st", f"o{j}i", WR[0 if code == 1 else j])]
    return ops


def order_of(N2):
    N4 = N2 // 2
    order = [0] * N4
    for i, pos in enumerate(digit_reverse(N4, radices(N4))):
        order[pos] = i
    return order


def arrange(coefs, order):
    N2 = len(coefs)
    out = []
    for i in order:
        out += [coefs[2 * i] & M, coefs[N2 - 1 - 2 * i] & M]
    return out


def tables(N2, at, win_at, overlap=OVERLAP):
    """The Y words of a size: (descriptor address, {address: [words]}, end address). Layout: the passes' twiddle
    streams, the pre-rotation stream, the trig table, the descriptor. overlap: the windowed stretch between two
    transforms (CELT: 120; Vorbis: half the smaller of the two blocks, up to N2 itself)."""
    N4 = N2 // 2
    st = stages(N4)
    stream = []
    offs = []
    for code, p, m, groups in st:
        offs.append(len(stream))
        stream += [] if code == 1 else twiddles(p, m)
    t = trig(2 * N2)
    order = order_of(N2)
    pre = []
    for pos in range(N4):
        pre += [q15(t[order[pos]]), q15(t[N4 + order[pos]])]
    trig_words = [q15(v) for v in t]
    a_tw, a_pre, a_trig = at, at + len(stream), at + len(stream) + len(pre)
    a_desc = a_trig + len(trig_words)
    desc = [len(st)]
    for (code, p, m, groups), o in zip(st, offs):
        # the first pass of four: its butterflies are counted as one group's; its stream is the pre-rotation's
        desc += [code, groups, 1, a_pre, 0, 0] if code == 1 else [code, m, groups, a_tw + o, 2 * m, 2 * (p - 1) * m]
    desc += [N4 // 2, a_trig, a_trig + N4, a_trig + N4 - 1, a_trig + N2 - 1, N2 - 2, overlap // 2, overlap // 2 + N2 - 1,
             win_at, overlap - 1, overlap // 2]
    return a_desc, {a_tw: stream, a_pre: pre, a_trig: trig_words, a_desc: desc, Y_K5: [q15(v) for v in K5_WORDS]}, a_desc + len(desc)


def handler(A, scratch):
    """The IMDCT operation's code; ends with a jump to `next`. a3 is the list."""
    A.label("h_IMDCT")
    A.aldy(7, 3)
    A.amov(9, 7)                              # the descriptor
    A.pldy(12, 3)                             # data base
    A.pldy(13, 3)                             # output base
    A.aldy(7, 3)
    A.amov(8, 7)                              # blocks
    A.tldy(8, 3)
    A.tldy(9, 3)
    A.label("mdct_blk")
    A.amov(6, 9)
    # the passes; the first one does the pre-rotation as well, in place
    A.aldy(7, 6)
    A.amov(10, 7)
    A.label("mdct_pass")
    A.by(1, 6, sel=5)                         # radix
    A.aldy(7, 6)
    A.amov(11, 7)                             # butterflies per group
    A.aldy(2, 6)                              # groups
    A.aldy(5, 6)                              # this pass's twiddles
    A.tldy(6, 6)                              # between legs
    A.tldy(7, 6)                              # to the next group
    A.pstep(3, 12)
    A.pstep(2, 12)
    for j in range(1, 5):
        A.pstep(RD[j], RD[j - 1])
        A.pstep(RD[j], RD[j], 2, 6)
        A.pstep(WR[j], RD[j])
    A.pimm(14, scratch)
    A.pimm(15, scratch)
    for p in (1, 2, 3, 4):
        A.addi(1, 1, -1)
        A.tst(3, 1, 4)
        A.brs(3, f"mdct_r{p}")
    for p in (5, 4, 3, 2, 1):
        A.label(f"mdct_r{p}")
        A.amov(4, 5)
        A.amov(1, 11)
        if p == 3:
            A.ldi(H3, q15(math.sin(2 * math.pi / 3)))
            A.shl(H3, H3, 8)
        kernel.kloop(A, f"mdct_b{p}", in_y(butterfly(p)), pre={"h": H3} if p == 3 else None)
        legs = 1 if p == 1 else p
        for q in RD[:legs] + WR[:legs]:
            A.pstep(q, q, 2, 7)
        A.cnt(2, 5)
        A.brc(5, f"mdct_r{p}")
        if p != 1:
            A.jmp("mdct_pass_end")
    A.label("mdct_pass_end")
    A.cnt(10, 5)
    A.brc(5, "mdct_pass")
    # post-rotation: from both ends of the spectrum to both ends of the output
    A.aldy(1, 6)
    A.aldy(4, 6)
    A.aldy(5, 6)
    A.aldy(7, 6)
    A.aldy(2, 6)
    A.tldy(5, 6)
    A.pstep(3, 12)
    A.pstep(5, 12)
    A.pstep(5, 5, 2, 5)
    A.tldy(5, 6)
    A.pstep(2, 13)
    A.pstep(2, 2, 2, 5)
    A.tldy(5, 6)
    A.pstep(4, 13)
    A.pstep(4, 4, 2, 5)
    A.timm(3, -4)
    kernel.kloop(A, "mdct_post", POST)
    # the windowed mirror over the overlap
    A.aldy(4, 6)
    A.tldy(5, 6)
    A.pstep(3, 13)
    A.pstep(2, 13)
    A.pstep(5, 13)
    A.pstep(5, 5, 2, 5)
    A.pstep(4, 5)
    A.timm(4, -2)
    A.aldy(1, 6)                              # half the overlap: the mirror's pairs
    kernel.kloop(A, "mdct_tdac", TDAC)
    A.pstep(12, 12, 2, 8)
    A.pstep(13, 13, 2, 9)
    A.cnt(8, 5)
    A.brc(5, "mdct_blk")
    A.jmp("next")
