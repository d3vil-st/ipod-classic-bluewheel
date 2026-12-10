# SPDX-License-Identifier: GPL-3.0-or-later
"""The parser's runtime as DSP code for the compiler (the Python of each is in rtmodel.py): the range decoder
(rangedec.py, checked on the device), the wide products, division, the list writes."""
import ast

from . import rangedec as R
from .compiler import Runtime
from .rangedec import RH, RL, VH, VL, EH, EL, NB, EP, A_IN, A_T   # noqa: F401
from ...asm import Asm

A_LIST = 5                                    # the list's write pointer
FLAG = 1


def sub(build, nres=1):
    A = Asm()
    build(A)
    return Runtime("sub", asm=A, nres=nres)


def body(prog):
    """A rangedec program's items (an Asm made by one of its p_* functions)."""
    return prog.items


# --- the range decoder ----------------------------------------------------------------------------------------------
def b_init(A):
    A.ldi(2, R.Y_PKT)
    A.add_(2, 2, 1)
    A.addi(2, 2, -1)
    A.aptr(A_T, R.Y_ENDW)
    A.sty(2, A_T)
    A.items += body(R.p_init())


def b_decode(A, uniform=False):
    """r1 = ft -> r1 = ft - min(val / ext + 1, ft), ext = rng / ft left in EH : EL for the update. The usual way
    (ft of at most 8 significant bits, ft <= 256) falls through to the return; the others branch out and back.
    uniform: ec_dec_uint's step - the symbol s found, then the update for (s, s + 1, ft) - in one routine: r1 = s.
    Its ft is at most 256 (the uint's top 8 bits, plus one): no other way."""
    if R.RTAB_X is None:
        R.div_ext_recip(A)
    else:
        R.normalise_ft(A)
        R.recip_table(A, None if uniform else "rn")
        R.ext_quotient(A, 1, 1)
    A.label("q")
    if not uniform:
        A.ldi(2, 256)
        A.cmp(FLAG, 1, 2, 0)
        A.brs(FLAG, "big")
    R.div_val(A, 9, "s", wide_apart=True)
    A.label("tail")
    A.addi(4, 4, 1)
    if not uniform:
        A.ret(slots=False)
        A.alu(4, 4, 1, 0x2B, 0, 0, 1)
        A.sub(1, 1, 4)
    else:
        A.alu(4, 4, 1, 0x2B, 0, 0, 1)         # q = min(val / ext + 1, ft): s = ft - q, ft - (s + 1) = q - 1
        A.sub(9, 1, 4)                        # s (kept in r9: the normalisation uses r1 - r4, r6)
        A.addi(4, 4, -1)
        R.mul32(A, 5, 6, EH, EL, 4, t=2)      # ext (ft - (s + 1))
        A.tst(6, 9, 4)                        # s == 0: rng - that; else rng = ext (fh - fl = 1)
        R.sub32(A, VH, VL, 5, 6)
        A.brs(6, "uz")
        A.mov(RH, EH)
        A.jmp("un", slots=False)
        A.mov(RL, EL)
        A.nop()
        A.label("uz")
        R.sub32(A, RH, RL, 5, 6)
        A.label("un")
        R.norm(A, "nd_")
        A.ret(slots=False)
        A.mov(1, 9)
        A.nop()
    if not uniform:
        if R.RTAB_X is not None:
            A.label("rn")
            R.recip_newton(A)
            R.ext_quotient(A, R.FIX1, R.FIX2)
            A.jmp("q")
        A.label("big")
        A.shl(5, EH, 8)
        A.shl(5, 5, 8)
        R.quotient_recip(A, 2, back="tail")   # (ft > 256)
    A.label("sw")
    R.quotient_wide(A, back="se")


def b_icdf(A):
    if R.XPKT:
        R.ptr_from(A, 1, R.P_T)
    else:
        A.ar(A_T, 1)
    A.mov(1, 2)
    items = body(R.p_icdf())
    # p_icdf sets a7 to its fixed table address: drop that instruction
    items = [it for it in items if isinstance(it, tuple) or it.text != f"a{A_T} <- #{R.Y_ICDF:#x}"]
    A.items += items


def ec_tell_gen(comp, args):
    A = comp.A
    r = comp.take()
    t = comp.take()
    A.aptr(1, R.y_ep() + 1)
    A.yl7(t, 1, signed=False)
    A.lzc(r, RH)
    A.add_(r, r, t)
    A.ldi(t, 40)
    A.sub(r, r, t)
    comp.give(t)
    return r


def ec_skip_to_gen(comp, args):
    """nbits_total <- total + 40 - lzc(rng): ec_tell() is then total."""
    A = comp.A
    r = comp.expr_t(args[0])
    t = comp.take()
    A.lzc(t, RH)
    A.sub(r, r, t)
    A.ldi(t, 40)
    A.add_(r, r, t)
    comp.give(t)
    A.aptr(2, R.y_ep() + 1)
    A.sty(r, 2)
    A.items[-1].impure = True


def rng_lo_gen(comp, args):
    r = comp.take()
    comp.A.lsr(r, RL, 8)
    return r


def rng_hi_gen(comp, args):
    r = comp.take()
    comp.A.mov(r, RH)
    return r


# --- arithmetic -----------------------------------------------------------------------------------------------------
def lsr_n(A, d, a, n):
    while n:
        k = min(n, 15)
        A.lsr(d, a, k)
        a = d
        n -= k
    if a != d:
        A.mov(d, a)


def shl_n(A, d, a, n):
    while n:
        k = min(n, 15)
        A.shl(d, a, k)
        a = d
        n -= k
    if a != d:
        A.mov(d, a)


def mul_gen(rnd):
    def gen(comp, args):
        A = comp.A
        s = comp.value(args[2])
        if s is not None and 7 <= s <= 15:
            # two 16-bit numbers: the fractional multiplier (2 x y, its high word, rounded or not) on them shifted
            # left by 23 - s together gives the product shifted right by s. The one shifted by 8 is cut to 16
            # bits by that shift: it is the one that needs a cut (an s16 of a wider value), the other a number that
            # is 16 bits as it is (a constant, a 16-bit variable or table element).
            k2 = 23 - s - 8
            cut = lambda n: n.args[0] if isinstance(n, ast.Call) and isinstance(n.func, ast.Name) and n.func.id == "s16" else n

            def const16(n):
                v = comp.value(cut(n))
                return v if v is not None and -0x8000 <= v <= 0x7FFF else None

            def free16(n):
                c = cut(n)
                return const16(n) is not None or (isinstance(c, (ast.Name, ast.Subscript)) and comp.is16(c))
            orders = []
            for i, (x, y) in enumerate(((args[0], args[1]), (args[1], args[0]))):
                if const16(x) is None and comp.value(x) is None and comp.is16(x) and (k2 == 0 or comp.is16(y)):
                    orders.append((0 if free16(y) else 1, i, x, y))
            if orders:
                _, _, x, y = min(orders, key=lambda o: o[:2])
                a = comp.expr(cut(x))
                ta = comp.dst(None, a)
                A.shl(ta, a, 8)
                v = const16(y)
                if v is not None:
                    b = comp.take()
                    comp.const(v << k2, b)
                else:
                    b = comp.expr(y)
                    if k2:
                        tb = comp.dst(None, b)
                        A.shl(tb, b, k2)
                        b = tb
                A.mac(ta, ta, b, 0x14 if rnd else 0x04)
                comp.give(b)
                return ta
        lo, b = comp.operands(args[0], args[1])
        if lo not in comp.temps():
            t = comp.take()
            A.mov(t, lo)
            lo = t
        hi = comp.take()
        A.mac(hi, lo, b, 0x54, lo=lo)
        comp.give(b)
        if s is None:
            rs = comp.expr_t(args[2])
            bit = None
            if rnd:
                bit = comp.take()
                A.addi(rs, rs, -1)
                A.shiftr(bit, lo, rs, "logical")
                t = comp.take()
                A.ldi(t, 1)
                A.and_(bit, bit, t)
                comp.give(t)
                A.addi(rs, rs, 1)
            A.shiftr(lo, lo, rs, "logical")
            t = comp.take()
            A.ldi(t, 24)
            A.sub(rs, t, rs)
            comp.give(t)
            A.shift(hi, hi, rs, "logical")
            A.or_(lo, lo, hi)
            comp.give(rs)
            if bit is not None:
                A.add_(lo, lo, bit)
                comp.give(bit)
            comp.give(hi)
            return lo
        if s == 0:
            comp.give(hi)
            return lo
        bit = None
        if rnd:
            bit = comp.take()
            if s - 1 < 24:
                lsr_n(A, bit, lo, s - 1)
            else:
                A.mov(bit, hi)
                A.sar(bit, bit, s - 25) if s > 25 else None
            t = comp.take()
            A.ldi(t, 1)
            A.and_(bit, bit, t)
            comp.give(t)
        if s < 24:
            lsr_n(A, lo, lo, s)
            shl_n(A, hi, hi, 24 - s)
            A.or_(lo, lo, hi)
            comp.give(hi)
            r = lo
        else:
            n = s - 24
            while n:
                A.sar(hi, hi, min(n, 15))
                n -= min(n, 15)
            comp.give(lo)
            r = hi
        if bit is not None:
            A.add_(r, r, bit)
            comp.give(bit)
        return r
    return gen


def s16_gen(comp, args):
    if isinstance(args[0], ast.Name) and comp.is16(args[0]):
        return comp.expr(args[0])             # (a variable kept as a 16-bit number already)
    r = comp.expr_t(args[0])
    comp.A.shl(r, r, 8)
    comp.A.sar(r, r, 8)
    return r


def ilog_gen(comp, args):
    A = comp.A
    r = comp.expr_t(args[0])
    A.lzc(r, r)
    t = comp.take()
    A.ldi(t, 24)
    A.sub(r, t, r)
    comp.give(t)
    return r


def lt32_gen(comp, args, sense):
    """(ahi : alo) < (bhi : blo), each half a plain 16-bit number: the sign of the high halves' difference, or of
    the low halves' when that is zero."""
    A = comp.A
    ah, bh = comp.operands(args[1], args[3])
    t = comp.dst(None, ah, bh)
    A.sub(t, ah, bh)
    comp.fin(t, ah, bh)
    al, bl = comp.operands(args[0], args[2])
    u = comp.dst(None, al, bl)
    A.sub(u, al, bl)
    comp.fin(u, al, bl)
    A.tst(FLAG, t, 4)
    A.aluf(u, u, t, 0x23, FLAG, func=1, b23=0)
    A.tst(FLAG, u, 1 if sense else 2)
    comp.give(t)
    comp.give(u)


UDIV_FIX = 2                                  # (enough for quotients below 2^16: rt.udiv asserts that)


def udiv_quotient(A, fixes, finish, ret=True):
    """r1 <- r1 / r2 from r4 = 2^45 / (r2 << k): the quotient estimated low from the product's high word, `fixes`
    rounds of correction against the remainder, then `finish` (the result's last instructions) and the return
    (ret: else the routine's end)."""
    A.lzc(3, 2)
    A.ldi(5, 22)
    A.sub(5, 5, 3)                            # 21 - k (negative for a divisor of 1: a left shift)
    A.mac(6, 1, 4, 0x44)
    A.shiftr(6, 6, 5, "logical")              # the quotient, perhaps low
    A.mac(0, 6, 2, 0x44, lo=9)
    A.sub(1, 1, 9)                            # the remainder
    for _ in range(fixes):
        R.fix(A, 6, 1, 2)
    A.mov(1, 6)
    for f in finish:
        f(A)
    if ret:
        A.ret()


def b_udiv(A, finish=()):
    """r1 <- r1 / r2 (unsigned, both below 2^23) by a reciprocal: the divisor shifted to 23 bits, 2^45 / d from the
    table (a divisor of at most 8 significant bits: nearly all) or from the 8-bit seed table and two Newton steps
    (kept low), the quotient estimated from the product's high word and corrected against the remainder. Uses r3 -
    r6, r9, a7, p9, c2."""
    A.lzc(3, 2)
    A.addi(3, 3, -1)
    A.shift(3, 2, 3, "logical")               # d << k
    if R.RTAB_X is None:
        R.recip_newton(A, seed_by=False)
        udiv_quotient(A, UDIV_FIX, finish, ret=False)
        return
    R.recip_table(A, "un")
    udiv_quotient(A, 2, finish)               # (a divisor of 1 shifts the estimate left: low by up to 2)
    A.label("un")
    R.recip_newton(A, seed_by=False)
    udiv_quotient(A, UDIV_FIX, finish)


def b_sdiv(A):
    """r1 <- r1 / r2, truncated towards zero (C). The sign waits in c5."""
    A.alu(3, 1, 2, 0x1D, 0, 0, 0)             # the signs' difference in bit 23
    A.tst(5, 3, 1)
    A.alu(1, 1, 0, 0x0C, 0, 3, 1)             # |a|
    A.alu(2, 2, 0, 0x0C, 0, 3, 1)             # |b|
    b_udiv(A, finish=[lambda A: A.aluf(1, 1, 1, 0x23, 5, func=3, b23=0)])


def b_bits2pulses(ci, cb, y_ptr):
    """libopus bits2pulses: r1 = band, r2 = LM, r3 = bits -> r1 = the pulse-count index. ci / cb: the X addresses of
    cache.index and cache.bits (X's read-only tables: Y has no room for them beside a frame's list); a computed X
    address reaches pointer p3 through the Y word y_ptr. Its search halves the range [0, cache[0]] six times; a
    row's entries never fall, so the same lo comes from steps of 32, 16, .. 1 kept below the row's end (lo the last
    entry below bits, or 0), on addresses (the row's base, lo and its end)."""
    def build(A):
        LO, T, BITS, ROW, N, V = 1, 2, 3, 4, 5, 6
        P = 3

        def xload(dest, addr):                # (a_T stays on y_ptr: pldy without the step, sty1 does not move it)
            A.sty1(addr, A_T)
            A.pldy(P, A_T, step=False)
            A.xl1(dest, P)
        A.aptr(A_T, y_ptr)
        A.addi(2, 2, 1)
        A.ldi(4, 21)
        A.mac(0, 2, 4, 0x54, lo=2)
        A.add_(2, 2, 1)
        A.ldi(4, ci)
        A.add_(2, 2, 4)
        xload(ROW, 2)
        A.ldi(N, cb)
        A.add_(ROW, ROW, N)                    # the cache row
        xload(N, ROW)
        A.add_(N, N, ROW)                      # its last entry
        A.addi(BITS, BITS, -1)
        A.mov(LO, ROW)
        for s in (32, 16, 8, 4, 2, 1):
            if s > 15:
                A.ldi(T, s)
                A.add_(T, T, LO)
            else:
                A.addi(T, LO, s)
            A.alu(T, T, N, 0x2B, 0, 0, 1)      # (unsigned minimum)
            xload(V, T)
            A.cmp(1, V, BITS, 1)
            A.aluf(LO, T, LO, 0x23, 1, func=1, b23=0)    # cache[t] < bits: lo = t
        xload(V, LO)
        A.sub(V, BITS, V)
        A.addi(T, BITS, 1)
        A.cmp(2, LO, ROW, 4)
        A.aluf(V, T, V, 0x23, 2, func=1, b23=0)          # bits - (lo == 0 ? -1 : cache[lo])
        A.addi(T, LO, 1)
        A.alu(T, T, N, 0x2B, 0, 0, 1)          # hi
        xload(N, T)
        A.sub(N, N, BITS)
        A.cmp(1, V, N, 3)
        A.aluf(1, LO, T, 0x23, 1, func=1, b23=0)
        A.sub(1, 1, ROW)
    return build


# --- the bit allocation's searches ------------------------------------------------------------------------------------
# Both walk the 21 bands downwards in loops (unrolled, they would not fit the program memory), the X arrays stored
# last band first for the post-incremented pointers. Below every band's threshold ("below") a band adds the floor
# (r2 on entry: ch << BITRES, 16 for a stereo frame, 8 for a mono one) if its bits reach that: counted in F, from 21,
# as F - 1 + (bits >= floor), so that F is the count of bands that reached it when all 21 were walked so; from the
# first band at its threshold on ("at": F less the bands below it, then "above") every band adds min(bits, cap) to
# PSUM. The result: F floor + PSUM. The registers they borrow wait in X.
SEARCH_KEEP = [7, 8, 9, 10, 11, 12, 14, 15]
ADD, UMIN, SMAX = (0x00, 0, 0), (0x2B, 0, 1), (0x2A, 2, 1)


def keep_regs(A, x_save):
    A.ppt(2, x_save)
    for r in SEARCH_KEEP:
        A.stx(r, 2)


def restore_regs_ret(A, x_save):
    A.ppt(2, x_save)
    for r in SEARCH_KEEP[:-2]:
        A.ldx(r, 2)
    A.ret(slots=False)
    for r in SEARCH_KEEP[-2:]:
        A.ldx(r, 2)


def below_thresholds(A, bits, th, R16, F, counter):
    """The end of a band below the thresholds: its bits against its threshold (on: "at") and against the floor; back to
    "below" while bands are left (a_counter), the next band's first instruction after this, in the delay slot."""
    A.cmp(1, bits, th, 2)
    A.brs(1, "at", slots=False)
    A.cmp(2, bits, R16, 2)
    A.cnt(counter, 4)
    A.brc(4, "below", slots=False)
    A.aluf(F, F, F, 0x3F, 2, func=2, b23=0)  # F - 1 + c2


def b_bits_search(bits1, bits2, cap, thresh, x_save):
    """libopus interp_bits2pulses' search for the interpolation point, all 21 bands: r1 = total, r2 = the floor ->
    r1 = lo.
    bits1, bits2, cap: Y addresses of BITS1, BITS2, CAP; thresh: X address of THRESH (stored reversed); x_save: 8
    X words. Loops over the bands: 10 instructions a band below the thresholds, 9 above; the product
    mid * bits2 >> 6 (a fractional product with mid << 17) is made a band ahead, and a band's BITS1 read in the
    delay slot of the branch before."""
    B1, B2, T, TMP, Q = 1, 2, 3, 4, 5         # (B2 is also min(tmp, cap) above the thresholds)
    PSUM, F, MID, S, TOT, R16, LO = 7, 8, 9, 10, 11, 14, 15

    def build(A):
        keep_regs(A, x_save)
        A.mov(TOT, 1)
        A.mov(R16, 2)
        A.ldi(LO, 0)
        A.ldi(S, 0x4000)
        A.shl(S, S, 8)                         # 32 << 17: mid = lo + s, s halved 6 times
        A.add_(MID, LO, S)
        A.label("loop")
        A.aptr(1, bits1 + 20)
        A.aptr(2, bits2 + 20)
        A.ppt(3, thresh)
        A.aptr(7, 21)                          # the bands left
        A.ldi(F, 21)
        A.by(B2, 2, sel=5, astep=4)
        A.mac(T, MID, B2, 0x04)               # (2 mid b2 << 17) >> 24 = mid b2 >> 6
        A.by(B1, 1, sel=5, astep=4)
        A.label("below")
        A.by(B2, 2, sel=5, astep=4)           # (the band below's; below band 0 a word of BITS1)
        A.add_(TMP, B1, T)
        A.bx(3, Q, mul=(T, MID, B2), step=(3, 3))
        below_thresholds(A, TMP, Q, R16, F, 7)
        A.by(B1, 1, sel=5, astep=4)
        A.jmp("ie", slots=False)               # every band below its threshold
        A.ldi(PSUM, 0)
        A.nop()
        A.label("at")                          # band j at its threshold (a7 = j): F less the j + 1 bands not
        A.ra(2, 7)                             # walked, its min(tmp, cap), and the bands below it
        A.sub(F, F, 2)
        A.addi(F, F, -1)
        A.tst(4, 2, 4)                         # j == 0: none below (tested before r2 is B2 again)
        A.ldi(Q, cap)
        A.add_(Q, Q, 2)
        A.ar(3, Q)
        A.by(Q, 3, sel=5, astep=4)
        A.alu(B2, TMP, Q, UMIN[0], 0, *UMIN[1:])
        A.brs(4, "ie", slots=False)
        A.mov(PSUM, B2)
        A.by(B1, 1, sel=5, astep=4)
        A.label("above")
        A.by(B2, 2, sel=5, astep=4)
        A.by(Q, 3, sel=5, astep=4)
        A.add_(TMP, B1, T)
        A.mac(T, MID, B2, 0x04)
        A.alu(B2, TMP, Q, UMIN[0], 0, *UMIN[1:])
        A.cnt(7, 4)
        A.brc(4, "above", slots=False)
        A.add_(PSUM, PSUM, B2)
        A.by(B1, 1, sel=5, astep=4)
        A.label("ie")
        A.mac(0, F, R16, 0x54, lo=1)
        A.add_(1, 1, PSUM)                     # psum
        A.cmp(1, 1, TOT, 3)
        A.aluf(LO, MID, LO, 0x23, 1, func=1, b23=0)    # psum <= total: lo = mid
        A.lsr(S, S, 1)
        A.lsr(1, S, 15)
        A.lsr(1, 1, 2)
        A.tst(2, 1, 5)                         # s (>> 17) not yet 0
        A.brs(2, "loop", slots=False)
        A.add_(MID, LO, S)
        A.nop()
        lsr_n(A, 1, LO, 17)
        restore_regs_ret(A, x_save)
    return build


def b_alloc_search(allocw, trim, offsets, cap, thresh, x_save, y_ptr):
    """libopus compute_allocation's search for the allocation row, all 21 bands: r1 = total, r2 = the floor -> r1 =
    lo. allocw, trim, thresh: X addresses of ALLOCW, TRIM_OFF, THRESH (stored reversed); offsets, cap: Y addresses of
    OFFSETS, CAP; y_ptr: a Y word the row's pointer passes through. A band's bits max(offset, allocw ch + trim), ch =
    floor >> 3. Loops over
    the bands (unrolled, it would not fit the program memory; it runs 4 times a frame, the other search 6):
    12 instructions a band below the thresholds, 11 above, a band's allocation entry read in the delay slot of
    the branch before; the first band at its threshold enters through "at"."""
    W, U, OFF, V, C = 1, 2, 3, 4, 5           # (C is the threshold below the thresholds)
    PSUM, F, LO, HI, MID, CH, TOT, R16 = 7, 8, 9, 10, 11, 12, 14, 15

    def build(A):
        keep_regs(A, x_save)
        A.mov(TOT, 1)
        A.mov(R16, 2)
        A.lsr(CH, 2, 3)
        A.ldi(LO, 1)
        A.ldi(HI, 10)
        A.add_(MID, LO, HI)
        A.sar(MID, MID, 1)
        A.label("loop")
        A.ldi(1, 21)
        A.mac(0, MID, 1, 0x54, lo=1)
        A.ldi(2, allocw + 230 - 20)
        A.sub(1, 2, 1)                         # row mid, band 20
        A.aptr(7, y_ptr)
        A.sty2(1, 7)
        A.pldy(3, 7, step=False)
        A.ppt(2, trim)
        A.ppt(9, thresh)
        A.aptr(1, offsets + 20)
        A.aptr(7, 21)                          # the bands left
        A.ldi(F, 21)
        A.bx(3, W, step=(3, 3))
        A.label("below")
        A.bx(2, U, step=(2, 2))
        A.by(OFF, 1, sel=5, astep=4)
        A.bx(9, C, step=(9, 9))
        A.mac(0, W, CH, 0x54, lo=V)
        A.add_(V, V, U)
        A.alu(V, V, OFF, SMAX[0], 0, *SMAX[1:])
        below_thresholds(A, V, C, R16, F, 7)
        A.bx(3, W, step=(3, 3))
        A.jmp("ie", slots=False)               # every band below its threshold
        A.ldi(PSUM, 0)
        A.nop()
        A.label("at")                          # band j at its threshold (a7 = j): F less the j + 1 bands not
        A.ra(2, 7)                             # walked, its min(bits, cap), and the bands below it
        A.sub(F, F, 2)
        A.addi(F, F, -1)
        A.ldi(C, cap)
        A.add_(C, C, 2)
        A.ar(3, C)
        A.by(C, 3, sel=5, astep=4)
        A.alu(PSUM, V, C, UMIN[0], 0, *UMIN[1:])
        A.tst(4, 2, 4)
        A.brs(4, "ie", slots=False)
        A.bx(3, W, step=(3, 3))
        A.nop()
        A.label("above")
        A.bx(2, U, step=(2, 2))
        A.by(OFF, 1, sel=5, astep=4)
        A.by(C, 3, sel=5, astep=4)
        A.mac(0, W, CH, 0x54, lo=V)
        A.add_(V, V, U)
        A.alu(V, V, OFF, SMAX[0], 0, *SMAX[1:])
        A.alu(V, V, C, UMIN[0], 0, *UMIN[1:])
        A.cnt(7, 4)
        A.brc(4, "above", slots=False)
        A.add_(PSUM, PSUM, V)
        A.bx(3, W, step=(3, 3))
        A.label("ie")
        A.mac(0, F, R16, 0x54, lo=1)
        A.add_(1, 1, PSUM)                     # psum
        A.cmp(1, 1, TOT, 3)
        A.addi(2, MID, 1)
        A.addi(3, MID, -1)
        A.aluf(LO, 2, LO, 0x23, 1, func=1, b23=0)      # psum <= total: lo = mid + 1
        A.aluf(HI, HI, 3, 0x23, 1, func=1, b23=0)      # else hi = mid - 1
        A.cmp(2, LO, HI, 3)
        A.brs(2, "loop", slots=False)
        A.add_(MID, LO, HI)
        A.sar(MID, MID, 1)
        A.mov(1, LO)
        restore_regs_ret(A, x_save)
    return build


def b_pvq_u(y_pvq):
    """libopus CELT_PVQ_U(r1, r2) -> r1 = its low 16 bits, r2 = its high 16 (the renderer's table in Y)."""
    def build(A):
        A.alu(3, 1, 2, 0x2B, 0, 0, 1)         # the smaller: the row
        A.add_(4, 1, 2)
        A.sub(4, 4, 3)                         # the larger: the column
        A.ldi(5, y_pvq)
        A.add_(3, 3, 5)
        A.ar(A_T, 3)
        A.yld(3, A_T)                          # the row's base: the address of entry 0's high half
        A.shl(4, 4, 1)
        A.add_(3, 3, 4)
        A.ar(A_T, 3)
        A.yld(2, A_T)
        A.astep1(A_T, -1)
        A.yld(1, A_T)
    return build


def b_isqrt32(A):
    """libopus isqrt32 for r1 < 2^18 (the parser's arguments: 8 fm + 1 with fm below (128 + 1)^2) -> r1: the root
    bit by bit from 2^8 down, unrolled - res = 2 g one before each step, one = 4^i."""
    V, RES, T, ONE = 2, 1, 3, (4, 5)
    A.mov(V, 1)
    A.ldi(ONE[0], 0x100)
    A.shl(ONE[0], ONE[0], 8)
    A.ldi(RES, 0)
    for i in range(8, -1, -1):
        one, nxt = ONE[i % 2], ONE[(i + 1) % 2]
        if i:
            A.ialu(nxt, 1 << 2 * (i - 1), T, RES, one, 0x00, 0, 0, 0)    # t = res + one ; the next one
        else:
            A.add_(T, RES, one)
        A.cmp(1, V, T, 2)
        A.aluf(V, T, V, 0x23, 1, func=2, b23=1)          # v >= t: v -= t
        A.sar(RES, RES, 1)
        A.aluf(RES, one, RES, 0x23, 1, func=0, b23=0)    # and res += one


def room_gen(limit):
    def gen(comp, args):
        A = comp.A
        t = comp.take()
        A.ra(t, A_LIST)
        r = comp.take()
        comp.const(limit, r)
        A.cmp(FLAG, t, r, 3)
        comp.give(t)
        A.ldi(r, 0)
        A.aluf(r, r, r, 0x3F, FLAG, func=0, b23=0)
        return r
    return gen


# --- the list -------------------------------------------------------------------------------------------------------
def put_gen(comp, args):
    r = comp.expr(args[0])
    comp.A.sty(r, A_LIST)
    comp.A.items[-1].impure = True


def list_pos_gen(comp, args):
    A = comp.A
    r = comp.take()
    A.ra(r, A_LIST)
    t = comp.take()
    comp.const(R.Y_LIST if hasattr(R, "Y_LIST") else Y_LIST, t)
    A.sub(r, r, t)
    comp.give(t)
    return r


def list_set_gen(comp, args):
    A = comp.A
    r = comp.expr_t(args[0])
    t = comp.take()
    comp.const(Y_LIST, t)
    A.add_(r, r, t)
    comp.give(t)
    A.ar(A_LIST, r)


def list_poke_gen(comp, args):
    A = comp.A
    w = comp.expr(args[1])
    at = comp.expr_t(args[0])
    t = comp.take()
    comp.const(Y_LIST, t)
    A.add_(at, at, t)
    comp.give(t)
    A.ar(2, at)
    A.sty(w, 2)
    A.items[-1].impure = True


Y_LIST = None


def inline(build, nres=1):
    A = Asm()
    build(A)
    return Runtime("inline", asm=A, nres=nres)


def runtime(y_list, y_pvq, cache_index, cache_bits, list_max, op_max, alloc=None):
    """alloc: the addresses the bit allocation's searches read (b_bits_search's and b_alloc_search's arguments)."""
    global Y_LIST
    Y_LIST = y_list
    R.RECIP = True
    R.MEM = True
    out = {}
    if alloc is not None:
        keys = ("bits1", "bits2", "cap", "thresh", "x_save")
        out["bits_search_all"] = sub(b_bits_search(**{k: alloc[k] for k in keys}))
        keys = ("allocw", "trim", "offsets", "cap", "thresh", "x_save", "y_ptr")
        out["alloc_search_all"] = sub(b_alloc_search(**{k: alloc[k] for k in keys}))
        for k in ("bits_search_all", "alloc_search_all"):
            out[k].keeps = True               # (the registers they borrow are restored)
    return out | {
        "bits2pulses": sub(b_bits2pulses(cache_index, cache_bits, alloc["y_ptr"])), "pvq_u": inline(b_pvq_u(y_pvq), 2), "isqrt32": sub(b_isqrt32),
        "room": Runtime("expr", gen=room_gen(y_list + list_max - op_max)),
        "ec_init": sub(b_init, 0), "ec_decode": sub(b_decode), "ec_decode_bin": sub(lambda A: A.items.extend(body(R.p_decode_bin(16)))),
        "ec_update": sub(lambda A: A.items.extend(body(R.p_update())), 0), "ec_bit_logp": sub(lambda A: A.items.extend(body(R.p_bit_logp()))),
        "ec_dec_uniform": sub(lambda A: b_decode(A, uniform=True)),
        "ec_icdf": sub(b_icdf), "ec_bits": sub(lambda A: A.items.extend(body(R.p_bits()))),
        "ec_tell_frac": sub(lambda A: A.items.extend(body(R.p_tell_frac()))),
        "ec_tell": Runtime("expr", gen=ec_tell_gen), "ec_skip_to": Runtime("stmt", gen=ec_skip_to_gen), "rng_lo": Runtime("expr", gen=rng_lo_gen), "rng_hi": Runtime("expr", gen=rng_hi_gen),
        "udiv": sub(b_udiv), "sdiv": sub(b_sdiv),
        "mul_shr": Runtime("expr", gen=mul_gen(False)), "mul_rshr": Runtime("expr", gen=mul_gen(True)), "ilog": Runtime("expr", gen=ilog_gen), "s16": Runtime("expr", gen=s16_gen),
        "lt32": Runtime("cond", gen=lt32_gen),
        "put": Runtime("stmt", gen=put_gen), "list_pos": Runtime("expr", gen=list_pos_gen), "list_set": Runtime("stmt", gen=list_set_gen),
        "list_poke": Runtime("stmt", gen=list_poke_gen),
    }
