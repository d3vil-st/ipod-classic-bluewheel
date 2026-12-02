# SPDX-License-Identifier: GPL-3.0-or-later
"""The band stage of the Opus (CELT) program: an interpreter of a frame's operation list. The list is a stream of
16-bit words in Y - absolute X addresses, counts and coefficients worked out from the parser's integers - written by
the parser (the joined program).

Number formats: spectrum (unit-norm bands) Q22; folding buffer Q18 (it holds sqrt(N) x spectrum / 16 x 16);
coefficients arrive as Q15 words and are used as Q23 fractions (the Y load shifts them by 8).
"""
from . import pvq
from ..common import STATUS, loop, quads
from ...asm import Asm

# --- memory ---------------------------------------------------------------------------------------------------------
XB, NORM, TMP = 0x0040, 0x07C0, 0x0CA0        # spectrum (2 x 960), folding buffer (2 x 624), scratch (176 + 16)
SCR = TMP + 176                               # scratch words: the noise generator's state (low 24 bits, high 8)
# the operation list; constants and a scratch word (above the tables, below OSOS's parameter page at 0x3f80: the
# firmware clears Y[0x40..0x7f] when it sets a track up)
Y_LIST, Y_CONST, Y_SCR = 0x1080, 0x3F20, 0x3F60
# the pulse decoder's table: 15 row bases, then 1,272 entries of two words (after the list's 4,576 words: the
# longest list seen is 4,000, at the highest bitrate an encoder makes)
Y_PVQ = 0x2260
PVQ_ROWS, PVQ_TABLE = pvq.y_words(Y_PVQ + 16)
Y_PVQ_END = Y_PVQ + 16 + len(PVQ_TABLE)
ORDERY = {2: [1, 0], 4: [3, 0, 2, 1], 8: [7, 0, 4, 3, 6, 1, 5, 2], 16: [15, 0, 8, 7, 12, 3, 11, 4, 14, 1, 9, 6, 13, 2, 10, 5]}
# constants in Y: sqrt(1/2) (Q15); the orders of the Hadamard (de)interleave by stride, and the plain order
CONSTS = [23170] + list(range(16)) + ORDERY[2] + ORDERY[4] + ORDERY[8] + ORDERY[16]
ORDTAB = {0: Y_CONST + 1, 2: Y_CONST + 17, 4: Y_CONST + 19, 8: Y_CONST + 23, 16: Y_CONST + 31}

# the band stage's operations, in the order of use: the dispatch is a chain of tests, three instructions a place
OPS = ["PVQ", "PVQS", "EXPROT", "SCALE", "MERGE", "HAAR", "INTL", "DEINT", "ZERO", "COPY", "LIN2", "SET", "NEG", "HALFSUM", "RENORM",
       "NOISE", "FOLD", "ANTI", "SEED", "END"]


# --- the program ----------------------------------------------------------------------------------------------------
# a3 = the list; a1 / a2 = loop counters; c4 / c5 = their flags; c3 = dispatch
def ld24(A, r, tmp):
    """r <- a 24-bit constant from two list words (high 8 bits, low 16)."""
    A.by(r, 3, sel=3)
    A.shl(r, r, 8)
    A.by(tmp, 3, sel=5)
    A.or_(r, r, tmp)


def rsqrt(A, e, y, k, tag, t1=1, t2=2, c16=8):
    """Reciprocal square root of r_e (an energy, Q19, > 0): y <- 1 / (4 sqrt(m)) (Q23) and k <- the shift that
    normalises a sample (m = e << n2 with n2 the even normalisation count, k = n2 / 2 - 2): a sample s of a vector
    of that energy becomes ((s << k) * y) << 2. r_e ends as m. Uses r_t1, r_t2, r_c16."""
    A.signbits(k, e)
    A.sar(k, k, 1)
    A.shl(k, k, 1)                            # n2
    A.shift(e, e, k, "arith")                 # m
    A.sar(k, k, 1)
    A.addi(k, k, -2)
    newton(A, e, y, t1, t2, c16)


def newton(A, e, y, t1=1, t2=2, c16=8):
    """y <- 1 / (4 sqrt(m)) (Q23) for m = r_e in [1/4, 1) (Q23)."""
    A.ldi(t1, 0x2AAB)                         # the line 0.5516 - m / 3 to start from
    A.shl(t1, t1, 8)
    A.mac(t2, e, t1, 0x14)
    A.ldi(y, 0x469B)
    A.shl(y, y, 8)
    A.sub(y, y, t2)
    A.ldi(c16, 0x0800)
    A.shl(c16, c16, 8)                        # 1 / 16
    for _ in range(4):                        # Newton: y <- y + 8 y (1 / 16 - m y^2)
        A.mac(t1, y, y, 0x14)
        A.mac(t1, t1, e, 0x14)
        A.sub(t1, c16, t1)
        A.mac(t1, t1, y, 0x14)
        A.shl(t1, t1, 3)
        A.add_(y, y, t1)


def build(more=None, playback=False, parse_flag=None, ops=None):
    """The interpreter of `ops` (OPS when not given: the band stage alone). `more(A)` adds the handlers of the
    operations a caller's `ops` has beyond those (before END). playback: the form
    the firmware loads in place of the iPod's AAC program - entry 0 runs the list, entry 4 (a start without input)
    only stops; the status word is set and each start ends with the stop OSOS waits for. parse_flag: the Y word
    that, when not 0, sends a start to the label "parse" first (the parser on SM1, which writes the list and comes
    back to "render")."""
    ops = OPS if ops is None else ops
    A = Asm()
    if playback:
        A.jmp("frame")
        A.nop()
        assert A.layout()[1] == 4             # the second entry's place
        A.jmp("h_END")
        A.label("frame")
        A.aptr(4, STATUS)
        A.ldi(2, 1)
        A.sty(2, 4)
        if parse_flag is not None:
            A.aptr(4, parse_flag)
            A.by(1, 4, sel=5, astep=0)
            A.tst(3, 1, 5)
            A.endnop()                         # (the parser lies in other pages of program memory)
            A.brs(3, "parse")
            A.label("render")
        A.pimm(3, TMP)                         # the bundles' idle load goes through p3: a mapped address from the start
    A.aptr(3, Y_LIST)
    A.label("next")
    A.by(1, 3, sel=5)
    A.tst(3, 1, 4)
    for i, name in enumerate(ops):
        last = i == len(ops) - 1
        if last:
            A.brs(3 if i % 2 == 0 else 5, "h_" + name)
        else:
            A.brs(3 if i % 2 == 0 else 5, "h_" + name, slots=False)
            A.addi(1, 1, -1)
            A.tst(5 if i % 2 == 0 else 3, 1, 4)
    A.jmp("h_END")

    # PVQ x, N | K << 8, index (low, high 16 bits), gain: the pulse vector of that index
    # (libopus's cwrsi) decoded dimension by dimension, then scaled to norm `gain`. PVQS: the same without the
    # index's high word, which is 0.
    # The index and the table's entries are 32-bit numbers in two registers: the low 16 bits shifted up by 8 (so the
    # 24-bit ALU wraps as 16 bits do and its carry is the borrow) and the high 16 bits plain. r10 : r11 = the index,
    # r2 : r3 = an entry, r12 = k, r13 = n, r8 = 2 n, r9 = k at the dimension's start, r14 = the sum of squares;
    # a2 counts the dimensions above two, a4 walks the row bases with n, a5 with k in the column search, a6 / a7 walk
    # rows k and k + 1 down their columns (an entry is read high half, then low, the address stepping down: a read
    # leaves the walker at the same row's entry one column lower - the next dimension's when no pulse is found);
    # c6 = the dimension's sign.
    def read(walker):
        A.by(3, walker, sel=5, astep=4)
        A.by(2, walker, sel=3, astep=4)

    def compare(low=2):
        """c5 <- (entry > index); r5 = the high half of index - entry, plus one."""
        A.cmp(3, 10, low, 2, code=0x0D, func=0, b23=1)    # no borrow from the low halves
        A.aluf(5, 11, 3, 0x3F, 3, func=0, b23=1)
        A.tst(5, 5, 3)

    def commit(flag=None, low=2):
        """index <- index - entry (if c_flag), after compare()."""
        if flag is None:
            A.sub(10, 10, low)
            A.addi(11, 5, -1)
        else:
            A.sub(4, 10, 2)
            A.aluf(10, 4, 10, 0x23, flag, func=1)
            A.addi(5, 5, -1)
            A.aluf(11, 5, 11, 0x23, flag, func=1)

    def signed(src_k):
        """r1 <- (k0 - k), negative when c6."""
        A.sub(1, 9, src_k)
        A.aluf(1, 1, 1, 0x23, 6, func=3)

    def emit_pulse():
        A.stx(1, 2)
        A.mac(0, 1, 1, 0x54, lo=7)
        A.add_(14, 14, 7)

    def column_search_from(k_reg):
        """a5 <- the row-base entry of k - 1: where the search down column n starts."""
        A.ldi(1, Y_PVQ - 1)
        A.add_(1, 1, k_reg)
        A.ar(5, 1)

    A.label("h_PVQS")
    A.pldy(2, 3)
    A.pstep(9, 2)
    A.by(13, 3, sel=5)
    A.jmp("pvq_go", slots=False)
    A.by(10, 3, sel=3)
    A.ldi(11, 0)
    A.label("h_PVQ")
    A.pldy(2, 3)
    A.pstep(9, 2)                             # x again for the scaling
    A.by(13, 3, sel=5)
    A.by(10, 3, sel=3)
    A.by(11, 3, sel=5)
    A.label("pvq_go")
    A.lsr(12, 13, 8)
    A.ldi(1, 0xFF)
    A.and_(13, 13, 1)
    A.mov(6, 13)                              # N again for the scaling
    A.ldi(1, Y_PVQ)
    A.add_(1, 1, 13)
    A.ar(4, 1)                                # the row base of n
    A.ldi(14, 0)
    A.shl(8, 13, 1)
    A.addi(1, 13, -2)
    A.ar(2, 1)                                # dimensions above two
    A.tst(4, 1, 3)
    A.brs(4, "pvq_two")
    A.label("pvq_dim")
    A.cmp(4, 12, 13, 1)
    A.brs(4, "pvq_md_enter", slots=False)
    A.ldi(1, Y_PVQ)                           # (the delay slots: the first two instructions over there)
    A.add_(1, 1, 12)
    # k >= n: row n (n is small). Sign from U(n, k + 1), then the count along the row or down the column
    A.label("pvq_kn")
    A.by(7, 4, sel=5, astep=4)                # the row's base; the row walker to n - 1
    A.shl(1, 12, 1)
    A.add_(1, 1, 7)
    A.addi(1, 1, 2)
    A.ar(1, 1)
    read(1)                                   # U(n, k + 1); a1 is at U(n, k) now
    compare()
    A.tst(6, 5, 0)
    commit(6)
    A.mov(9, 12)
    A.add_(4, 7, 8)
    A.ar(5, 4)
    read(5)                                   # U(n, n)
    compare()
    A.brc(5, "pvq_rw", slots=False)
    A.by(3, 1, sel=5, astep=4)                # (the delay slots: U(n, k)'s high half, for the walk along the row;
    A.nop()                                   # the other way reads anew)
    A.mov(12, 13)                             # the count is below n: down column n from row n - 1
    column_search_from(12)
    A.jmp("pvq_walk")
    A.label("pvq_rw")                         # along row n: U(n, k), U(n, k - 1), ... (k one too low on leaving); an
    A.by(2, 1, sel=3, astep=4)                # entry's high half is read in the delay slot before (r3 is not wanted
    compare()                                 # after the walk)
    A.brs(5, "pvq_rw", slots=False)
    A.addi(12, 12, -1)
    A.by(3, 1, sel=5, astep=4)
    A.addi(12, 12, 1)
    A.jmp("pvq_found")
    A.label("pvq_md_enter")                   # k < n: the walkers to (k, n) and (k + 1, n)
    A.ar(5, 1)
    A.by(1, 5, sel=5, astep=2)
    A.by(7, 5, sel=5, astep=0)
    A.add_(1, 1, 8)
    A.add_(7, 7, 8)
    A.ar(6, 1)
    A.ar(7, 7)
    read(7)
    # a pulse here only if not U(k, n) <= index < U(k + 1, n). The branches' delay slots carry what comes next:
    # U(k, n) into r3 : r4 (r2 is still wanted where the first branch goes), the next dimension's U(k + 1, n)
    A.label("pvq_md")
    A.astep(4, -1)
    compare()
    A.brc(5, "pvq_neg", slots=False)
    A.by(3, 6, sel=5, astep=4)
    A.by(4, 6, sel=3, astep=4)
    compare(4)
    A.brs(5, "pvq_pos", slots=False)
    A.ldi(1, 0)
    A.nop()
    commit(low=4)                             # none
    A.stx(1, 2)
    A.addi(13, 13, -1)
    A.cnt(2, 4)
    A.brs(4, "pvq_two", slots=False)
    A.cmp(3, 12, 13, 1)
    A.addi(8, 8, -2)
    A.brs(3, "pvq_md", slots=False)
    read(7)
    A.jmp("pvq_kn")
    A.label("pvq_neg")                        # index >= U(k + 1, n): negative pulses, index -= U(k + 1, n)
    commit()
    A.tst(6, 13, 0)
    A.jmp("pvq_walk0")
    A.label("pvq_pos")
    A.tst(6, 13, 1)
    A.label("pvq_walk0")
    A.mov(9, 12)
    column_search_from(12)
    A.label("pvq_walk")                       # down column n: U(k - 1, n), U(k - 2, n), ... until one fits
    A.by(1, 5, sel=5, astep=4)
    A.add_(1, 1, 8)
    A.ar(1, 1)
    read(1)
    compare()
    A.brs(5, "pvq_walk", slots=False)
    A.addi(12, 12, -1)
    A.nop()
    A.label("pvq_found")
    commit()
    signed(12)
    emit_pulse()
    A.cnt(2, 4)
    A.brc(4, "pvq_dim", slots=False)
    A.addi(13, 13, -1)
    A.addi(8, 8, -2)
    A.label("pvq_two")                        # the last two dimensions: plain arithmetic (the index is small now)
    A.lsr(10, 10, 8)
    A.shl(1, 12, 1)
    A.addi(1, 1, 1)
    A.sub(4, 10, 1)
    A.tst(6, 4, 2)
    A.aluf(10, 4, 10, 0x23, 6, func=1)
    A.mov(9, 12)
    A.addi(1, 10, 1)
    A.sar(12, 1, 1)
    A.tst(4, 12, 4)
    A.brs(4, "pvq_two0")
    A.shl(1, 12, 1)
    A.addi(1, 1, -1)
    A.sub(10, 10, 1)
    A.label("pvq_two0")
    signed(12)
    emit_pulse()
    A.tst(6, 10, 5)
    A.aluf(1, 12, 12, 0x23, 6, func=3)
    emit_pulse()
    # the vector to norm `gain`: 1 / sqrt(sum of squares) with the shift that makes the sum m in [1/4, 1)
    A.signbits(1, 14)
    A.ldi(7, 1)
    A.and_(7, 1, 7)
    A.addi(1, 1, -1)
    A.add_(1, 1, 7)                           # an odd shift: the sum becomes m * 2^(2 h)
    A.shift(12, 14, 1, "arith")
    A.ldi(7, 23)
    A.sub(7, 7, 1)
    A.sar(7, 7, 1)                            # h
    A.ldi(9, 22)
    A.sub(9, 9, 7)                            # a pulse is below 2^h: shifted by 22 - h it fills the word
    newton(A, 12, 13)
    A.by(10, 3, sel=3)
    A.mac(10, 10, 13, 0x14)
    A.pstep(3, 9)
    A.pstep(2, 9)
    A.ar(1, 6)
    loop(A, "pvq_scale", lambda: (A.ldx(2, 3), A.shift(2, 2, 9, "arith"), A.mac(2, 2, 10, 0x14)),
         lambda: (A.shl(2, 2, 2, sat=True), A.stx(2, 2)))
    A.jmp("next")

    # SCALE dst, src, n, c: dst[i] <- c * src[i]
    A.label("h_SCALE")
    A.pldy(2, 3)
    A.pldy(3, 3)
    A.aldy(1, 3)
    A.by(10, 3, sel=3)
    loop(A, "scale", lambda: A.ldx(2, 3), lambda: (A.mac(4, 2, 10, 0x14), A.stx(4, 2)))
    A.jmp("next")

    # HAAR p, q, outer, inner, stride: (a, b) <- ((a + b), (a - b)) * sqrt(1/2) over pairs `stride` apart
    A.label("h_HAAR")
    A.pldy(3, 3)
    A.pstep(2, 3)
    A.by(9, 3, sel=5, astep=0)                # the stride: a count and a pointer step
    A.tldy(5, 3)
    A.ar(5, 9)
    A.pstep(5, 3)
    A.pstep(5, 5, 2, 5)
    A.pstep(4, 5)
    A.aldy(2, 3)
    A.aptr(6, Y_CONST)
    A.by(10, 6, sel=3)
    A.label("haar_o")
    A.amov(1, 5)

    def haar_body():
        A.ldx(2, 3)
        A.ldx(4, 5)
        A.add_(5, 2, 4)
        A.sub(7, 2, 4)
        A.mac(5, 5, 10, 0x14)
        A.mac(7, 7, 10, 0x14)
    loop(A, "haar_i", haar_body, lambda: (A.stx(5, 2), A.stx(7, 4)))
    for p in (3, 2, 5, 4):
        A.pstep(p, p, 2, 5)
    A.cnt(2, 5)
    A.brc(5, "haar_o")
    A.jmp("next")

    # MERGE x, y, n, mid, x, y, n: mid / side back to left / right with the energies made equal
    A.label("h_MERGE")
    A.pldy(3, 3)
    A.pstep(9, 3)                             # x, y and n again for the second pass
    A.pldy(5, 3)
    A.pstep(11, 5)
    A.by(9, 3, sel=5)
    A.ar(1, 9)
    A.by(10, 3, sel=3)
    for r in (12, 13, 14, 15):
        A.ldi(r, 0)
    loop(A, "merge_s", lambda: (A.ldx(2, 3), A.ldx(4, 5)),
         lambda: (A.mac(12, 2, 4, 0x0D, acchi=12, acclo=13, lo=13), A.mac(14, 4, 4, 0x0D, acchi=14, acclo=15, lo=15)))
    A.mac(5, 10, 12, 0x14)                    # mid * <x, y>, Q21
    A.sar(7, 10, 1)
    A.mac(7, 7, 7, 0x14)                      # (mid / 2)^2, Q21
    A.sar(14, 14, 2)                          # the side's energy, Q19
    A.sar(7, 7, 2)
    A.add_(7, 7, 14)
    A.sar(5, 5, 1)                            # 2 * mid * <x, y>, Q19
    A.sub(11, 7, 5)                           # El
    A.add_(12, 7, 5)                          # Er
    A.pstep(3, 9)
    A.pstep(2, 9)
    A.pstep(5, 11)
    A.pstep(4, 11)
    A.ar(1, 9)
    A.ldi(1, 315)                             # 6e-4, Q19
    A.cmp(3, 11, 1, 1)
    A.brs(3, "merge_copy")
    A.cmp(3, 12, 1, 1)
    A.brs(3, "merge_copy")
    rsqrt(A, 11, 13, 14, "l")
    rsqrt(A, 12, 15, 11, "r")

    def merge_body():
        A.ldx(2, 3)
        A.ldx(4, 5)
        A.mac(2, 2, 10, 0x14)                 # l = mid * x
        A.sub(5, 2, 4)
        A.add_(7, 2, 4)
        A.shift(5, 5, 14)
        A.shift(7, 7, 11)
        A.mac(5, 5, 13, 0x14)
        A.mac(7, 7, 15, 0x14)
        A.shl(5, 5, 2, sat=True)
        A.shl(7, 7, 2, sat=True)
    loop(A, "merge_o", merge_body, lambda: (A.stx(5, 2), A.stx(7, 4)))
    A.jmp("next")
    A.label("merge_copy")
    loop(A, "merge_c", lambda: A.ldx(2, 3), lambda: (A.stx(2, 4), A.nop()))
    A.jmp("next")

    # EXPROT x, n, blocks, passes, then per pass: stride, -stride, nF, nB + 1, c, s
    A.label("h_EXPROT")
    A.pldy(7, 3)
    A.tldy(5, 3)
    A.aldy(2, 3)
    A.aldy(5, 3)
    A.amov(6, 3)
    A.label("rot_blk")
    A.amov(3, 6)
    A.amov(4, 5)
    A.label("rot_pass")
    A.tldy(6, 3)
    A.tldy(7, 3)
    A.aldy(1, 3)
    A.aldy(7, 3)
    A.by(10, 3, sel=3)
    A.by(11, 3, sel=3)
    A.pstep(3, 7)
    A.pstep(2, 7)
    A.pstep(5, 7)
    A.pstep(5, 5, 2, 6)
    A.pstep(4, 5)

    def rot_math():
        A.bx(3, 0, mul=(9, 4, 10))
        A.mac(5, 11, 2, 0x1D, acchi=9, acclo=6)      # c x2 + s x1
        A.bx(3, 0, mul=(9, 2, 10))
        A.mac(7, 11, 4, 0x1F, acchi=9, acclo=6)      # c x1 - s x2
    # (x2 of the next element rides in a product's bundle: nothing has written it yet; x1 can be the word the
    # pass before stored, so it is loaded after the stores)
    A.ldx(4, 5)
    loop(A, "rot_f", lambda: (A.ldx(2, 3), A.bx(3, 0, mul=(9, 2, 10)), A.mac(7, 11, 4, 0x1F, acchi=9, acclo=6),
                              A.bx(5, 4, mul=(9, 4, 10), step=(5, 5)), A.mac(5, 11, 2, 0x1D, acchi=9, acclo=6)),
         lambda: (A.stx(7, 2), A.stx(5, 4)))
    A.cnt(7, 5)
    A.brs(5, "rot_skip")
    A.pstep(5, 3, 1)
    A.pstep(4, 5)
    A.pstep(3, 5)
    A.pstep(3, 3, 2, 7)
    A.pstep(2, 3)

    def rot_back():
        A.bx(3, 2)
        A.bx(5, 4)
        rot_math()
        A.stx(7, 2, step=1)
        A.stx(5, 4, step=1)
    loop(A, "rot_b", rot_back, lambda: (A.pstep(3, 3, 1), A.pstep(5, 5, 1)), counter=7)
    A.label("rot_skip")
    A.cnt(4, 5)
    A.brc(5, "rot_pass")
    A.pstep(7, 7, 2, 5)
    A.cnt(2, 5)
    A.brc(5, "rot_blk")
    A.jmp("next")

    # ZERO x, n
    A.label("h_ZERO")
    A.pldy(2, 3)
    quads(A, "zero", lambda: A.ldi(2, 0), lambda: None, lambda: (A.stx(2, 2), A.nop()),
          lambda: (A.stx(2, 2), A.stx(2, 2)), lambda: (A.stx(2, 2), A.stx(2, 2)))
    A.jmp("next")

    # COPY dst, src, n
    A.label("h_COPY")
    A.pldy(2, 3)
    A.pldy(3, 3)
    quads(A, "copy", lambda: None, lambda: A.ldx(2, 3), lambda: (A.stx(2, 2), A.nop()),
          lambda: (A.ldx(2, 3), A.ldx(7, 3), A.stx(2, 2), A.stx(7, 2), A.ldx(2, 3), A.ldx(7, 3)), lambda: (A.stx(2, 2), A.stx(7, 2)))
    A.jmp("next")

    # LIN2 src, xdst, ydst, 8 coefficients: four outputs, each a combination of the pair at src
    A.label("h_LIN2")
    A.pldy(3, 3)
    A.pldy(2, 3)
    A.pldy(4, 3)
    A.ldx(2, 3)
    A.ldx(4, 3)
    for ptr in (2, 2, 4, 4):
        A.by(10, 3, sel=3)
        A.by(11, 3, sel=3)
        A.bx(3, 0, mul=(9, 2, 10))
        A.mac(5, 11, 4, 0x1D, acchi=9, acclo=6)
        A.stx(5, ptr)
    A.jmp("next")

    # SET x, value (24 bits)
    A.label("h_SET")
    A.pldy(2, 3)
    ld24(A, 10, 2)
    A.stx(10, 2)
    A.jmp("next")

    # NEG x, n
    A.label("h_NEG")
    A.pldy(3, 3)
    A.pstep(2, 3)
    A.aldy(1, 3)
    loop(A, "neg", lambda: A.ldx(2, 3), lambda: (A.neg(2, 2), A.stx(2, 2)))
    A.jmp("next")

    # HALFSUM a, b, n: a <- (a + b) / 2
    A.label("h_HALFSUM")
    A.pldy(3, 3)
    A.pstep(2, 3)
    A.pldy(5, 3)
    A.aldy(1, 3)
    loop(A, "halfsum", lambda: (A.ldx(2, 3), A.ldx(4, 5)), lambda: (A.alu(2, 2, 4, 0x03, 1, 0, 0), A.stx(2, 2)))
    A.jmp("next")

    # DEINT / INTL x, stride, stride, N0, N0, order table, x, total: through TMP, then back
    def target(base_reg):
        """p <- base + order[i] * N0 through the scratch word in Y (r10 = N0, a6 = the order table)."""
        A.by(2, 6, sel=5)
        A.mac(0, 2, 10, 0x44, lo=4)
        A.add_(4, 4, base_reg)
        A.aptr(7, Y_SCR)
        A.sty(4, 7)
        A.aptr(7, Y_SCR)

    def perm_head(seq_from_list):
        A.by(11, 3, sel=5, astep=0)           # x as a number (the ordered side's base) and as a pointer
        A.pldy(9, 3)
        if seq_from_list:
            A.pstep(7, 9)                     # the sequential side walks x
            A.ldi(11, TMP)
        else:
            A.pimm(7, TMP)
        A.by(8, 3, sel=5, astep=0)            # the stride: a pointer step and the segment count
        A.tldy(5, 3)
        A.ar(2, 8)
        A.by(10, 3, sel=5)
        A.ar(5, 10)
        A.aldy(6, 3)

    def perm_tail(tag):
        A.pimm(3, TMP)
        A.pstep(2, 9)
        A.mac(0, 10, 8, 0x44, lo=4)
        A.ar(1, 4)
        loop(A, tag + "_back", lambda: A.ldx(2, 3), lambda: (A.stx(2, 2), A.nop()))
        A.jmp("next")

    A.label("h_DEINT")                        # TMP[order[i] * N0 + j] <- x[j * stride + i]
    perm_head(True)
    A.label("deint_seg")
    A.pstep(3, 7)
    A.pstep(7, 7, 0)
    target(11)
    A.pldy(2, 7, step=False)
    A.amov(1, 5)
    loop(A, "deint_el", lambda: (A.bx(3, 2), A.pstep(3, 3, 2, 5)), lambda: (A.stx(2, 2), A.nop()))
    A.cnt(2, 5)
    A.brc(5, "deint_seg")
    perm_tail("deint")

    A.label("h_INTL")                         # TMP[j * stride + i] <- x[order[i] * N0 + j]
    perm_head(False)
    A.label("intl_seg")
    A.pstep(2, 7)
    A.pstep(7, 7, 0)
    target(11)
    A.pldy(3, 7, step=False)
    A.amov(1, 5)
    loop(A, "intl_el", lambda: (A.ldx(2, 3), A.stx(2, 2, step=5)), lambda: (A.pstep(2, 2, 2, 5), A.nop()))
    A.cnt(2, 5)
    A.brc(5, "intl_seg")
    perm_tail("intl")

    # the noise generator: seed <- 1664525 seed + 1013904223 (32 bits: r12 = low 24, r13 = high 8)
    def lcg_load():
        A.pimm(7, SCR)
        A.ldx(12, 7)
        A.ldx(13, 7)
        A.ldi(10, 0x1966)
        A.shl(10, 10, 8)
        A.ldi(3, 0x0D)
        A.or_(10, 10, 3)
        A.ldi(11, 0x6EF3)
        A.shl(11, 11, 8)
        A.ldi(3, 0x5F)
        A.or_(11, 11, 3)
        A.ldi(14, 0x3C)
        A.ldi(15, 0xFF)

    def lcg_step():
        A.mac(3, 12, 10, 0x44, lo=4)
        A.cmp(5, 4, 11, 1, code=0x0D, func=0, b23=0)      # the carry of the low word
        A.add_(12, 4, 11)
        A.mac(0, 13, 10, 0x44, lo=5)
        A.add_(3, 3, 5)
        A.aluf(3, 3, 14, 0x3F, 5)
        A.and_(13, 3, 15)

    def lcg_save():
        A.pimm(6, SCR)
        A.stx(12, 6)
        A.stx(13, 6)

    def sign_value(d, neg):
        """r_d <- +v when the seed's bit 15 is set, -v when clear (r_neg = -v)."""
        A.shl(5, 12, 8)
        A.tst(5, 5, 1)
        A.aluf(d, neg, neg, 0x23, 5, func=3, b23=0)

    A.label("h_SEED")                         # SEED low 16, high 16
    A.by(2, 3, sel=5)
    A.by(4, 3, sel=5)
    A.ldi(5, 0xFF)
    A.and_(7, 4, 5)
    A.shl(7, 7, 8)
    A.shl(7, 7, 8)
    A.or_(2, 2, 7)
    A.lsr(4, 4, 8)
    A.pimm(2, SCR)
    A.stx(2, 2)
    A.stx(4, 2)
    A.jmp("next")

    A.label("h_NOISE")                        # NOISE x, n: the seed's top 12 bits, signed
    A.pldy(2, 3)
    A.aldy(1, 3)
    lcg_load()

    def noise_body():
        lcg_step()
        A.shl(5, 13, 8)
        A.shl(5, 5, 8)
        A.lsr(7, 12, 8)
        A.or_(5, 5, 7)
        A.sar(5, 5, 12)
    # (<< 6: 176 of them squared stay inside the 48-bit accumulator of the renormalisation that follows)
    loop(A, "noise", noise_body, lambda: (A.shl(5, 5, 6), A.stx(5, 2)))
    lcg_save()
    A.jmp("next")

    A.label("h_FOLD")                         # FOLD x, lowband, n: the folded band +- 1/256
    A.pldy(2, 3)
    A.pldy(3, 3)
    A.aldy(1, 3)
    lcg_load()
    A.ldi(8, 0x400)
    A.neg(8, 8)

    def fold_body():
        lcg_step()
        sign_value(7, 8)
        A.ldx(2, 3)
    loop(A, "fold", fold_body, lambda: (A.add_(2, 2, 7), A.stx(2, 2)))
    lcg_save()
    A.jmp("next")

    A.label("h_ANTI")                         # ANTI n, blocks, r, mask, x: +-r into the band's bins of every short
    A.by(2, 3, sel=5)                         # block whose mask bit is clear (blocks = the bins' stride)
    A.by(9, 3, sel=5, astep=0)
    A.tldy(5, 3)
    A.ar(2, 9)
    A.by(8, 3, sel=3)
    A.neg(8, 8)
    A.by(9, 3, sel=5)
    lcg_load()
    A.pldy(7, 3)
    A.label("anti_k")
    A.ldi(1, 1)
    A.and_(1, 9, 1)
    A.tst(4, 1, 5)
    A.lsr(9, 9, 1)
    A.brs(4, "anti_skip")
    A.pstep(2, 7)
    A.ar(1, 2)
    loop(A, "anti", lambda: (lcg_step(), sign_value(7, 8)), lambda: (A.stx(7, 2, step=5), A.pstep(2, 2, 2, 5)))
    A.label("anti_skip")
    A.pstep(7, 7, 0)
    A.cnt(2, 5)
    A.brc(5, "anti_k")
    lcg_save()
    A.jmp("next")

    A.label("h_RENORM")                       # RENORM x, n, gain: the vector to norm `gain`
    A.pldy(3, 3)
    A.pstep(9, 3)
    A.by(9, 3, sel=5)
    A.ar(1, 9)
    A.by(10, 3, sel=3)
    A.ldi(12, 0)
    A.ldi(13, 0)
    loop(A, "renorm_s", lambda: A.ldx(2, 3), lambda: (A.mac(12, 2, 2, 0x0D, acchi=12, acclo=13, lo=13), A.nop()))
    A.pstep(3, 9)
    A.pstep(2, 9)
    A.ar(1, 9)
    A.tst(3, 12, 4)
    A.brs(3, "renorm_lo")
    A.signbits(14, 12)                        # the energy's high word counts: T = its even normalisation shift
    A.sar(14, 14, 1)
    A.shl(14, 14, 1)
    A.shift(12, 12, 14, "arith")
    A.lsr(13, 13, 1)
    A.ldi(1, 23)
    A.sub(1, 1, 14)
    A.shiftr(13, 13, 1, "logical")
    A.or_(12, 12, 13)
    A.jmp("renorm_have")
    A.label("renorm_lo")                      # only the low word: T = 24 + its shift
    A.tst(3, 13, 4)
    A.brs(3, "next")
    A.lzc(14, 13)
    A.addi(14, 14, -1)
    A.sar(14, 14, 1)
    A.shl(14, 14, 1)
    A.shift(12, 13, 14, "logical")
    A.addi(14, 14, 12)
    A.addi(14, 14, 12)
    A.label("renorm_have")
    A.sar(14, 14, 1)
    A.addi(14, 14, -1)                        # the samples' shift: T / 2 - 1
    newton(A, 12, 13)

    def renorm_body():
        A.ldx(2, 3)
        A.shift(2, 2, 14)
        A.mac(2, 2, 13, 0x14)
        A.mac(2, 2, 10, 0x14)
    loop(A, "renorm_o", renorm_body, lambda: (A.shl(2, 2, 2, sat=True), A.stx(2, 2)))
    A.jmp("next")

    if more:
        more(A)
    A.label("h_END")
    if playback:
        A.stop()
    return A
