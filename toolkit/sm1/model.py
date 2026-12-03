# SPDX-License-Identifier: GPL-3.0-or-later
"""What the DSP's arithmetic gives, as far as it was measured on the device: the one-word ALU, the compare that sets a
flag, and the multiplier. The assembler's simulator (asm.py) and the optimiser of the Opus program run on these; a
combination that was not measured gives None.

    result(code, func, bit23, s, A, B)      the one-word ALU (format 0x05)
"""

M = 0xFFFFFF


def sx(v, bits=24):
    v &= (1 << bits) - 1
    return v - (1 << bits) if v >> (bits - 1) else v


def sat(v):
    return max(-(1 << 23), min((1 << 23) - 1, v))


ARITH = {(0, 0): "A+B", (0, 1): "A-B", (1, 0): "A", (1, 1): "A+1", (2, 0): "A-1", (2, 1): "B-A", (3, 0): "-A", (3, 1): "|A|"}
LOGIC = {(0, 0): "A^B", (0, 1): "~(A^B)", (1, 0): "A|B", (1, 1): "A&B", (2, 0): "~B", (3, 0): "B"}


def base(name, a, b):
    A, B = sx(a), sx(b)
    return {"A+B": A + B, "A-B": A - B, "A": A, "A+1": A + 1, "A-1": A - 1, "B-A": B - A, "-A": -A, "|A|": abs(A),
            "A^B": sx(a ^ b), "~(A^B)": sx(~(a ^ b)), "A|B": sx(a | b), "A&B": sx(a & b), "~B": sx(~b), "B": B}[name]


def carry(name, a, b):
    """The adder's result with its carry / borrow as bit 24."""
    v = {"A+B": a + b, "A-B": a - b, "A": a, "A+1": a + 1, "A-1": a - 1, "B-A": b - a, "-A": -a, "|A|": a if a < 0x800000 else -a}[name]
    return v & 0x1FFFFFF


def shift_by(a, b, left, kind):
    """a shifted by the signed count b: right for a positive count (left when `left`); kind: arithmetic, logical
    right, or rounded right / saturating left."""
    n = sx(b)
    if left:
        n = -n
    if n >= 0:
        n = min(n, 30)
        if kind == "logical":
            return (a & M) >> n
        if kind == "round":
            return (sx(a) + (1 << (n - 1))) >> n if n else sx(a)
        return sx(a) >> n
    v = sx(a) << min(-n, 30)
    return sat(v) if kind == "round" else v


# Codes that take a branch flag c as a third input (format 0x0e, where a field names the flag):
#   0x23 / 0x24 (saturating): the operation when c is set, B when it is clear (a conditional operation);
#   0x10 / 0x11, 0x12 / 0x13, 0x14 / 0x15 (the even code saturates): the operation when c is set; when it is clear the
#       A side, the B side, or both are complemented in the adder (tables below: what the adder then gives);
#   0x3f: the operation plus c (add with carry).
FLAG_CODES = (0x10, 0x11, 0x12, 0x13, 0x14, 0x15, 0x23, 0x24, 0x3F)
CLEAR = {
    0x10: {(0, 0): lambda A, B: B - A, (0, 1): lambda A, B: -A - B - 1, (1, 0): lambda A, B: -A, (1, 1): lambda A, B: -A,
           (2, 0): lambda A, B: -A - 1, (2, 1): lambda A, B: A + B + 1, (3, 0): lambda A, B: A + 1},
    0x12: {(0, 0): lambda A, B: A - B, (0, 1): lambda A, B: A + B + 1, (1, 0): lambda A, B: A, (1, 1): lambda A, B: A - 1,
           (2, 0): lambda A, B: A + 1, (2, 1): lambda A, B: -A - B - 1, (3, 0): lambda A, B: -A - 1},
    0x14: {(0, 0): lambda A, B: -A - B - 2, (0, 1): lambda A, B: B - A, (1, 0): lambda A, B: -A - 2, (1, 1): lambda A, B: -A - 1,
           (2, 0): lambda A, B: -A - 1, (2, 1): lambda A, B: A - B, (3, 0): lambda A, B: A},
}


def result_flag(code, func, b23, s, a, b, c):
    """The flag-controlled codes' result with the flag's value c (0 / 1); None where not measured."""
    f = (func, b23)
    A, B = sx(a), sx(b)
    if code in (0x23, 0x24):
        if not c:
            return b & M
        v = base(ARITH[f], a, b)
        return (sat(v) if code == 0x24 else v) & M
    if code in (0x10, 0x11, 0x12, 0x13, 0x14, 0x15):
        if c:
            v = base(ARITH[f], a, b)
        else:
            fn = CLEAR[code & ~1].get(f)
            if fn is None:
                return None
            v = fn(A, B)
        return (v if code & 1 else sat(v)) & M
    if code == 0x3F:
        if f == (1, 0):
            return result(code, func, b23, s, a, b)
        if s:
            return None
        v = base(ARITH[f], a, b)
        return (v + (c if f != (3, 0) else 0)) & M
    return None


def result(code, func, b23, s, a, b):
    f = (func, b23)
    if code in (0x00, 0x02, 0x01, 0x03, 0x04, 0x0B, 0x0C, 0x0D, 0x0E, 0x0F, 0x3C):
        v = base(ARITH[f], a, b)
        if code in (0x00, 0x02):
            return (v << s) & M
        if code == 0x01:
            return sat(v << s) & M
        if code == 0x03:
            return (v >> s) & M
        if code == 0x04:
            # the exact sum is rounded and shifted first, then saturated (the shift makes room for a carry)
            v = (v + ((1 << (s - 1)) if s else 0)) >> s
            return (sat(v) if f != (1, 0) or s else v) & M
        if code in (0x0C, 0x0F, 0x3C):
            return sat(v) & M
        return v & M
    if code == 0x05:
        if f == (1, 0):
            return (a & M) >> s
        return (carry(ARITH[f], a, b) >> s) & M
    if code in (0x06, 0x07, 0x08) and f == (1, 0):
        return shift_by(a, b, bool(s & 8), {0x06: "arith", 0x07: "round", 0x08: "logical"}[code]) & M
    if code == 0x07 and f == (3, 1):
        return shift_by(sat(abs(sx(a))), b, bool(s & 8), "round") & M     # |A| (saturated) shifted by B
    if code == 0x1F and f == (2, 1):
        # the number of redundant sign bits of A: how far A can be shifted left without overflow 
        v, n = sx(a), 0
        if v == 0:
            return 24
        while n < 23 and -(1 << 22) <= v < (1 << 22):
            v <<= 1
            n += 1
        return n
    if code == 0x19 and f == (2, 1):
        return (24 - (a & M).bit_length()) >> s                           # leading zeros of A, then >> s
    if code == 0x2B and f == (0, 1):
        return min(a & M, b & M)                                           # unsigned minimum
    if code in (0x09, 0x0A):
        if f == (0, 0):
            v = sx(a) + s
        elif f == (0, 1):
            v = sx(a) - s
        elif f == (2, 1):
            v = s - sx(a)
        elif f in ((1, 0), (1, 1), (2, 0), (3, 0), (3, 1)):
            v = base(ARITH[f], a, b)
        else:
            return None
        return (sat(v) if code == 0x0A and f != (1, 0) else v) & M
    if code in (0x16, 0x17, 0x18, 0x19, 0x1D, 0x1E, 0x1F) and f in LOGIC:
        v = base(LOGIC[f], a, b)
        if code in (0x16, 0x17):
            return (v << s) & M
        if code == 0x18:
            if f == (0, 0):
                return None
            return (v >> s) & M
        if code == 0x19:
            return (v & M) >> s
        return v & M
    if code == 0x1C:
        if f == (1, 0):
            return (a | s) & M
        if f == (1, 1):
            return (a & s) & M if s else 0
        if f == (3, 0):
            return s
        return None
    if code == 0x20:
        return 0
    if code in (0x30, 0x31, 0x32, 0x33, 0x34, 0x35):
        if f in ((1, 0), (2, 1), (3, 0), (3, 1)):
            return result(code - 0x30, 1, 0, s, a, b)
        return a & M
    if code == 0x3F and f == (1, 0):
        if s in (0, 1, 3):
            return a & M
        n = min(b, 30)
        if s in (4, 5):
            return (sx(a) << n) & M
        if s in (8, 12):
            return (a & M) >> n
        if s in (9, 13):
            return (sx(a) >> n) & M
        return None
    if code == 0x28 and f == (2, 1):
        return max(sx(a), s) & M
    if code in (0x26, 0x2A) and f in ((0, 1), (2, 1)):
        return (min(sx(a), sx(b)) if f == (0, 1) else max(sx(a), sx(b))) & M
    return None


def compare(code, cc, func, b23, a, b):
    """c_k of `V = base(S, B)` under condition code cc: code 0x0b tests the exact result, 0x0d the
    adder's carry, 0x1d / 0x1e a logic result. None where a cell is not measured."""
    A = sx(a)
    f = (func, b23)
    if code in (0x0B, 0x0D, 0x20):
        name = ARITH[f]
        V = 0 if code == 0x20 else base(name, a, b)
        W = sx(V)
        if code == 0x0D:
            full = carry(name, a, b)
            C, Z = bool(full >> 24), full & M == 0
            return {0: not C and not Z, 1: C, 2: not C, 3: C or Z, 4: Z, 5: not Z, 6: not Z, 7: False, 8: True, 9: Z, 10: Z, 11: not Z,
                    12: V & 1, 13: A < 0, 14: C}.get(cc)
        return {0: V > 0, 1: V < 0, 2: V >= 0, 3: V <= 0, 4: V == 0, 5: V != 0, 6: W > 0, 7: W < 0, 8: W >= 0, 9: W <= 0, 10: W == 0,
                11: W != 0, 12: V & 1, 13: A < 0, 14: V < 0, 15: not -(1 << 23) <= V < (1 << 23)}[cc]
    if code in (0x1D, 0x1E) and f in LOGIC:
        V = base(LOGIC[f], a, b)
        if code == 0x1D:
            return {0: V > 0, 1: V < 0, 2: V >= 0, 3: V <= 0, 4: V == 0, 5: V != 0, 6: V > 0, 7: V < 0, 8: V >= 0, 9: V <= 0, 10: V == 0,
                    11: V != 0, 12: V & 1, 13: A < 0, 14: V < 0, 15: False}[cc]
        return {0: V != 0, 1: False, 2: True, 3: V == 0, 4: V == 0, 5: V != 0, 6: V != 0, 7: False, 8: True, 9: V == 0, 10: V == 0,
                11: V != 0, 12: V & 1, 13: A < 0, 14: False, 15: V < 0}[cc]
    return None


def multiply(mode, x, y, acc=None, acc_lo=None):
    """(low, high) of the multiplier for the mode bits in w1 bits 17-23 of format 0x13. Bit 19 (4) =
    multiply: the fractional product 2 * x * y of two signed 24-bit values, 48 bits. Bit 21 (16) rounds the high
    word. Bits 17-18 accumulate over 48 bits: 1 = acc + product, 2 = product - acc, 3 = acc - product, with bit 20
    (8) set; the accumulator is a pair of registers, high word `acc` and low word `acc_lo` (format 0x16 shape 110
    names both; where no register is named the low word reads 0x148f00), and the 48-bit result saturates. Bit 23
    (64): the integer product, signed or unsigned per operand. None for the modes not described; the high word is
    None when only the low word of the accumulator is given."""
    if not mode & 4:
        return (0, 0) if not mode else None
    if mode & 64:
        # bit 23: the integer product (no doubling); bits 21-22 say which operands are signed:
        # 0 neither, 1 both, 2 only y, 3 only x
        if mode & (1 | 2):
            return None
        kind = (mode >> 4) & 3
        xv = sx(x) if kind in (1, 3) else x & M
        yv = sx(y) if kind in (1, 2) else y & M
        p = xv * yv
        return p & M, (p >> 24) & M
    if mode & ~(1 | 2 | 4 | 8 | 16):
        return None
    p2 = 2 * sx(x) * sx(y)
    how = mode & 3
    hi_known = True
    if how:
        if not mode & 8 or (acc is None and acc_lo is None):
            return None
        hi_known = acc is not None
        a48 = (sx(acc or 0) << 24) + (0x148F00 if acc_lo is None else acc_lo & M)
        p2 = {1: a48 + p2, 2: p2 - a48, 3: a48 - p2}[how]
        if hi_known:
            p2 = max(-(1 << 47), min((1 << 47) - 1, p2))
    hi = min(p2 + ((1 << 23) if mode & 16 else 0), (1 << 47) - 1) >> 24 if how else (p2 + ((1 << 23) if mode & 16 else 0)) >> 24
    return p2 & M, (hi & M) if hi_known else None
