# SPDX-License-Identifier: GPL-3.0-or-later
"""The CELT parser for the DSP, in the restricted Python of compiler.py: libopus's celt_decode_with_ec as a parser
that writes the renderer's operation list, for what the DSP's parser takes: CELT-only packets of one 20 ms frame
(LM = 3, start band 0) that code one or two channels (`ch`, which the ARM writes with the packet); the output has
two, a mono frame's twice. A frame of one byte or none is a lost one: silence, the history carried on. As Python it
is the model; compiled it is the program.

Conventions: pointers are X addresses of the DSP (0 = none); values stay within 24 bits; C's truncating division is
sdiv / udiv, products wider than 24 bits go through mul_shr / mul_rshr (rtmodel.py)."""
from . import pvq as _pvq
from . import tables as _T
from .compiler import Arr
from .layout import *                         # noqa: F401,F403
from .rtmodel import (ec_init, ec_decode, ec_decode_bin, ec_update, ec_bit_logp, ec_icdf, ec_bits,  # noqa: F401
                      ec_tell, ec_tell_frac, ec_skip_to, rng_lo, rng_hi, udiv, sdiv, mul_shr, mul_rshr, ilog,
                      put, list_pos, list_set, list_poke)

NBE = 21                                      # bands
LMF = 3                                       # 20 ms frames
MF = 8
NF = 960
SHORT = 120
BITRES = 3
XB_ = 0x0040                                  # the spectrum (2 x 960) and the folding buffer on the DSP (bands.XB, NORM)
NORM_ = 0x07C0
OP_MAX = 24

EBANDS = Arr(22, init=_T.EBANDS, rom=True)


# libopus band_allocation (11 rows of the 21 bands) as bits in 8ths for one channel: an entry times 2 w (w << LM >> 2,
# LM = 3), w the band's width - taken times ch; an empty entry -1024, which max(0, . ch + the trim's offset) makes 0
# again (that offset is -512 .. 128)
ALLOCW = Arr(231, signed=True, init=[2 * (_T.EBANDS[i % 21 + 1] - _T.EBANDS[i % 21]) * a if a else -1024 for i, a in enumerate(_T.ALLOC)],
             rom=True)
LOGN = Arr(21, init=_T.LOGN, rom=True)
CACHE_INDEX = Arr(105, signed=True, init=_T.CACHE_INDEX, rom=True)
CACHE_BITS = Arr(392, init=_T.CACHE_BITS, rom=True)
CACHE_CAPS = Arr(168, init=_T.CACHE_CAPS, rom=True)
E_PROB = Arr(336, init=_T.E_PROB, rom=True)
EMEANS = Arr(25, signed=True, init=_T.EMEANS, rom=True)
TF_SELECT = Arr(32, signed=True, init=_T.TF_SELECT, rom=True)
LOG2_FRAC = Arr(24, init=_T.LOG2_FRAC, rom=True)
TRIM_ICDF = Arr(11, init=_T.TRIM_ICDF, rom=True)
SPREAD_ICDF = Arr(4, init=_T.SPREAD_ICDF, rom=True)
TAPSET_ICDF = Arr(3, init=_T.TAPSET_ICDF, rom=True)
SMALL_ENERGY_ICDF = Arr(3, init=_T.SMALL_ENERGY_ICDF, rom=True)
EXP2_TABLE8 = Arr(8, init=[16384, 17866, 19483, 21247, 23170, 25267, 27554, 30048], rom=True)
BIT_INTERLEAVE = Arr(16, init=[0, 1, 1, 1, 2, 3, 3, 3, 2, 3, 3, 3, 2, 3, 3, 3], rom=True)
BIT_DEINTERLEAVE = Arr(16, init=[0x00, 0x03, 0x0C, 0x0F, 0x30, 0x33, 0x3C, 0x3F, 0xC0, 0xC3, 0xCC, 0xCF, 0xF0, 0xF3, 0xFC, 0xFF], rom=True)
PRED_COEF = Arr(4, init=[29440, 26112, 21248, 16384], rom=True)
BETA_COEF = Arr(4, init=[30147, 22282, 12124, 6554], rom=True)
SPREAD_FACTOR = Arr(3, init=[15, 10, 5], rom=True)
COMB_GAINS = Arr(9, init=[10048, 7112, 4248, 15200, 8784, 0, 26208, 3280, 0], rom=True)
# the pulse decoder's table as the renderer has it in Y (row bases, a 0, then [low 16, high 16] per entry): read
# where it is, not loaded again
_ROWS, _TAB = _pvq.y_words(SM1_Y_PVQ + 16)
PVQ_Y = Arr(16 + len(_TAB), init=_ROWS + [0] + _TAB, rom=True)
PVQ_Y.addr = SM1_Y_PVQ
PVQ_Y.external = True
ORDTABS = Arr(5, init=[SM1_ORDTAB_PLAIN, SM1_ORDTAB_2, SM1_ORDTAB_4, SM1_ORDTAB_8, SM1_ORDTAB_16], rom=True)

# the decoder's state from frame to frame
OLD_E = Arr(42, signed=True)                  # oldBandE (Q10)
OLD_LOGE = Arr(42, signed=True, init=[-28672] * 42)
OLD_LOGE2 = Arr(42, signed=True, init=[-28672] * 42)
# a frame's arrays
TF_RES = Arr(21, signed=True)
CAP = Arr(21, signed=True)
OFFSETS = Arr(21, signed=True)
FINE_QUANT = Arr(21)
PULSES = Arr(21, signed=True)
FINE_PRIO = Arr(21)
COLLAPSE = Arr(42)
BITS1 = Arr(21, signed=True)
BITS2 = Arr(21, signed=True)
THRESH = Arr(21, signed=True)
TRIM_OFF = Arr(21, bits=24)                   # the trim's offset with the band's boost (OFFSETS)

ch = 2                                        # the channels the frame codes (2 or 1; the ARM writes it)
a_floor = 16                                  # ch << BITRES: a band's least allocation (the frame's)
pf_period = 0
pf_gain = 0
pf_tapset = 0
pf_period_old = 0
pf_gain_old = 0
pf_tapset_old = 0
st_rng_lo = 0
st_rng_hi = 0
# the emitter's state
prev_n = 0
ring = 0
chan = -1
frame_b = 1
bound = 0
move_at0 = -1
move_at1 = -1
move_keep0 = 0
move_keep1 = 0
# band_ctx and split_ctx
ctx_i = 0
ctx_intensity = 0
ctx_spread = 0
ctx_tf_change = 0
ctx_remaining_bits = 0
ctx_avoid_split_noise = 0
s_inv = 0
s_imid = 0
s_iside = 0
s_delta = 0
s_itheta = 0
s_qalloc = 0
s_b = 0
s_fill = 0
# clt_compute_allocation's other results
a_intensity = 0
a_dual_stereo = 0
a_balance = 0


def decoder_reset():
    """A track's start (libopus OPUS_RESET_STATE for what the parser keeps)."""
    global pf_period, pf_gain, pf_tapset, pf_period_old, pf_gain_old, pf_tapset_old, st_rng_lo, st_rng_hi
    for i in range(42):
        OLD_E[i] = 0
        OLD_LOGE[i] = -28672
        OLD_LOGE2[i] = -28672
    pf_period = 0
    pf_gain = 0
    pf_tapset = 0
    pf_period_old = 0
    pf_gain_old = 0
    pf_tapset_old = 0
    st_rng_lo = 0
    st_rng_hi = 0
    em_reset()


def s16(x):
    return ((x + 32768) & 0xFFFF) - 32768


# --- the operation list ------------------------------------------------------------------------------------------------
def room():
    if list_pos() <= SM1_LIST_MAX - OP_MAX:
        return 1
    list_set(SM1_LIST_MAX + 1)
    return 0


def em_reset():
    global prev_n, ring, chan
    prev_n = 0
    ring = 0
    chan = -1


def em_restart():
    global prev_n, chan
    prev_n = 0
    chan = -1


def em_begin(lo, hi):
    global move_at0, move_at1
    list_set(0)
    move_at0 = -1
    move_at1 = -1
    put(SM1_OP_SEED)
    put(lo)
    put(hi)


def em_copy(dst, src, n):
    if room():
        put(SM1_OP_COPY)
        put(dst)
        put(src)
        put(n)


def keep(c, n):
    """The history move of channel c takes at least n samples of history along."""
    global move_keep0, move_keep1
    if c == 0:
        at = move_at0
        kept = move_keep0
    else:
        at = move_at1
        kept = move_keep1
    if at < 0 or n <= kept:
        return
    if n > SM1_HIST:
        n = SM1_HIST
    out = SM1_OUT0 if c == 0 else SM1_OUT1
    list_poke(at + 1, out + SM1_HIST - n)
    list_poke(at + 2, out + SM1_HIST - n + prev_n)
    list_poke(at + 3, n + SM1_OVERLAP)
    if c == 0:
        move_keep0 = n
    else:
        move_keep1 = n


def em_haar(x, N0, stride):
    if room():
        put(SM1_OP_HAAR)
        put(x)
        put(stride)
        put(N0 >> 1)


def em_perm(intl, x, N0, stride, hadamard):
    which = 0
    if hadamard:
        if stride == 2:
            which = 1
        elif stride == 4:
            which = 2
        elif stride == 8:
            which = 3
        else:
            which = 4
    if room():
        put(SM1_OP_INTL if intl else SM1_OP_DEINT)
        put(x)
        put(stride)
        put(N0)
        put(ORDTABS[which])


def em_pvq(x, N, K, lo, hi, gain):
    if not room():
        return
    if N > 255 or K > 255:
        list_set(SM1_LIST_MAX + 1)
        return
    if hi != 0:
        put(SM1_OP_PVQ)
        put(x)
        put(N | K << 8)
        put(lo)
        put(hi)
        put(gain)
    else:
        put(SM1_OP_PVQS)
        put(x)
        put(N | K << 8)
        put(lo)
        put(gain)


def em_exprot(x, length, stride, stride2, c, s):
    n = length >> ilog(stride) - 1           # stride is a power of two
    passes = 0
    if stride2 and n - stride2 > 0:
        passes = passes + 1
    if n - 1 > 0:
        passes = passes + 1
    if passes == 0:
        return
    if not room():
        return
    put(SM1_OP_EXPROT)
    put(x)
    put(n)
    put(stride)
    put(passes)
    if stride2 and n - stride2 > 0:
        nb = n - 2 * stride2
        put(stride2)
        put(-stride2)
        put(n - stride2)
        put(max(nb, 0) + 1)
        put(s)
        put(c)
    if n - 1 > 0:
        put(1)
        put(-1)
        put(n - 1)
        put(max(n - 2, 0) + 1)
        put(c)
        put(s)


def em_zero(x, n):
    if room():
        put(SM1_OP_ZERO)
        put(x)
        put(n)


def em_noise(x, n):
    if room():
        put(SM1_OP_NOISE)
        put(x)
        put(n)


def em_fold(x, lowband, n):
    if room():
        put(SM1_OP_FOLD)
        put(x)
        put(lowband)
        put(n)


def em_renorm(x, n, gain):
    if room():
        put(SM1_OP_RENORM)
        put(x)
        put(n)
        put(gain)


def em_n1(x, sign):
    if room():
        put(SM1_OP_SET)
        put(x)
        put(0xC0 if sign else 0x40)
        put(0)


def em_scale(dst, src, n, c):
    if room():
        put(SM1_OP_SCALE)
        put(dst)
        put(src)
        put(n)
        put(c)


def q15(v):
    return min(max(v, -32768), 32767)


def em_stereo2(x, y, c, sign, mid, side):
    if not room():
        return
    put(SM1_OP_LIN2)
    put(y if c else x)
    put(x)
    put(y)
    if c == 0:
        put(q15(mid))
        put(q15(sign * side))
        put(q15(-sign * side))
        put(q15(mid))
        put(q15(mid))
        put(q15(-sign * side))
        put(q15(sign * side))
        put(q15(mid))
    else:
        put(q15(-side))
        put(q15(-sign * mid))
        put(q15(sign * mid))
        put(q15(-side))
        put(q15(side))
        put(q15(-sign * mid))
        put(q15(sign * mid))
        put(q15(side))


def em_merge(x, y, mid, n):
    if room():
        put(SM1_OP_MERGE)
        put(x)
        put(y)
        put(n)
        put(mid)


def em_neg(y, n):
    if room():
        put(SM1_OP_NEG)
        put(y)
        put(n)


def em_halfsum(a, b, n):
    if room():
        put(SM1_OP_HALFSUM)
        put(a)
        put(b)
        put(n)


def em_anti(x, N0, mask, r):
    allm = 255                                # (1 << (1 << LM)) - 1, LM = 3
    if (mask & allm) == allm:
        return
    if not room():
        return
    put(SM1_OP_ANTI)
    put(N0)
    put(8)
    put(r)
    put(mask & allm)
    put(x)


def transform():
    global chan
    if chan < 0:
        return
    n2 = NF >> (ilog(frame_b) - 1)
    if room():
        put(SM1_OP_IMDCT)
        put(SM1_DESC_960 if n2 == 960 else SM1_DESC_120)
        put(SM1_FFTBUF)
        put((SM1_OUT0 if chan == 0 else SM1_OUT1) + SM1_HIST)
        put(frame_b)
        put(n2)
        put(n2)
    chan = -1


def em_synth(transient, period_old, period, has_comb):
    """sm1_synth, with the history moves sized here: the comb filter's periods are known before the bands (the
    C emitter widens the moves when sm1_comb comes; this gives the same words)."""
    global frame_b, move_at0, move_at1, move_keep0, move_keep1
    frame_b = MF if transient else 1
    for c in range(2):
        r = 0
        if prev_n:
            r = room()
        if r:
            if c == 0:
                move_at0 = list_pos()
                move_keep0 = -1
            else:
                move_at1 = list_pos()
                move_keep1 = -1
            em_copy(0, 0, 0)
            keep(c, max(SM1_HIST - NF, 0))
        elif prev_n == 0:
            em_zero(SM1_OUT0 if c == 0 else SM1_OUT1, SM1_HIST + 960 + SM1_OVERLAP)
    if prev_n == 0:
        em_zero(SM1_X_STATE, 2)


def em_channel(c, bnd):
    global chan, bound
    transform()
    chan = c
    bound = bnd
    em_zero(SM1_FFTBUF, NF)


def em_band(x, j, n, g, shift):
    if shift <= -2:
        g = 16384
        shift = -2
    if n > bound - j:
        n = bound - j
    if shift >= 9:
        F = g >> (shift - 9)
    elif g > 0x7FFFFF >> (9 - shift):
        F = 0x7FFFFF
    else:
        F = g << (9 - shift)
    if n <= 0 or F == 0:
        return
    if not room():
        return
    if frame_b == 1:
        put(SM1_OP_DENORM)
        put(x)
        put(n)
        put(F >> 16)
        put(F)
        put(SM1_DTAB_960 + j)
    else:
        put(SM1_OP_DENORMS)
        put(x)
        put(n >> 3)
        put(F >> 16)
        put(F)
        put(SM1_DTAB_120 + (j >> 3))
        put(8)
        put(SHORT)


def comb_gain(g, tap, k):
    return mul_rshr(g, COMB_GAINS[tap * 3 + k], 15)


def em_comb(c, off, T0, T1, n, g0, g1, tap0, tap1):
    transform()
    if g0 == 0 and g1 == 0:
        return
    if T0 < 15:
        T0 = 15
    if T1 < 15:
        T1 = 15
    at = (SM1_OUT0 if c == 0 else SM1_OUT1) + SM1_HIST + off
    overlap = SM1_OVERLAP
    if g0 == g1 and T0 == T1 and tap0 == tap1:
        overlap = 0
    keep(c, (T0 if overlap and T0 > T1 else T1) + 2)
    if not room():
        return
    if overlap:
        put(SM1_OP_COMBX)
        put(at)
        put(at - T0 - 2)
        put(at - T1 - 2)
        put(SM1_FADE)
        for k in range(3):
            put(comb_gain(g0, tap0, k))
        for k in range(3):
            put(comb_gain(g1, tap1, k))
    if g1 and n - overlap > 0:
        put(SM1_OP_COMBC)
        put(at + overlap)
        put(at + overlap - T1 - 2)
        put(udiv(n - overlap, 5))
        for k in range(3):
            put(comb_gain(g1, tap1, k))


def em_out():
    """The frame's output: OSOS's ring of two buffers, taken in turn."""
    global ring, prev_n
    if room():
        put(SM1_OP_OUTPUT)
        put(NF)
        put(SM1_OUT0 + SM1_HIST)
        put(SM1_OUT1 + SM1_HIST)
        put(0x0880 if ring else 0x0080)
        put(SM1_OP_YSET)
        put(1)
        put(2)
        put(SM1_OP_YSET)
        put(2)
        put(0x800)
        put(SM1_OP_YSET)
        put(4)
        put(0x10)
        put(SM1_OP_YSET)
        put(8 if ring else 6)
        put(2 * NF)
        put(SM1_OP_YSET)
        put(7 if ring else 5)
        put(1)
        put(SM1_OP_END)
    ring = ring ^ 1
    prev_n = NF


def em_silence():
    """A frame whose list ran past its room renders as silence, the history carried on (sm1_silence: the ARM does
    the same with such a frame of its own)."""
    global chan, move_at0, move_at1
    list_set(0)
    move_at0 = -1
    move_at1 = -1
    if prev_n:
        em_copy(SM1_OUT0, SM1_OUT0 + prev_n, SM1_HIST + SM1_OVERLAP)
        em_copy(SM1_OUT1, SM1_OUT1 + prev_n, SM1_HIST + SM1_OVERLAP)
    else:
        em_zero(SM1_OUT0, SM1_HIST + NF + SM1_OVERLAP)
        em_zero(SM1_OUT1, SM1_HIST + NF + SM1_OVERLAP)
        em_zero(SM1_X_STATE, 2)
    em_zero(SM1_OUT0 + SM1_HIST, NF + SM1_OVERLAP)
    em_zero(SM1_OUT1 + SM1_HIST, NF + SM1_OVERLAP)
    chan = -1
    em_out()


# --- mathops / bands helpers ------------------------------------------------------------------------------------------
def bitexact_cos(x):
    x2 = mul_rshr(x, x, 13)
    x2 = (32767 - x2) + frac_mul16(x2, -7651 + frac_mul16(x2, 8277 + frac_mul16(-626, x2)))
    return 1 + x2


def frac_mul16(a, b):
    return mul_rshr(s16(a), s16(b), 15)


def bitexact_log2tan(isin, icos):
    lc = ilog(icos)
    ls = ilog(isin)
    icos = icos << (15 - lc)
    isin = isin << (15 - ls)
    return (ls - lc) * 2048 + frac_mul16(isin, frac_mul16(isin, -2597) + 7932) - frac_mul16(icos, frac_mul16(icos, -2597) + 7932)


def mult16_16_q15(a, b):
    return mul_shr(s16(a), s16(b), 15)


def mult16_16_p15(a, b):
    return mul_rshr(s16(a), s16(b), 15)


def cos_pi_2(x):
    x2 = mult16_16_p15(x, x)
    return s16(1 + min(32766, (32767 - x2) + mult16_16_p15(x2, -7651 + mult16_16_p15(x2, 8277 + mult16_16_p15(-626, x2)))))


def celt_cos_norm(x):
    x = x & 0x1FFFF
    if x > 65536:
        x = 131072 - x
    if x & 0x7FFF:
        if x < 32768:
            return cos_pi_2(x)
        return -cos_pi_2(65536 - x)
    if x & 0xFFFF:
        return 0
    if x & 0x1FFFF:
        return -32767
    return 32767


def celt_rcp_parts(x):
    """celt_rcp(x) = r << (16 - i) (for the x here, below 2^16): returns r and i."""
    i = ilog(x) - 1
    n = (x << (15 - i)) - 32768 if i <= 15 else (x >> (i - 15)) - 32768
    r = s16(30840 + mult16_16_q15(-15420, n))
    r = s16(r - mult16_16_q15(r, s16(mult16_16_q15(r, n) + s16(r - 32768))))
    r = s16(r - s16(1 + mult16_16_q15(r, s16(mult16_16_q15(r, n) + s16(r - 32768)))))
    return r, i


def celt_sqrt_shl(v, sh):
    """celt_sqrt(v << sh) for 0 < v << sh < 2^30, without forming v << sh."""
    k = ((ilog(v) - 1 + sh) >> 1) - 7
    if sh - 2 * k >= 0:
        x = v << (sh - 2 * k)
    else:
        x = v >> (2 * k - sh)
    n = s16(x - 32768)
    rt = s16(23175 + mult16_16_q15(n, s16(11561 + mult16_16_q15(n, s16(-3011 + mult16_16_q15(n, s16(1699 + mult16_16_q15(n, -664))))))))
    if 7 - k >= 0:
        rt = rt >> (7 - k)
    else:
        rt = rt << (k - 7)
    return rt


def celt_exp2_frac(x):
    frac = s16(x << 4)
    return s16(16383 + mult16_16_q15(frac, s16(22804 + mult16_16_q15(frac, s16(14819 + mult16_16_q15(10204, frac))))))


def celt_exp2(x):
    """celt_exp2 (Q10 in, Q16 out), the result saturated to 24 bits (where it is used, anything above 2^16 acts the
    same)."""
    x = s16(x)
    integer = x >> 10
    if integer > 14:
        return 0x7FFFFF
    if integer < -15:
        return 0
    frac = celt_exp2_frac(x - (integer << 10))
    sh = -integer - 2
    if sh >= 0:
        return frac >> sh
    if sh < -7:
        return 0x7FFFFF
    return frac << -sh


def celt_rsqrt_norm(x):
    n = s16(x - 32768)
    r = s16(23557 + mult16_16_q15(n, s16(-13490 + mult16_16_q15(n, 6713))))
    r2 = mult16_16_q15(r, r)
    y = s16(s16(s16(mult16_16_q15(r2, n) + r2) - 16384) << 1)
    return s16(r + mult16_16_q15(r, mult16_16_q15(y, s16(mult16_16_q15(y, 12288) - 16384))))


def get_pulses(i):
    return i if i < 8 else (8 + (i & 7)) << ((i >> 3) - 1)


def bits2pulses(band, LM, bits):
    at = CACHE_INDEX[(LM + 1) * NBE + band]
    lo = 0
    hi = CACHE_BITS[at]
    bits = bits - 1
    for i in range(6):
        mid = (lo + hi + 1) >> 1
        if CACHE_BITS[at + mid] >= bits:
            hi = mid
        else:
            lo = mid
    below = -1 if lo == 0 else CACHE_BITS[at + lo]
    if bits - below <= CACHE_BITS[at + hi] - bits:
        return lo
    return hi


def pulses2bits(band, LM, pulses):
    return 0 if pulses == 0 else CACHE_BITS[CACHE_INDEX[(LM + 1) * NBE + band] + pulses] + 1


# --- the range decoder's composite calls, and 32-bit numbers as two 16-bit halves ---------------------------------------
def ec_uint(ft):
    ft = ft - 1
    ftb = ilog(ft)
    if ftb > 8:
        ftb = ftb - 8
        f2 = (ft >> ftb) + 1
        s = ec_dec_uniform(f2)
        t = (s << ftb) | ec_bits(ftb)
        return min(t, ft)
    return ec_dec_uniform(ft + 1)


def isqrt32(v):
    g = 0
    bshift = (ilog(v) - 1) >> 1
    b = 1 << bshift
    while bshift >= 0:
        t = ((g << 1) + b) << bshift
        if t <= v:
            g = g + b
            v = v - t
        b = b >> 1
        bshift = bshift - 1
    return g


def ec_dec_uniform(ft):
    """ec_dec_uint's step: a symbol of ft equally likely ones, decoded and taken (a runtime routine on the DSP)."""
    s = ec_decode(ft)
    ec_update(s, s + 1, ft)
    return s


def lt32(alo, ahi, blo, bhi):
    return 1 if ahi < bhi or (ahi == bhi and alo < blo) else 0


def pvq_u(a, b):
    """libopus CELT_PVQ_U(a, b) as (low, high) 16 bits."""
    m = min(a, b)
    at = PVQ_Y[m] - SM1_Y_PVQ + 2 * max(a, b)
    return PVQ_Y[at - 1], PVQ_Y[at]


def pvq_index(n, k):
    """decode_pulses' index: ec_dec_uint(V(n, k)) with V = U(n, k) + U(n, k + 1) up to 32 bits, as (low, high)."""
    alo, ahi = pvq_u(n, k)
    blo, bhi = pvq_u(n, k + 1)
    flo = alo + blo
    fhi = ahi + bhi + (flo >> 16)
    flo = flo & 0xFFFF
    if flo == 0:                              # ft = V - 1
        flo = 0xFFFF
        fhi = fhi - 1
    else:
        flo = flo - 1
    if fhi == 0:
        ftb = ilog(flo)
    else:
        ftb = ilog(fhi) + 16
    if ftb <= 8:
        s = ec_dec_uniform(flo + 1)
        return s, 0
    ftb = ftb - 8
    if ftb < 16:
        f2 = ((fhi << (16 - ftb)) | (flo >> ftb)) + 1
    else:
        f2 = (fhi >> (ftb - 16)) + 1
    s = ec_dec_uniform(f2)
    if ftb <= 16:
        b = ec_bits(ftb)
        tlo = ((s << ftb) | b) & 0xFFFF       # (s << ftb can reach bit 23: only its low 16 bits are taken)
        thi = s >> (16 - ftb)
    else:
        tlo = ec_bits(16)
        thi = ec_bits(ftb - 16) | (s << (ftb - 16))
    if lt32(flo, fhi, tlo, thi):              # (a corrupt stream: libopus returns ft)
        return flo, fhi
    return tlo, thi


def pvq_mask(n, k, B, ilo, ihi):
    """libopus cwrsi run on the index, keeping only which of the B blocks get a pulse (extract_collapse_mask). One
    search for both of cwrsi's cases: the pulses at a place are how far k steps down until U(n, k) <= the index."""
    n0 = n >> (ilog(B) - 1)
    mask = 0
    bit = 1                                   # the block of the place at hand, and how many places it still has
    left = n0
    while n > 2:
        plo, phi = pvq_u(n, k + 1)
        if lt32(ilo, ihi, plo, phi) == 0:     # (the sign)
            ilo = ilo - plo
            ihi = ihi - phi + (ilo >> 16)
            ilo = ilo & 0xFFFF
        k0 = k
        plo, phi = pvq_u(n, k)
        while lt32(ilo, ihi, plo, phi):
            k = k - 1
            plo, phi = pvq_u(n, k)
        ilo = ilo - plo
        ihi = ihi - phi + (ilo >> 16)
        ilo = ilo & 0xFFFF
        if k0 != k:
            mask = mask | bit
        n = n - 1
        left = left - 1
        if left == 0:
            left = n0
            bit = bit << 1
    p = 2 * k + 1                             # n == 2: the index is below 4 k + 2 now
    if ilo >= p:
        ilo = ilo - p
    k0 = k
    k = (ilo + 1) >> 1
    if k0 != k:
        mask = mask | bit
    if k:
        if left == 1:
            bit = bit << 1
        mask = mask | bit
    return mask


# --- energies ---------------------------------------------------------------------------------------------------------
def laplace_decode(fs, decay):
    val = 0
    fm = ec_decode_bin(15)
    fl = 0
    if fm >= fs:
        val = 1
        fl = fs
        fs = mul_shr(32768 - 32 - fs, 16384 - decay, 15) + 1
        while fs > 1 and fm >= fl + 2 * fs:
            fs = fs * 2
            fl = fl + fs
            fs = mul_shr(fs - 2, decay, 15) + 1
            val = val + 1
        if fs <= 1:
            di = (fm - fl) >> 1
            val = val + di
            fl = fl + 2 * di
        if fm < fl + fs:
            val = -val
        else:
            fl = fl + fs
    ec_update(fl, min(fl + fs, 32768), 32768)
    return val


def unquant_coarse_energy(end, intra, budget):
    if intra:
        coef = 0
        beta = 4915
    else:
        beta = BETA_COEF[LMF]
        coef = PRED_COEF[LMF]
    pm = (LMF * 2 + intra) * 42
    prev0 = 0
    prev1 = 0
    for i in range(end):
        for c in range(ch):
            tell = ec_tell()
            if budget - tell >= 15:
                pi = 2 * min(i, 20)
                qi = laplace_decode(E_PROB[pm + pi] << 7, E_PROB[pm + pi + 1] << 6)
            elif budget - tell >= 2:
                qi = ec_icdf(SMALL_ENERGY_ICDF, 2)
                qi = (qi >> 1) ^ -(qi & 1)
            elif budget - tell >= 1:
                qi = -ec_bit_logp(1)
            else:
                qi = -1
            k = i + c * NBE
            old = OLD_E[k]
            if ch == 1:                       # (a mono frame starts from the louder of the two channels' energies)
                old = max(old, OLD_E[NBE + i])
            old = max(-9216, old)
            prev = prev1 if c else prev0
            tmp = mul_rshr(coef, old, 8) + prev + (qi << 17)
            tmp = max(-3670016, tmp)
            OLD_E[k] = tmp + 64 >> 7
            prev = prev + (qi << 17) - beta * ((qi << 10) + 128 >> 8)
            if c:
                prev1 = prev
            else:
                prev0 = prev


def unquant_fine_energy(end):
    for i in range(end):
        f = FINE_QUANT[i]
        if f > 0:
            for c in range(ch):
                q2 = ec_bits(f)
                offset = ((q2 << 10) + 512 >> f) - 512
                OLD_E[i + c * NBE] = OLD_E[i + c * NBE] + offset


def unquant_energy_finalise(end, bits_left):
    for prio in range(2):
        i = 0
        while i < end and bits_left >= ch:
            if FINE_QUANT[i] < 8 and FINE_PRIO[i] == prio:
                for c in range(ch):
                    q2 = ec_bits(1)
                    offset = ((q2 << 10) - 512) >> (FINE_QUANT[i] + 1)
                    OLD_E[i + c * NBE] = OLD_E[i + c * NBE] + offset
                    bits_left = bits_left - 1
            i = i + 1


def tf_decode(end, transient, budget):
    tell = ec_tell()
    logp = 2 if transient else 4
    rsv = 1 if tell + logp + 1 <= budget else 0
    budget = budget - rsv
    changed = 0
    curr = 0
    for i in range(end):
        if tell + logp <= budget:
            curr = curr ^ ec_bit_logp(logp)
            tell = ec_tell()
            changed = changed | curr
        TF_RES[i] = curr
        logp = 4 if transient else 5
    sel = 0
    base = LMF * 8 + 4 * transient
    if rsv and TF_SELECT[base + changed] != TF_SELECT[base + 2 + changed]:
        sel = ec_bit_logp(1)
    for i in range(end):
        TF_RES[i] = TF_SELECT[base + 2 * sel + TF_RES[i]]


# --- allocation (rate.c) ----------------------------------------------------------------------------------------------
def bits_search(end, total):
    """The interpolation point between BITS1 and BITS2 (64ths) whose bits fit in total (a hand-written routine on the
    DSP for all 21 bands)."""
    lo = 0
    hi = 64
    for i in range(6):
        mid = (lo + hi) >> 1
        psum = 0
        done = 0
        for j in range(end - 1, -1, -1):
            tmp = BITS1[j] + (mid * BITS2[j] >> 6)
            if tmp >= THRESH[j] or done:
                done = 1
                psum = psum + min(tmp, CAP[j])
            elif tmp >= a_floor:
                psum = psum + a_floor
        if psum > total:
            hi = mid
        else:
            lo = mid
    return lo


def bits_search_all(total, floor):
    """(The routine takes the floor, a_floor, as its second argument.)"""
    return bits_search(NBE, total)


def interp_bits2pulses(end, skip_start, total, skip_rsv, intensity_rsv, dual_stereo_rsv):
    global a_intensity, a_dual_stereo, a_balance
    alloc_floor = a_floor
    logM = LMF << BITRES
    if end == NBE:
        lo = bits_search_all(total, a_floor)
    else:
        lo = bits_search(end, total)
    psum = 0
    done = 0
    for j in range(end - 1, -1, -1):
        tmp = BITS1[j] + (lo * BITS2[j] >> 6)
        if tmp < THRESH[j] and not done:
            if tmp >= alloc_floor:
                tmp = alloc_floor
            else:
                tmp = 0
        else:
            done = 1
        tmp = min(tmp, CAP[j])
        PULSES[j] = tmp
        psum = psum + tmp
    coded = end
    while 1:
        j = coded - 1
        if j <= skip_start:
            total = total + skip_rsv
            break
        left = total - psum
        percoeff = udiv(left, EBANDS[coded])
        left = left - EBANDS[coded] * percoeff
        rem = max(left - EBANDS[j], 0)
        band_width = EBANDS[coded] - EBANDS[j]
        band_bits = PULSES[j] + percoeff * band_width + rem
        if band_bits >= max(THRESH[j], alloc_floor + (1 << BITRES)):
            if ec_bit_logp(1):
                break
            psum = psum + (1 << BITRES)
            band_bits = band_bits - (1 << BITRES)
        psum = psum - (PULSES[j] + intensity_rsv)
        if intensity_rsv > 0:
            intensity_rsv = LOG2_FRAC[j]
        psum = psum + intensity_rsv
        if band_bits >= alloc_floor:
            psum = psum + alloc_floor
            PULSES[j] = alloc_floor
        else:
            PULSES[j] = 0
        coded = coded - 1
    if intensity_rsv > 0:
        a_intensity = ec_uint(coded + 1)
    else:
        a_intensity = 0
    if a_intensity <= 0:
        total = total + dual_stereo_rsv
        dual_stereo_rsv = 0
    if dual_stereo_rsv > 0:
        a_dual_stereo = ec_bit_logp(1)
    else:
        a_dual_stereo = 0
    left = total - psum
    percoeff = udiv(left, EBANDS[coded])
    left = left - EBANDS[coded] * percoeff
    for j in range(coded):
        PULSES[j] = PULSES[j] + percoeff * (EBANDS[j + 1] - EBANDS[j])
    for j in range(coded):
        tmp = min(left, EBANDS[j + 1] - EBANDS[j])
        PULSES[j] = PULSES[j] + tmp
        left = left - tmp
    balance = 0
    for j in range(coded):
        N0 = EBANDS[j + 1] - EBANDS[j]
        N = N0 << LMF
        bit = PULSES[j] + balance
        if N > 1:
            excess = max(bit - CAP[j], 0)
            PULSES[j] = bit - excess
            den = ch * N
            if N > 2 and not a_dual_stereo and j < a_intensity:   # (a mono frame's a_intensity is 0)
                den = den + 1
            NClogN = den * (LOGN[j] + logM)
            offset = (NClogN >> 1) - den * 21
            if N == 2:
                offset = offset + (den << BITRES >> 2)
            if PULSES[j] + offset < den * 2 << BITRES:
                offset = offset + (NClogN >> 2)
            elif PULSES[j] + offset < den * 3 << BITRES:
                offset = offset + (NClogN >> 3)
            e = max(0, PULSES[j] + offset + (den << (BITRES - 1)))
            e = udiv(e, den) >> BITRES
            if ch * e > (PULSES[j] >> BITRES):
                e = PULSES[j] >> (ch - 1) >> BITRES
            e = min(e, 8)
            FINE_PRIO[j] = 1 if e * (den << BITRES) >= PULSES[j] + offset else 0
            PULSES[j] = PULSES[j] - (ch * e << BITRES)
        else:
            excess = max(0, bit - alloc_floor)
            PULSES[j] = bit - excess
            e = 0
            FINE_PRIO[j] = 1
        if excess > 0:
            extra_fine = min(excess >> (ch - 1 + BITRES), 8 - e)
            e = e + extra_fine
            extra_bits = extra_fine * ch << BITRES
            FINE_PRIO[j] = 1 if extra_bits >= excess - balance else 0
            excess = excess - extra_bits
        FINE_QUANT[j] = e
        balance = excess
    a_balance = balance
    for j in range(coded, end):
        FINE_QUANT[j] = PULSES[j] >> (ch - 1) >> BITRES
        PULSES[j] = 0
        FINE_PRIO[j] = 1 if FINE_QUANT[j] < 1 else 0
    return coded


def alloc_search(end, total):
    """The first allocation row (1 .. 11) whose bits do not fit in total (a hand-written routine on the DSP for all 21
    bands). A band's bits: its row entry with the trim's offset, at least 0, and its boost."""
    lo = 1
    hi = 10
    while lo <= hi:
        done = 0
        psum = 0
        mid = (lo + hi) >> 1
        for j in range(end - 1, -1, -1):
            bitsj = max(OFFSETS[j], ALLOCW[mid * NBE + j] * ch + TRIM_OFF[j])
            if bitsj >= THRESH[j] or done:
                done = 1
                psum = psum + min(bitsj, CAP[j])
            elif bitsj >= a_floor:
                psum = psum + a_floor
        if psum > total:
            hi = mid - 1
        else:
            lo = mid + 1
    return lo


def alloc_search_all(total, floor):
    """(The routine takes the floor, a_floor, as its second argument.)"""
    return alloc_search(NBE, total)


def compute_allocation(end, alloc_trim, total):
    total = max(total, 0)
    skip_start = 0
    skip_rsv = 8 if total >= 8 else 0
    total = total - skip_rsv
    intensity_rsv = 0
    dual_stereo_rsv = 0
    if ch == 2:
        intensity_rsv = LOG2_FRAC[end]
        if intensity_rsv > total:
            intensity_rsv = 0
        else:
            total = total - intensity_rsv
            dual_stereo_rsv = 8 if total >= 8 else 0
            total = total - dual_stereo_rsv
    # (ch w (trim - 5 - LM) (end - j - 1) << (LM + BITRES)) >> 6 with LM = 3; w << LM is never 1
    trim = ch * (alloc_trim - 5 - LMF)
    for j in range(end):
        w = EBANDS[j + 1] - EBANDS[j]
        THRESH[j] = max(a_floor, (3 * w << LMF << BITRES) >> 4)
        TRIM_OFF[j] = OFFSETS[j] + w * trim * (end - j - 1)
    if end == NBE:
        lo = alloc_search_all(total, a_floor)
    else:
        lo = alloc_search(end, total)
    hi = lo
    lo = lo - 1
    for j in range(end):
        b1 = 0
        if lo > 0:
            b1 = max(OFFSETS[j], ALLOCW[lo * NBE + j] * ch + TRIM_OFF[j])
        if hi >= 11:
            b2 = max(OFFSETS[j], CAP[j] + TRIM_OFF[j])                   # (CAP > 0)
        else:
            b2 = max(OFFSETS[j], ALLOCW[hi * NBE + j] * ch + TRIM_OFF[j])
        if OFFSETS[j] > 0:
            skip_start = j
        BITS1[j] = b1
        BITS2[j] = max(0, b2 - b1)
    return interp_bits2pulses(end, skip_start, total, skip_rsv, intensity_rsv, dual_stereo_rsv)


# --- the bands (bands.c, vq.c) ----------------------------------------------------------------------------------------
def compute_qn(N, b, offset, pulse_cap, stereo):
    N2 = 2 * N - 1
    if stereo and N == 2:
        N2 = N2 - 1
    qb = sdiv(b + N2 * offset, N2)
    qb = min(b - pulse_cap - (4 << BITRES), qb)
    qb = min(8 << BITRES, qb)
    if qb < (1 << BITRES >> 1):
        return 1
    qn = EXP2_TABLE8[qb & 7] >> (14 - (qb >> BITRES))
    return (qn + 1) >> 1 << 1


def compute_theta(N, b, B, B0, LM, stereo, fill):
    """Results in s_*: inv, imid, iside, delta, itheta, qalloc, and the updated b and fill."""
    global s_inv, s_imid, s_iside, s_delta, s_itheta, s_qalloc, s_b, s_fill
    itheta = 0
    inv = 0
    pulse_cap = LOGN[ctx_i] + LM * 8
    offset = (pulse_cap >> 1) - (16 if stereo and N == 2 else 4)
    qn = compute_qn(N, b, offset, pulse_cap, stereo)
    if stereo and ctx_i >= ctx_intensity:
        qn = 1
    tell = ec_tell_frac()
    if qn != 1:
        if stereo and N > 2:
            x0 = qn >> 1
            ft = 3 * (x0 + 1) + x0
            fs = ec_decode(ft)
            if fs < (x0 + 1) * 3:
                x = udiv(fs, 3)
            else:
                x = x0 + 1 + (fs - (x0 + 1) * 3)
            if x <= x0:
                ec_update(3 * x, 3 * (x + 1), ft)
            else:
                ec_update((x - 1 - x0) + (x0 + 1) * 3, (x - x0) + (x0 + 1) * 3, ft)
            itheta = x
        elif B0 > 1 or stereo:
            itheta = ec_uint(qn + 1)
        else:
            h = qn >> 1
            ft = (h + 1) * (h + 1)
            fm = ec_decode(ft)
            if fm < (h * (h + 1) >> 1):
                itheta = (isqrt32(8 * fm + 1) - 1) >> 1
                fs = itheta + 1
                fl = itheta * (itheta + 1) >> 1
            else:
                itheta = (2 * (qn + 1) - isqrt32(8 * (ft - fm - 1) + 1)) >> 1
                fs = qn + 1 - itheta
                fl = ft - ((qn + 1 - itheta) * (qn + 2 - itheta) >> 1)
            ec_update(fl, fl + fs, ft)
        itheta = udiv(itheta << 14, qn)
    elif stereo:
        if b > 2 << BITRES and ctx_remaining_bits > 2 << BITRES:
            inv = ec_bit_logp(2)
        else:
            inv = 0
        itheta = 0
    qalloc = ec_tell_frac() - tell
    b = b - qalloc
    if itheta == 0:
        imid = 32767
        iside = 0
        fill = fill & ((1 << B) - 1)
        delta = -16384
    elif itheta == 16384:
        imid = 0
        iside = 32767
        fill = fill & (((1 << B) - 1) << B)
        delta = 16384
    else:
        imid = bitexact_cos(itheta)
        iside = bitexact_cos(16384 - itheta)
        delta = frac_mul16((N - 1) << 7, bitexact_log2tan(iside, imid))
    s_inv = inv
    s_imid = imid
    s_iside = iside
    s_delta = delta
    s_itheta = itheta
    s_qalloc = qalloc
    s_b = b
    s_fill = fill


def quant_band_n1(X, Y, stereo, lowband_out):
    global ctx_remaining_bits
    x = X
    for c in range(1 + stereo):
        sign = 0
        if ctx_remaining_bits >= 1 << BITRES:
            sign = ec_bits(1)
            ctx_remaining_bits = ctx_remaining_bits - (1 << BITRES)
        em_n1(x, sign)
        x = Y
    if lowband_out:
        em_scale(lowband_out, X, 1, 2048)
    return 1


def exp_rotation(X, length, stride, K, spread):
    if 2 * K >= length or spread == 0:
        return
    factor = SPREAD_FACTOR[spread - 1]
    r, i = celt_rcp_parts(length + factor * K)
    gain = mul_shr(32767 * length, r, 15 + i)
    theta = mult16_16_q15(gain, gain) >> 1
    c = celt_cos_norm(theta)
    s = celt_cos_norm(32767 - theta)
    stride2 = 0
    if length >= 8 * stride:
        stride2 = 1
        while (stride2 * stride2 + stride2) * stride + (stride >> 2) < length:
            stride2 = stride2 + 1
    em_exprot(X, length, stride, stride2, c, s)


def alg_unquant(X, N, K, spread, B, gain):
    lo, hi = pvq_index(N, K)
    em_pvq(X, N, K, lo, hi, gain)
    exp_rotation(X, N, B, K, spread)
    if B <= 1:
        return 1
    return pvq_mask(N, K, B, lo, hi)


def quant_partition(X, N, b, B, lowband, LM, gain, fill):
    global ctx_remaining_bits
    cm = 0
    at = CACHE_INDEX[(LM + 1) * NBE + ctx_i]
    if LM != -1 and b > CACHE_BITS[at + CACHE_BITS[at]] + 12 and N > 2:
        B0 = B
        N = N >> 1
        Y = X + N
        LM = LM - 1
        if B == 1:
            fill = (fill & 1) | (fill << 1)
        B = (B + 1) >> 1
        compute_theta(N, b, B, B0, LM, 0, fill)
        b = s_b
        fill = s_fill
        imid = s_imid
        iside = s_iside
        delta = s_delta
        itheta = s_itheta
        if B0 > 1 and (itheta & 0x3FFF):
            if itheta > 8192:
                delta = delta - (delta >> (4 - LM))
            else:
                delta = min(0, delta + (N << BITRES >> (5 - LM)))
        mbits = b - delta                    # (b - delta) / 2 as C divides: towards zero
        mbits = max(0, min(b, (mbits - (mbits >> 23)) >> 1))
        sbits = b - mbits
        ctx_remaining_bits = ctx_remaining_bits - s_qalloc
        next_lowband2 = 0
        if lowband:
            next_lowband2 = lowband + N
        rebalance = ctx_remaining_bits
        if mbits >= sbits:
            cm = quant_partition(X, N, mbits, B, lowband, LM, mult16_16_p15(gain, imid), fill)
            rebalance = mbits - (rebalance - ctx_remaining_bits)
            if rebalance > 3 << BITRES and itheta != 0:
                sbits = sbits + rebalance - (3 << BITRES)
            cm = cm | (quant_partition(Y, N, sbits, B, next_lowband2, LM, mult16_16_p15(gain, iside), fill >> B) << (B0 >> 1))
        else:
            cm = quant_partition(Y, N, sbits, B, next_lowband2, LM, mult16_16_p15(gain, iside), fill >> B) << (B0 >> 1)
            rebalance = sbits - (rebalance - ctx_remaining_bits)
            if rebalance > 3 << BITRES and itheta != 16384:
                mbits = mbits + rebalance - (3 << BITRES)
            cm = cm | quant_partition(X, N, mbits, B, lowband, LM, mult16_16_p15(gain, imid), fill)
        return cm
    q = bits2pulses(ctx_i, LM, b)
    curr_bits = pulses2bits(ctx_i, LM, q)
    ctx_remaining_bits = ctx_remaining_bits - curr_bits
    while ctx_remaining_bits < 0 and q > 0:
        ctx_remaining_bits = ctx_remaining_bits + curr_bits
        q = q - 1
        curr_bits = pulses2bits(ctx_i, LM, q)
        ctx_remaining_bits = ctx_remaining_bits - curr_bits
    if q != 0:
        return alg_unquant(X, N, get_pulses(q), ctx_spread, B, gain)
    cm_mask = (1 << B) - 1
    fill = fill & cm_mask
    if fill == 0:
        em_zero(X, N)
        return 0
    if lowband == 0:
        em_noise(X, N)
        cm = cm_mask
    else:
        em_fold(X, lowband, N)
        cm = fill
    em_renorm(X, N, gain)
    return cm


def quant_band(X, N, b, B, lowband, LM, lowband_out, gain, lowband_scratch, fill):
    N0 = N
    B0 = B
    time_divide = 0
    recombine = 0
    longBlocks = 1 if B0 == 1 else 0
    N_B = N >> (ilog(B) - 1)
    if N == 1:
        return quant_band_n1(X, 0, 0, lowband_out)
    tf_change = ctx_tf_change
    if tf_change > 0:
        recombine = tf_change
    if lowband_scratch and lowband and (recombine or ((N_B & 1) == 0 and tf_change < 0) or B0 > 1):
        em_copy(lowband_scratch, lowband, N)
        lowband = lowband_scratch
    for k in range(recombine):
        if lowband:
            em_haar(lowband, N >> k, 1 << k)
        fill = BIT_INTERLEAVE[fill & 0xF] | (BIT_INTERLEAVE[fill >> 4] << 2)
    B = B >> recombine
    N_B = N_B << recombine
    while (N_B & 1) == 0 and tf_change < 0:
        if lowband:
            em_haar(lowband, N_B, B)
        fill = fill | (fill << B)
        B = B << 1
        N_B = N_B >> 1
        time_divide = time_divide + 1
        tf_change = tf_change + 1
    B0 = B
    N_B0 = N_B
    if B0 > 1 and lowband:
        em_perm(0, lowband, N_B >> recombine, B0 << recombine, longBlocks)
    cm = quant_partition(X, N, b, B, lowband, LM, gain, fill)
    if B0 > 1:
        em_perm(1, X, N_B >> recombine, B0 << recombine, longBlocks)
    N_B = N_B0
    B = B0
    for k in range(time_divide):
        B = B >> 1
        N_B = N_B << 1
        cm = cm | (cm >> B)
        em_haar(X, N_B, B)
    for k in range(recombine):
        cm = BIT_DEINTERLEAVE[cm]
        em_haar(X, N0 >> k, 1 << k)
    B = B << recombine
    if lowband_out:
        em_scale(lowband_out, X, N0, celt_sqrt_shl(N0, 22))
    return cm & ((1 << B) - 1)


def quant_band_stereo(X, Y, N, b, B, lowband, LM, lowband_out, lowband_scratch, fill):
    global ctx_remaining_bits
    if N == 1:
        return quant_band_n1(X, Y, 1, lowband_out)
    orig_fill = fill
    compute_theta(N, b, B, B, LM, 1, fill)
    b = s_b
    fill = s_fill
    inv = s_inv
    mid = s_imid
    side = s_iside
    delta = s_delta
    itheta = s_itheta
    if N == 2:
        mbits = b
        sbits = 0
        if itheta != 0 and itheta != 16384:
            sbits = 1 << BITRES
        mbits = mbits - sbits
        c = 1 if itheta > 8192 else 0
        ctx_remaining_bits = ctx_remaining_bits - (s_qalloc + sbits)
        x2 = Y if c else X
        sign = 0
        if sbits:
            sign = ec_bits(1)
        sign = 1 - 2 * sign
        cm = quant_band(x2, N, mbits, B, lowband, LM, lowband_out, 32767, lowband_scratch, orig_fill)
        em_stereo2(X, Y, c, sign, mid, side)
    else:
        mbits = b - delta                    # (b - delta) / 2 as C divides: towards zero
        mbits = max(0, min(b, (mbits - (mbits >> 23)) >> 1))
        sbits = b - mbits
        ctx_remaining_bits = ctx_remaining_bits - s_qalloc
        rebalance = ctx_remaining_bits
        if mbits >= sbits:
            cm = quant_band(X, N, mbits, B, lowband, LM, lowband_out, 32767, lowband_scratch, fill)
            rebalance = mbits - (rebalance - ctx_remaining_bits)
            if rebalance > 3 << BITRES and itheta != 0:
                sbits = sbits + rebalance - (3 << BITRES)
            cm = cm | quant_band(Y, N, sbits, B, 0, LM, 0, side, 0, fill >> B)
        else:
            cm = quant_band(Y, N, sbits, B, 0, LM, 0, side, 0, fill >> B)
            rebalance = sbits - (rebalance - ctx_remaining_bits)
            if rebalance > 3 << BITRES and itheta != 16384:
                mbits = mbits + rebalance - (3 << BITRES)
            cm = cm | quant_band(X, N, mbits, B, lowband, LM, lowband_out, 32767, lowband_scratch, fill)
    if N != 2:
        em_merge(X, Y, mid, N)
    if inv:
        em_neg(Y, N)
    return cm


def quant_all_bands(end, shortBlocks, spread, dual_stereo, intensity, total_bits, balance, codedBands):
    global ctx_i, ctx_intensity, ctx_spread, ctx_tf_change, ctx_remaining_bits, ctx_avoid_split_noise
    B = MF if shortBlocks else 1
    norm = NORM_
    norm2 = NORM_ + MF * EBANDS[NBE - 1]
    lowband_offset = 0
    update_lowband = 1
    ctx_intensity = intensity
    ctx_spread = spread
    ctx_avoid_split_noise = 1 if B > 1 else 0
    em_begin(st_rng_lo, st_rng_hi)
    for i in range(end):
        ctx_i = i
        last = 1 if i == end - 1 else 0
        X = XB_ + MF * EBANDS[i]
        Y = XB_ + NF + MF * EBANDS[i]
        N = MF * (EBANDS[i + 1] - EBANDS[i])
        tell = ec_tell_frac()
        if i != 0:
            balance = balance - tell
        ctx_remaining_bits = total_bits - tell - 1
        if i <= codedBands - 1:
            curr_balance = sdiv(balance, min(3, codedBands - i))
            b = max(0, min(16383, min(ctx_remaining_bits + 1, PULSES[i] + curr_balance)))
        else:
            b = 0
        if (MF * EBANDS[i] - N >= 0 or i == 1) and (update_lowband or lowband_offset == 0):
            lowband_offset = i
        tf_change = TF_RES[i]
        ctx_tf_change = tf_change
        lowband_scratch = XB_ + MF * EBANDS[NBE - 1]
        if last:
            lowband_scratch = 0
        effective_lowband = -1
        if lowband_offset != 0 and (spread != 3 or B > 1 or tf_change < 0):
            effective_lowband = max(0, MF * EBANDS[lowband_offset] - N)
            fold_start = lowband_offset - 1
            while MF * EBANDS[fold_start] > effective_lowband:
                fold_start = fold_start - 1
            fold_end = lowband_offset
            while fold_end < i and MF * EBANDS[fold_end] < effective_lowband + N:
                fold_end = fold_end + 1
            x_cm = 0
            y_cm = 0
            fi = fold_start
            while 1:
                x_cm = x_cm | COLLAPSE[fi * 2]        # (a mono frame keeps its masks in both places)
                y_cm = y_cm | COLLAPSE[fi * 2 + 1]
                fi = fi + 1
                if fi >= fold_end:
                    break
        else:
            x_cm = (1 << B) - 1
            y_cm = x_cm
        if dual_stereo and i == intensity:
            dual_stereo = 0
            em_halfsum(norm, norm2, MF * EBANDS[i])
        lb = 0
        lb2 = 0
        if effective_lowband != -1:
            lb = norm + effective_lowband
            lb2 = norm2 + effective_lowband
        lo1 = 0
        lo2 = 0
        if not last:
            lo1 = norm + MF * EBANDS[i]
            lo2 = norm2 + MF * EBANDS[i]
        if dual_stereo or ch == 1:
            # (a mono frame: its one channel as dual stereo's first, with all the band's bits; x_cm is x_cm | y_cm)
            x_cm = quant_band(X, N, b >> (ch - 1), B, lb, LMF, lo1, 32767, lowband_scratch, x_cm)
            if ch == 1:
                y_cm = x_cm
            else:
                y_cm = quant_band(Y, N, b >> 1, B, lb2, LMF, lo2, 32767, lowband_scratch, y_cm)
        else:
            x_cm = quant_band_stereo(X, Y, N, b, B, lb, LMF, lo1, lowband_scratch, x_cm | y_cm)
            y_cm = x_cm
        COLLAPSE[i * 2] = x_cm & 0xFF
        COLLAPSE[i * 2 + 1] = y_cm & 0xFF
        balance = balance + PULSES[i] + tell
        update_lowband = 1 if b > (N << BITRES) else 0
        ctx_avoid_split_noise = 0


def anti_collapse(end):
    other = (2 - ch) * NBE
    for i in range(end):
        N0 = EBANDS[i + 1] - EBANDS[i]
        depth = udiv(1 + PULSES[i], N0) >> LMF
        thresh32 = celt_exp2(-s16(depth << 7)) >> 1
        thresh = mul_shr(16384, min(32767, thresh32), 15)
        t = N0 << LMF
        shift = (ilog(t) - 1) >> 1
        t = t << ((7 - shift) << 1)
        sqrt_1 = celt_rsqrt_norm(t)
        for c in range(ch):
            k = c * NBE + i
            prev1 = max(OLD_LOGE[k], OLD_LOGE[k + other])     # (a mono frame: the louder of the two channels')
            prev2 = max(OLD_LOGE2[k], OLD_LOGE2[k + other])
            Ediff = OLD_E[k] - min(prev1, prev2)
            Ediff = max(0, Ediff)
            if Ediff < 16384:
                r32 = celt_exp2(-Ediff) >> 1
                r = 2 * min(16383, r32)
            else:
                r = 0
            r = mul_shr(23170, min(23169, r), 14)
            r = min(thresh, r) >> 1
            r = mult16_16_q15(sqrt_1, r) >> shift
            x = XB_ + c * NF + (EBANDS[i] << LMF)
            em_anti(x, N0, COLLAPSE[i * 2 + c], r)
            if COLLAPSE[i * 2 + c] != 255:
                em_renorm(x, N0 << LMF, 32767)


def synthesis(end, transient):
    """(A mono frame: both output channels from the one coded channel, its spectrum and energies; the energies go to
    the other channel's too, for a frame of two after it.)"""
    em_synth(transient, 0, 0, 0)
    for c in range(2):
        em_channel(c, MF * EBANDS[end])
        cc = c & (ch - 1)                     # the coded channel
        for i in range(end):
            j = MF * EBANDS[i]
            lg = OLD_E[cc * NBE + i]
            if ch == 1:
                OLD_E[NBE + i] = lg
            lg = lg + (EMEANS[i] << 6)
            lg = min(max(lg, -32768), 32767)
            shift = 16 - (lg >> 10)
            if shift > 31:
                shift = 0
                g = 0
            else:
                g = celt_exp2_frac(lg & 1023)
            em_band(XB_ + cc * NF + j, j, MF * EBANDS[i + 1] - j, g, shift)


# --- the frame --------------------------------------------------------------------------------------------------------
def decode_frame(length, end):
    """One CELT frame of `length` bytes (PKT), bands 0 .. end. The list: rt.LIST[0 .. list_pos())."""
    global pf_period, pf_gain, pf_tapset, pf_period_old, pf_gain_old, pf_tapset_old, st_rng_lo, st_rng_hi, a_floor
    if length <= 1:
        em_silence()                           # a lost or empty frame: silence, the history carried on
        return 1
    ec_init(length)
    total_bits = length * 8
    tell = ec_tell()
    silence = 0
    if tell >= total_bits:
        silence = 1
    elif tell == 1:
        silence = ec_bit_logp(15)
    if silence:
        tell = total_bits                      # (every bit taken as read: the frame decodes as libopus's does)
        ec_skip_to(total_bits)
    a_floor = ch << BITRES
    postfilter_gain = 0
    postfilter_pitch = 0
    postfilter_tapset = 0
    if tell + 16 <= total_bits:
        if ec_bit_logp(1):
            octave = ec_uint(6)
            postfilter_pitch = (16 << octave) + ec_bits(4 + octave) - 1
            qg = ec_bits(3)
            if ec_tell() + 2 <= total_bits:
                postfilter_tapset = ec_icdf(TAPSET_ICDF, 2)
            postfilter_gain = 3072 * (qg + 1)
        tell = ec_tell()
    transient = 0
    if tell + 3 <= total_bits:
        transient = ec_bit_logp(3)
        tell = ec_tell()
    intra = 0
    if tell + 3 <= total_bits:
        intra = ec_bit_logp(3)
    unquant_coarse_energy(end, intra, total_bits)
    tf_decode(end, transient, total_bits)
    tell = ec_tell()
    spread = 2
    if tell + 4 <= total_bits:
        spread = ec_icdf(SPREAD_ICDF, 5)
    caps = NBE * (2 * LMF - 1 + ch)
    for i in range(NBE):
        CAP[i] = (CACHE_CAPS[caps + i] + 64) * ch * ((EBANDS[i + 1] - EBANDS[i]) << LMF) >> 2
    dynalloc_logp = 6
    total_bits = total_bits << BITRES
    tell = ec_tell_frac()
    for i in range(end):
        width = ch * (EBANDS[i + 1] - EBANDS[i]) << LMF
        quanta = min(width << BITRES, max(6 << BITRES, width))
        loop_logp = dynalloc_logp
        boost = 0
        while tell + (loop_logp << BITRES) < total_bits and boost < CAP[i]:
            flag = ec_bit_logp(loop_logp)
            tell = ec_tell_frac()
            if not flag:
                break
            boost = boost + quanta
            total_bits = total_bits - quanta
            loop_logp = 1
        OFFSETS[i] = boost
        if boost > 0:
            dynalloc_logp = max(2, dynalloc_logp - 1)
    for i in range(end, NBE):
        OFFSETS[i] = 0
    alloc_trim = 5
    if tell + (6 << BITRES) <= total_bits:
        alloc_trim = ec_icdf(TRIM_ICDF, 7)
    bits = (length * 8 << BITRES) - ec_tell_frac() - 1
    anti_collapse_rsv = 0
    if transient and bits >= (LMF + 2) << BITRES:
        anti_collapse_rsv = 1 << BITRES
    bits = bits - anti_collapse_rsv
    coded = compute_allocation(end, alloc_trim, bits)
    intensity = a_intensity
    dual_stereo = a_dual_stereo
    unquant_fine_energy(end)
    quant_all_bands(end, transient, spread, dual_stereo, intensity, (length * 8 << BITRES) - anti_collapse_rsv, a_balance, coded)
    anti_collapse_on = 0
    if anti_collapse_rsv > 0:
        anti_collapse_on = ec_bits(1)
    unquant_energy_finalise(end, length * 8 - ec_tell())
    if anti_collapse_on:
        anti_collapse(end)
    if silence:
        for i in range(2 * NBE):
            OLD_E[i] = -28672
        synthesis(0, transient)                # (no band)
    else:
        synthesis(end, transient)
    pf_period = max(pf_period, 15)
    pf_period_old = max(pf_period_old, 15)
    for c in range(2):
        em_comb(c, 0, pf_period_old, pf_period, SHORT, pf_gain_old, pf_gain, pf_tapset_old, pf_tapset)
        em_comb(c, SHORT, pf_period, postfilter_pitch, NF - SHORT, pf_gain, postfilter_gain, pf_tapset, postfilter_tapset)
    pf_period_old = postfilter_pitch
    pf_gain_old = postfilter_gain
    pf_tapset_old = postfilter_tapset
    pf_period = postfilter_pitch
    pf_gain = postfilter_gain
    pf_tapset = postfilter_tapset
    if not transient:
        for i in range(42):
            OLD_LOGE2[i] = OLD_LOGE[i]
            OLD_LOGE[i] = OLD_E[i]
    else:
        for i in range(42):
            OLD_LOGE[i] = min(OLD_LOGE[i], OLD_E[i])
    for c in range(2):
        for i in range(end, NBE):
            OLD_E[c * NBE + i] = 0
            OLD_LOGE[c * NBE + i] = -28672
            OLD_LOGE2[c * NBE + i] = -28672
    st_rng_lo = rng_lo()
    st_rng_hi = rng_hi()
    transform()
    if room():
        em_out()
    else:
        em_silence()
    return 1
