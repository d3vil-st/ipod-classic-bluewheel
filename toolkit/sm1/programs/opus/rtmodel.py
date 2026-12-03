# SPDX-License-Identifier: GPL-3.0-or-later
"""The parser's runtime as Python: the range decoder (libopus entdec.c) and the arithmetic the 24-bit machine needs
help with. On the DSP each of these is a hand-written routine (runtime.py, rangedec.py); the parser's source
(parser.py) calls them like functions.

The packet is PKT[0 .. n) (bytes); the decoder's state lives here."""
from . import pvq

PKT = [0] * 1275
CORR = [35733, 38967, 42495, 46340, 50535, 55109, 60097, 65535]


class _S:
    pass


S = _S()


def ec_init(n):
    S.n, S.offs, S.end_offs, S.window, S.nend, S.nbits = n, 0, 0, 0, 0, 9
    S.rng, S.rem, S.ext = 128, _byte(), 0
    S.val = S.rng - 1 - (S.rem >> 1)
    _norm()


def _byte():
    if S.offs < S.n:
        S.offs += 1
        return PKT[S.offs - 1]
    return 0


def _norm():
    while S.rng <= 1 << 23:
        S.nbits += 8
        S.rng <<= 8
        sym = S.rem
        S.rem = _byte()
        sym = (sym << 8 | S.rem) >> 1
        S.val = ((S.val << 8) + (255 & ~sym)) & 0x7FFFFFFF


def ec_decode(ft):
    S.ext = S.rng // ft
    return ft - min(S.val // S.ext + 1, ft)


def ec_decode_bin(bits):
    S.ext = S.rng >> bits
    return (1 << bits) - min(S.val // S.ext + 1, 1 << bits)


def ec_update(fl, fh, ft):
    s = S.ext * (ft - fh)
    S.val -= s
    S.rng = S.ext * (fh - fl) if fl > 0 else S.rng - s
    _norm()


def ec_bit_logp(logp):
    s = S.rng >> logp
    ret = S.val < s
    if not ret:
        S.val -= s
    S.rng = s if ret else S.rng - s
    _norm()
    return int(ret)


def ec_icdf(table, ftb):
    s, r, ret = S.rng, S.rng >> ftb, -1
    while True:
        t = s
        ret += 1
        s = r * table[ret]
        if not S.val < s:
            break
    S.val -= s
    S.rng = t - s
    _norm()
    return ret


def ec_bits(n):
    if S.nend < n:
        while True:
            b = 0
            if S.end_offs < S.n:
                S.end_offs += 1
                b = PKT[S.n - S.end_offs]
            S.window |= b << S.nend
            S.nend += 8
            if S.nend > 24:
                break
    ret = S.window & ((1 << n) - 1)
    S.window >>= n
    S.nend -= n
    S.nbits += n
    return ret


def _uint(ft):
    ft -= 1
    ftb = ft.bit_length()
    if ftb > 8:
        ftb -= 8
        f2 = (ft >> ftb) + 1
        s = ec_decode(f2)
        ec_update(s, s + 1, f2)
        t = s << ftb | ec_bits(ftb)
        return min(t, ft)                    # (a corrupt stream: libopus flags the error and returns ft)
    s = ec_decode(ft + 1)
    ec_update(s, s + 1, ft + 1)
    return s


def ec_uint(ft):
    assert 1 < ft < 1 << 24
    return _uint(ft)


def pvq_index(n, k):
    """The index of a pulse vector (libopus decode_pulses' ec_dec_uint(V(n, k))), as its low and high 16 bits."""
    v = _uint(pvq.U(n, k) + pvq.U(n, k + 1))
    return v & 0xFFFF, v >> 16


def pvq_mask(n, k, B, lo, hi):
    """libopus extract_collapse_mask of the vector of that index: bit i set when block i of the B has a pulse."""
    y = pvq.decode(n, k, lo | hi << 16)
    n0 = n // B
    return sum(1 << i for i in range(B) if any(y[i * n0:(i + 1) * n0]))


def ec_tell():
    return S.nbits - S.rng.bit_length()


def ec_skip_to(total):
    """nbits_total such that ec_tell() is total: every bit taken as read (libopus's silence frame)."""
    S.nbits += total - ec_tell()


def ec_tell_frac():
    l = S.rng.bit_length()
    r = S.rng >> (l - 16)
    b = (r >> 12) - 8
    b += r > CORR[b]
    return (S.nbits << 3) - ((l << 3) + b)


def rng_lo():
    return S.rng & 0xFFFF


def rng_hi():
    return S.rng >> 16


# --- the operation list: written through a pointer ---
LIST = [0] * 4600
POS = [0]


def put(w):
    LIST[POS[0]] = w & 0xFFFF
    POS[0] += 1


def list_pos():
    return POS[0]


def list_set(n):
    POS[0] = n


def list_poke(at, w):
    LIST[at] = w & 0xFFFF


# --- arithmetic -------------------------------------------------------------------------------------------------------
def udiv(a, b):
    assert 0 <= a < 1 << 23 and 0 < b < 1 << 23 and a // b < 1 << 16
    return a // b


def sdiv(a, b):
    """C's division: the quotient truncated towards zero."""
    assert b != 0
    q = abs(a) // abs(b)
    return q if (a < 0) == (b < 0) else -q


def mul_shr(a, b, s):
    """(a * b) >> s, the product exact (up to 47 bits); the result must fit 24 bits."""
    r = (a * b) >> s
    assert -(1 << 23) <= r < 1 << 23 and -(1 << 23) <= a < 1 << 23 and -(1 << 23) <= b < 1 << 23
    return r


def mul_rshr(a, b, s):
    """(a * b + 2^(s-1)) >> s."""
    r = (a * b + (1 << (s - 1))) >> s
    assert -(1 << 23) <= r < 1 << 23
    return r


def isqrt32(v):
    g, bshift = 0, (v.bit_length() - 1) >> 1
    b = 1 << bshift
    while bshift >= 0:
        t = ((g << 1) + b) << bshift
        if t <= v:
            g += b
            v -= t
        b >>= 1
        bshift -= 1
    return g


def ilog(x):
    """EC_ILOG: the number of bits of x (0 for 0)."""
    return x.bit_length()


INTRINSICS = ["ec_init", "ec_decode", "ec_decode_bin", "ec_update", "ec_bit_logp", "ec_icdf", "ec_bits", "ec_uint", "pvq_index",
              "ec_tell", "ec_tell_frac", "rng_lo", "rng_hi", "udiv", "sdiv", "mul_shr", "mul_rshr", "isqrt32", "ilog", "pvq_mask", "put", "list_pos", "list_set", "list_poke"]
