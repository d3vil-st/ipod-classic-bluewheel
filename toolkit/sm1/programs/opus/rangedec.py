# SPDX-License-Identifier: GPL-3.0-or-later
"""The Opus range decoder as DSP code: each primitive of libopus's entdec.c.

32-bit numbers (rng, val, ext) live in two registers: the high 16 bits plain, the low 16 bits shifted up by 8 (the
24-bit ALU then wraps as 16 bits do and its carry is the borrow; an integer product of that form by a 16-bit number
leaves the low half in the same form in the product's low word and the carry in its high word).
"""
from ...asm import Asm

# registers: the decoder's state
RH, RL, VH, VL, EH, EL, NB, EP = 10, 11, 12, 13, 14, 15, 8, 7      # rng, val, ext; nbits_total; raw bits taken
A_IN, A_T = 6, 7                              # a6: the byte read last (front); a7: a temporary address
Y_ENDW, Y_CORR, Y_ICDF, Y_RSEED, Y_PKT = 0x1080, 0x1088, 0x1090, 0x10B0, 0x1100
# reciprocal seeds: for a divisor d in [2^22, 2^23) by its top 7 bits, 2^45 / d to 8 bits (stored >> 8)
RSEED = [int((1 << 45) / ((i + 0.5) * 65536)) >> 8 for i in range(64, 128)]
RECIP = False
MEM = False                                   # the two bit counters in Y (Y_ENDW + 2: bits taken at the end, + 3: nbits_total)
                                              # instead of r7 / r8, which the compiled parser then keeps for its variables


XPKT = False                                  # the packet (and the tables ec_icdf is given) in X: Y_PKT is then an X
P_IN, P_T = 8, 9                              # address, read through p8 (the front) and p9; Y_ENDW + 4 passes an
                                              # address to a pointer


def y_ep():
    return Y_ENDW + 2


def ptr_from(A, r, p):
    """p <- the address in r (a pointer loads from Y, not from a register)."""
    A.aptr(A_T, Y_ENDW + 4)
    A.sty(r, A_T)
    A.aptr(A_T, Y_ENDW + 4)
    A.pldy(p, A_T)
CORR = [35733, 38967, 42495, 46340, 50535, 55109, 60097, 65535]


# --- the code ------------------------------------------------------------------------------------------------------
def cmp32(A, XH, XL, SH, SL, t, flag, cc, cf=3):
    """c_flag <- condition cc of t = high(X - S) + 1 (cc 3: X < S, cc 0: X >= S), X and S unsigned 32-bit."""
    A.cmp(cf, XL, SL, 2, code=0x0D, func=0, b23=1)         # no borrow from the low halves
    A.aluf(t, XH, SH, 0x3F, cf, func=0, b23=1)
    A.tst(flag, t, cc)


def sub32(A, XH, XL, SH, SL, cf=3):
    A.cmp(cf, XL, SL, 2, code=0x0D, func=0, b23=1)
    A.sub(XL, XL, SL)
    A.aluf(XH, XH, SH, 0x3F, cf, func=0, b23=1)
    A.addi(XH, XH, -1)


def shr32(A, dH, dL, XH, XL, cnt, t1, t2):
    """(dH, dL) <- (XH, XL) >> r_cnt (1 .. 15)."""
    A.ldi(t1, 24)
    A.sub(t1, t1, cnt)
    A.shift(t2, XH, t1, "logical")            # the bits that cross into the low half, at its top
    A.shiftr(dL, XL, cnt)
    A.lsr(dL, dL, 8)
    A.shl(dL, dL, 8)
    A.or_(dL, dL, t2)
    A.shiftr(dH, XH, cnt)


def mul32(A, dH, dL, XH, XL, m, t=9):
    """(dH, dL) <- (XH, XL) * r_m (16 bits; the product fits 32)."""
    A.mac(t, XL, m, 0x44, lo=dL)
    A.mac(0, XH, m, 0x44, lo=dH)
    A.add_(dH, dH, t)


def norm(A, tag):
    """ec_dec_normalize: while rng <= 2^23, a byte in. Uses r1 - r4 (and r6, a7 with the counters in memory)."""
    A.label(tag + "n")
    A.ldi(1, 0x80)
    A.cmp(3, RH, 1, 0)                        # rng's high half above 0x80: nothing to do
    A.brs(3, tag + "x", slots=False)
    A.cmp(4, RH, 1, 4)
    A.tst(5, RL, 5)
    A.brc(4, tag + "d", slots=False)          # below 0x80: a byte in
    if MEM:
        A.lsr(2, RL, 8)
        A.aptr(A_T, y_ep() + 1)
        A.brc(5, tag + "d")                   # 0x80 and a low half of 0: rng = 2^23, a byte in
        A.jmp(tag + "x")
        A.label(tag + "d")
        A.yld(6, A_T)
        A.addi(6, 6, 8)
        A.sty(6, A_T)
    else:
        A.addi(NB, NB, 8)                     # (harmless in the slots when the branch below leaves: undone there)
        A.lsr(2, RL, 8)
        A.brc(5, tag + "d2")                  # 0x80 and a low half of 0: rng = 2^23, a byte in
        A.addi(NB, NB, -8)
        A.jmp(tag + "x")
        A.label(tag + "d")
        A.label(tag + "d2")
    A.lsr(2, 2, 8)
    A.shl(RH, RH, 8)
    A.or_(RH, RH, 2)
    A.shl(RL, RL, 8)
    if XPKT:
        A.xl1(3, P_IN)                        # the byte before, the new byte
        A.pstep(P_IN, P_IN, 0)
        A.xl1(4, P_IN)
    else:
        A.by(3, A_IN, sel=5, astep=2)
        A.by(4, A_IN, sel=5, astep=0)
    A.shl(3, 3, 7)
    A.lsr(4, 4, 1)
    A.or_(3, 3, 4)
    A.alu(3, 3, 3, 0x1D, 0, 2, 0)             # ~
    A.ldi(4, 0xFF)
    A.and_(3, 3, 4)
    A.lsr(2, VL, 8)
    A.lsr(2, 2, 8)
    A.shl(VH, VH, 8)
    A.or_(VH, VH, 2)
    A.ldi(4, 0x7FFF)
    A.and_(VH, VH, 4)
    A.shl(VL, VL, 8)
    A.shl(3, 3, 8)
    A.jmp(tag + "n", slots=False)
    A.or_(VL, VL, 3)
    A.nop()
    A.label(tag + "x")


def step24(A, N, R, D, Q):
    """The divide step for a remainder and divisor of up to 23 bits (round divA): the dividend's next bit from the
    top of r_N."""
    A.tst(1, N, 1)
    A.aluf(R, R, R, 0x3F, 1, func=0, b23=0)
    A.shl(N, N, 1)
    A.cmp(2, R, D, 2, code=0x0D, func=0, b23=1)
    A.aluf(R, D, R, 0x23, 2, func=2, b23=1)
    A.aluf(Q, Q, Q, 0x3F, 2, func=0, b23=0)


def step32(A, N, RH_, RL_, DH, DL, Q, K, t):
    """The same with a 32-bit remainder and divisor in two registers each; r_K = 0x100."""
    A.tst(1, N, 1)
    A.cmp(2, RL_, RL_, 14, code=0x0D, func=0, b23=0)       # the carry out of the low half doubled
    A.add_(RL_, RL_, RL_)
    A.aluf(RL_, K, RL_, 0x23, 1, func=0, b23=0)
    A.aluf(RH_, RH_, RH_, 0x3F, 2, func=0, b23=0)
    A.shl(N, N, 1)
    cmp32(A, RH_, RL_, DH, DL, t, 4, 0)
    A.aluf(RL_, DL, RL_, 0x23, 4, func=2, b23=1)
    A.addi(t, t, -1)
    A.aluf(RH_, t, RH_, 0x23, 4, func=1, b23=0)
    A.aluf(Q, Q, Q, 0x3F, 4, func=0, b23=0)


def div_ext(A):
    """ext <- rng / r1 (ft, up to 16 bits): 32 quotient bits, the remainder in r3."""
    A.shl(2, RH, 8)
    A.ldi(3, 0)
    A.ldi(EH, 0)
    for _ in range(16):
        step24(A, 2, 3, 1, EH)
    A.mov(2, RL)
    A.ldi(EL, 0)
    for _ in range(16):
        step24(A, 2, 3, 1, EL)
    A.shl(EL, EL, 8)


def div_val(A, steps, tag, wide_apart=False):
    """r4 <- val / ext, a quotient of `steps` bits (9 when ft <= 256, else 16; then ft <= 2^15). Uses r2 - r6, r9."""
    if steps == 16:
        # ft > 256: 2^8 <= ext < 2^23
        A.shl(5, EH, 8)
        A.shl(5, 5, 8)
        quotient_recip(A, 2)
        return
    A.ldi(6, 0x80)
    A.cmp(5, EH, 6, 2)                        # ext >= 2^23: the two-register form
    A.brs(5, tag + "w", slots=False)
    A.shl(5, EH, 8)                           # (the delay slots: both ways go on with these)
    A.shl(5, 5, 8)
    quotient_recip(A, 1)
    if wide_apart:
        A.label(tag + "e")                    # (the caller places quotient_wide(A, tag + "e") at tag + "w")
        return
    A.jmp(tag + "e")
    A.label(tag + "w")
    quotient_wide(A)
    A.label(tag + "e")


def quotient_wide(A, back=None):
    """r4 <- val / ext for ext >= 2^23 (ft <= 256: the quotient below 2^8). The reciprocal of e = (ext >> 8) + 1
    (above ext / 2^8) shifted to bit 22 (k = 0 .. 7), from the seed and one Newton step, below 2^45 / (e << k); the
    quotient (val >> 7) x >> (46 - k), low by at most 1; one correction on the remainder in 32 bits. Uses r2,
    r3, r5, r6, r9, a7, c2, c3. back: a jump there with the last two instructions in its delay slots."""
    A.shl(5, EH, 8)
    A.lsr(9, EL, 15)
    A.lsr(9, 9, 1)
    A.or_(5, 5, 9)                            # ext >> 8
    A.lzc(2, 5)
    A.addi(2, 2, -1)                          # k
    A.shift(3, 5, 2, "logical")
    A.lsr(4, 3, 15)
    A.lsr(4, 4, 1)
    A.ldi(6, Y_RSEED - 64)
    A.add_(4, 4, 6)
    A.ar(A_T, 4)
    A.by(4, A_T, sel=3, astep=0)              # x
    A.addi(9, 5, 1)
    A.shift(3, 9, 2, "logical")               # e << k
    A.ldi(6, 0x4000)
    A.shl(6, 6, 8)
    A.addi(6, 6, -1)                          # 2^22 - 1
    A.mac(9, 3, 4, 0x44)
    A.sub(9, 6, 9)
    A.mac(2, 4, 9, 0x44, lo=9)
    A.shl(2, 2, 3)
    A.lsr(9, 9, 15)
    A.lsr(9, 9, 6)
    A.or_(4, 2, 9)                            # x (2 - (e << k) x / 2^45)
    A.shl(9, VH, 9)
    A.lsr(6, VL, 15)
    A.or_(9, 9, 6)                            # val >> 7
    A.mac(9, 9, 4, 0x44)
    A.lzc(2, 5)
    A.ldi(3, 23)
    A.sub(3, 3, 2)
    A.shiftr(9, 9, 3)                         # the quotient, perhaps one low
    mul32(A, 2, 3, EH, EL, 9, t=6)            # q ext
    A.mov(5, VH)
    A.mov(6, VL)
    sub32(A, 5, 6, 2, 3)                      # val - q ext: below 2 ext
    A.cmp(3, 6, EL, 2, code=0x0D, func=0, b23=1)
    A.aluf(3, 5, EH, 0x3F, 3, func=0, b23=1)  # (cmp32: the remainder >= ext)
    if back:
        A.jmp(back, slots=False)
    A.tst(2, 3, 0)
    A.aluf(4, 9, 9, 0x23, 2, func=1, b23=1)


def quotient_recip(A, newton, back=None):
    """r4 <- val / ext for 2^8 <= ext < 2^23 and a quotient up to 2^16 (r5 = ext's high half << 16 on entry): x, the
    reciprocal of ext << k (k = 0 .. 14: bit 22), from the seed and `newton` steps (1 is enough for quotients below
    2^9), below 2^45 / (ext << k) and within 2^-13 of it (2 steps: 2^-19); the quotient val >> 7 times x, shifted,
    low by at most 1 (each part of the error is under half); one correction on the remainder, below 2 ext < 2^24
    (so taken mod 2^24). Uses r2, r3, r5, r6, r9, a7, c2. back: as quotient_wide's."""
    A.lsr(9, EL, 8)
    A.or_(5, 5, 9)                            # ext
    A.lzc(2, 5)
    A.addi(2, 2, -1)
    A.shift(3, 5, 2, "logical")               # ext << k
    A.lsr(4, 3, 15)
    A.lsr(4, 4, 1)
    A.ldi(6, Y_RSEED - 64)
    A.add_(4, 4, 6)
    A.ar(A_T, 4)
    A.by(4, A_T, sel=3, astep=0)              # x
    A.ldi(6, 0x4000)
    A.shl(6, 6, 8)
    A.addi(6, 6, -1)                          # 2^22 - 1
    for _ in range(newton):                   # x <- x (2^22 - 1 - (ext << k) x / 2^24) / 2^21
        A.mac(9, 3, 4, 0x44)
        A.sub(9, 6, 9)
        A.mac(2, 4, 9, 0x44, lo=9)
        A.shl(2, 2, 3)
        A.lsr(9, 9, 15)
        A.lsr(9, 9, 6)
        A.or_(4, 2, 9)
    A.shl(9, VH, 9)
    A.lsr(6, VL, 15)
    A.or_(9, 9, 6)                            # val >> 7
    A.mac(9, 9, 4, 0x44)
    A.lzc(2, 5)
    A.ldi(3, 15)
    A.sub(3, 3, 2)
    A.shiftr(9, 9, 3)                         # (val >> 7) x >> (38 - k): the quotient, perhaps one low
    A.shl(6, VH, 8)
    A.shl(6, 6, 8)
    A.lsr(2, VL, 8)
    A.or_(6, 6, 2)                            # val mod 2^24
    A.mac(0, 9, 5, 0x44, lo=2)
    A.sub(6, 6, 2)                            # val - q ext
    if back:
        A.jmp(back, slots=False)
    A.cmp(2, 6, 5, 2, code=0x0D, func=0, b23=1)
    A.aluf(4, 9, 9, 0x23, 2, func=1, b23=1)


def fix(A, q, rem, d):
    """One correcting round of a quotient estimated low: if rem >= d (unsigned), rem -= d and q += 1."""
    A.cmp(2, rem, d, 2, code=0x0D, func=0, b23=1)
    A.aluf(rem, d, rem, 0x23, 2, func=2, b23=1)
    A.aluf(q, q, q, 0x23, 2, func=1, b23=1)


# Exact reciprocals of the divisors with at most 8 significant bits: for d = i << 15 (i = 128 .. 255, a divisor
# shifted to 23 bits) floor(2^45 / d), one 24-bit X word each (2^23 itself one less). Nearly every division of the
# parser is by such a divisor (band sizes, pulse counts, an ec_decode's ft). RTAB_X: the table's X address, set by
# the program's builder (None: Newton steps always).
RTAB = [min((1 << 45) // (i << 15), 0x7FFFFF) for i in range(128, 256)]
RTAB_X = None


def recip_table(A, newton):
    """r4 <- floor(2^45 / r3) from the table (r3: a divisor shifted to bit 22) - or a branch to `newton` when r3 has
    more than 8 significant bits (newton None: it never has). Uses r5, r6, a7, p9, c2."""
    if newton is not None:
        A.ldi(6, 0x7FFF)
        A.and_(6, 3, 6)
        A.tst(2, 6, 5)                        # bits below the top 8
        A.brs(2, newton, slots=False)
    A.lsr(4, 3, 15)                           # (the delay slots: both ways go on with these)
    A.ldi(5, RTAB_X - 128)
    A.add_(4, 4, 5)
    A.aptr(A_T, Y_ENDW + 4)                   # (a pointer is loaded from Y: the table's address passes through it)
    A.sty2(4, A_T, (A_T, Y_ENDW + 4))
    A.pldy(P_T, A_T, step=False)
    A.xl1(4, P_T)


def recip_newton(A, seed_by=True):
    """r4 <- about 2^45 / r3 (kept a little low): an 8-bit seed and two Newton steps through the 48-bit unsigned
    product. Uses r5, r6, r9, a7. (seed_by: the seed read by the Y-load bundle, else by the plain load.)"""
    A.lsr(4, 3, 15)
    A.lsr(4, 4, 1)
    A.ldi(5, Y_RSEED - 64)
    A.add_(4, 4, 5)
    A.ar(A_T, 4)
    if seed_by:
        A.by(4, A_T, sel=3, astep=0)          # x
    else:
        A.yld(4, A_T, shl8=True)
    A.ldi(5, 0x4000)
    A.shl(5, 5, 8)
    A.addi(5, 5, -1)                          # 2^22 - 1
    for _ in range(2):
        A.mac(6, 3, 4, 0x44)                  # (d x) >> 24, about 2^21
        A.sub(6, 5, 6)
        A.mac(6, 4, 6, 0x44, lo=9)
        A.shl(6, 6, 3)
        A.lsr(9, 9, 15)
        A.lsr(9, 9, 6)
        A.or_(4, 6, 9)                        # x <- x (2^46 - d x) >> 45
    A.addi(4, 4, -3)


def ext_quotient(A, fix1, fix2):
    """ext <- rng / r1, from r4 = 2^45 / (r1 << k) and EH = k: rng in two pieces - its top 24 bits and its low 8 -,
    each quotient estimated from the product's high word and corrected against the remainder (`fix1`, `fix2`
    rounds)."""
    A.shl(2, RH, 8)
    A.lsr(6, RL, 8)
    A.lsr(6, 6, 8)
    A.or_(2, 2, 6)                            # rng >> 8
    A.ldi(5, 21)
    A.sub(5, 5, EH)
    A.mac(6, 2, 4, 0x44)
    A.shiftr(6, 6, 5)                         # the first quotient, perhaps low
    A.mac(0, 6, 1, 0x44, lo=9)
    A.sub(2, 2, 9)
    for _ in range(fix1):
        fix(A, 6, 2, 1)
    A.shl(2, 2, 8)
    A.lsr(9, RL, 8)
    A.ldi(3, 0xFF)
    A.and_(9, 9, 3)
    A.or_(2, 2, 9)                            # the remainder and rng's low 8 bits
    A.mac(3, 2, 4, 0x44)
    A.shiftr(3, 3, 5)
    A.mac(0, 3, 1, 0x44, lo=9)
    A.sub(2, 2, 9)
    for _ in range(fix2):
        fix(A, 3, 2, 1)
    A.lsr(EH, 6, 8)
    A.shl(EL, 6, 8)
    A.shl(EL, EL, 8)
    A.shl(3, 3, 8)
    A.or_(EL, EL, 3)


FIX1, FIX2 = 4, 1                             # after the Newton steps; after the table 1, 1 (its x is low by less than 1)


def normalise_ft(A):
    """EH <- k, r3 <- r1 << k: the divisor at bit 22."""
    A.lzc(EH, 1)
    A.addi(EH, EH, -1)
    A.shift(3, 1, EH, "logical")


def div_ext_recip(A):
    """ext <- rng / r1 by a reciprocal (Newton steps; the table's form is runtime.b_decode's)."""
    normalise_ft(A)
    recip_newton(A)
    ext_quotient(A, FIX1, FIX2)


def p_init():
    A = Asm()
    if XPKT:
        A.ppt(P_IN, Y_PKT)
        A.xl1(1, P_IN)
    else:
        A.aptr(A_IN, Y_PKT)
        A.by(1, A_IN, sel=5, astep=0)
    A.lsr(1, 1, 1)
    A.ldi(VL, 127)
    A.sub(VL, VL, 1)
    A.shl(VL, VL, 8)
    A.ldi(VH, 0)
    A.ldi(RH, 0)
    A.ldi(RL, 0x8000)
    if MEM:
        A.aptr(A_T, y_ep())
        A.ldi(6, 0)
        A.sty(6, A_T)
        A.ldi(6, 9)
        A.sty(6, A_T)
    else:
        A.ldi(NB, 9)
        A.ldi(EP, 0)
    norm(A, "ni_")
    return A


def p_decode(steps):
    """r1 = ft -> r1 = ft - min(val / (rng / ft) + 1, ft); ext stays for the update."""
    A = Asm()
    (div_ext_recip if RECIP else div_ext)(A)
    div_val(A, steps, "v")
    A.addi(4, 4, 1)
    A.alu(4, 4, 1, 0x2B, 0, 0, 1)             # unsigned minimum
    A.sub(1, 1, 4)
    return A


def p_decode_bin(steps):
    """r1 = bits -> r1 = (1 << bits) - min(val / (rng >> bits) + 1, 1 << bits)."""
    A = Asm()
    shr32(A, EH, EL, RH, RL, 1, 2, 3)
    A.ldi(2, 1)
    A.shift(1, 2, 1, "logical")               # 1 << bits
    div_val(A, steps, "v")
    A.addi(4, 4, 1)
    A.alu(4, 4, 1, 0x2B, 0, 0, 1)
    A.sub(1, 1, 4)
    return A


def p_update():
    """r1 = fl, r2 = fh, r3 = ft."""
    A = Asm()
    A.sub(4, 3, 2)
    mul32(A, 5, 6, EH, EL, 4)
    A.tst(6, 1, 5)                            # fl != 0
    sub32(A, VH, VL, 5, 6)
    A.brs(6, "um", slots=False)
    A.sub(4, 2, 1)                            # fh - fl
    A.nop()
    sub32(A, RH, RL, 5, 6)
    A.jmp("ud")
    A.label("um")
    mul32(A, RH, RL, EH, EL, 4)
    A.label("ud")
    norm(A, "nu_")
    return A


def p_bit_logp():
    """r1 = logp -> r1 = the bit."""
    A = Asm()
    shr32(A, 2, 3, RH, RL, 1, 4, 5)           # s
    A.cmp(3, VL, 3, 2, code=0x0D, func=0, b23=1)
    A.sub(4, VL, 3)
    A.aluf(5, VH, 2, 0x3F, 3, func=0, b23=1)
    A.tst(4, 5, 3)                            # c4: val < s
    A.addi(5, 5, -1)                          # (r5 : r4) = val - s
    A.aluf(VH, VH, 5, 0x23, 4, func=1, b23=0)
    A.aluf(VL, VL, 4, 0x23, 4, func=1, b23=0)
    A.cmp(3, RL, 3, 2, code=0x0D, func=0, b23=1)
    A.sub(4, RL, 3)
    A.aluf(5, RH, 2, 0x3F, 3, func=0, b23=1)
    A.addi(5, 5, -1)                          # rng - s
    A.aluf(RH, 2, 5, 0x23, 4, func=1, b23=0)
    A.aluf(RL, 3, 4, 0x23, 4, func=1, b23=0)
    A.ldi(9, 0)
    A.aluf(9, 9, 9, 0x3F, 4, func=0, b23=0)
    norm(A, "nl_")
    A.mov(1, 9)
    return A


def p_icdf():
    """r1 = ftb, the table at Y_ICDF -> r1 = the symbol."""
    A = Asm()
    shr32(A, 2, 3, RH, RL, 1, 4, 5)           # r
    A.aptr(A_T, Y_ICDF)
    A.mov(4, RH)
    A.mov(5, RL)                              # s
    A.ldi(1, 0)
    A.addi(1, 1, -1)
    A.label("il")
    A.mov(EH, 4)
    A.mov(EL, 5)                              # t = s
    if XPKT:
        A.xl1(6, P_T)
        A.pstep(P_T, P_T, 0)
    else:
        A.by(6, A_T, sel=5, astep=2)
    A.addi(1, 1, 1)
    mul32(A, 4, 5, 2, 3, 6)
    cmp32(A, VH, VL, 4, 5, 9, 4, 3)
    A.brs(4, "il")
    sub32(A, VH, VL, 4, 5)
    A.mov(RH, EH)
    A.mov(RL, EL)
    sub32(A, RH, RL, 4, 5)
    A.mov(9, 1)
    norm(A, "nc_")
    A.mov(1, 9)
    return A


def p_bits():
    """r1 = n (1 .. 16) -> r1 = n raw bits from the packet's end."""
    A = Asm()
    ep = EP
    if MEM:
        ep = 9
        A.aptr(A_T, y_ep())
        A.yld(ep, A_T)
    A.lsr(2, ep, 3)
    A.aptr(A_T, Y_ENDW)
    A.by(3, A_T, sel=5, astep=0)              # the address of the packet's last byte
    A.sub(3, 3, 2)
    if XPKT:
        ptr_from(A, 3, P_T)
        for r in (4, 5, 6):
            A.xl1(r, P_T)
            A.pstep(P_T, P_T, 1)
    else:
        A.ar(A_T, 3)
        A.by(4, A_T, sel=5, astep=4)
        A.by(5, A_T, sel=5, astep=4)
        A.by(6, A_T, sel=5, astep=4)
    A.shl(5, 5, 8)
    A.or_(4, 4, 5)
    A.shl(6, 6, 8)
    A.shl(6, 6, 8)
    A.or_(4, 4, 6)
    A.ldi(5, 7)
    A.and_(5, ep, 5)
    A.shiftr(4, 4, 5)
    A.ldi(5, 1)
    A.shift(5, 5, 1, "logical")
    A.addi(5, 5, -1)
    A.add_(ep, ep, 1)
    if MEM:
        A.aptr(A_T, y_ep())
        A.sty(ep, A_T)                        # (a7 steps to nbits_total)
        A.yld(ep, A_T)
        A.add_(ep, ep, 1)
        A.sty(ep, A_T)
    else:
        A.add_(NB, NB, 1)
    A.and_(1, 4, 5)
    return A


def nb_to(A, r):
    """r <- nbits_total; returns the register that holds it."""
    if not MEM:
        return NB
    A.aptr(A_T, y_ep() + 1)
    A.yld(r, A_T)
    return r


def p_tell():
    A = Asm()
    A.lzc(1, RH)
    A.add_(1, 1, nb_to(A, 2))
    A.ldi(2, 40)
    A.sub(1, 1, 2)
    return A


def p_tell_frac():
    A = Asm()
    A.lzc(1, RH)
    A.addi(2, 1, -8)                          # how far rng's high half is from 16 bits
    A.shift(3, RH, 2, "logical")
    A.ldi(4, 24)
    A.sub(4, 4, 2)
    A.shiftr(5, RL, 4)
    A.or_(3, 3, 5)                            # r: rng's top 16 bits
    A.lsr(4, 3, 12)
    A.addi(4, 4, -8)
    A.ldi(5, Y_CORR)
    A.add_(5, 5, 4)
    A.ar(A_T, 5)
    A.by(5, A_T, sel=5, astep=0)
    A.cmp(3, 3, 5, 0)
    A.aluf(4, 4, 4, 0x23, 3, func=1, b23=1)   # b + 1 if r is above the threshold
    A.ldi(5, 40)
    A.sub(5, 5, 1)                            # the length of rng in bits
    A.shl(5, 5, 3)
    A.add_(5, 5, 4)
    A.shl(1, nb_to(A, 1), 3)
    A.sub(1, 1, 5)
    return A
