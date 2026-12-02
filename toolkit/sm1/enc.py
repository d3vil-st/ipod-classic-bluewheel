# SPDX-License-Identifier: GPL-3.0-or-later
"""Instruction encodings of the audio DSP (SM1) of the iPod classic, as far as our programs use them: each function
gives the 32-bit words of one instruction. The layouts were worked out on the device (small probe programs, results
compared with a model); the names are ours."""

NOP = 0x40000005
A_FROM_Y = 0x40002229                          # the address-register load's second word
# the ALU codes that take a flag (the one-word ALU cannot encode them)
FLAG_CODES = (16, 17, 18, 19, 20, 21, 35, 36, 63)


def ALU1(dest, a, b, op, shift=0, func=1, bit23=0):
    """One-word ALU (format 0x05) as measured on the device: dest 15-18, A 26-29 (through func 24-25 and bit 23),
    B 11-14, operation 5-10, shift field 19-22."""
    return 0x40000005 | (a << 26) | (func << 24) | (bit23 << 23) | (shift << 19) | (dest << 15) | (b << 11) | (op << 5)


def AOP(dst, src, mod=5):
    """Address-register op: P[dst] <- P[src] + modifier (mod 5: +0, 0: +1, 1: -1)."""
    return [0x00000012 | (src << 26) | ((dst & 1) << 31) | (mod << 21), 0xA0000000 | (dst >> 1)]


def APTR(k, addr):
    """Address register a_k <- addr (PTR family, format 0x06: destination bits 26-29)."""
    return 0x40000006 | (k << 26) | (addr << 5)


def BR1(cond, offset):
    """1-word branch (format 0x0b) in the form the iPod's own programs use: top byte `cond` (0x40 = always, with bit 21; a condition,
    with bit 22), 16-bit offset from the branch in bits 5-20, 2 delay slots."""
    return (cond << 24) | ((1 << 21) if cond == 0x40 else (1 << 22)) | ((offset & 0xFFFF) << 5) | 0x0B


def LDI2(r, imm):
    """r <- imm16 (zero-extended), any of r0..r15, one word."""
    return 0xF200000B | (r << 21) | ((imm & 0xFFFF) << 5)


def XLD(imm, dest):
    """X load, absolute: r_dest <- (previous access's data); issues X[imm]."""
    return [0x42000010 | (imm << 5), 0x60248000 | (dest << 7)]


def BRN(k, off):
    """Branch if c_k is clear: the one-word format-0x0b branch, type 3 (variant 0: any distance), two delay slots."""
    return (0x40 + 4 * k) << 24 | 3 << 21 | (off & 0xFFFF) << 5 | 0x0B


def CNT(a, k):
    """a <- a - 1 ; c_k <- (a - 1 <= 0) (format 0x10, shape 101)."""
    return [0x00000010, 0xA0060000 | a << 5 | k << 9 | a << 13]


def MAC48(hi, x, y, mode, acchi=0, acclo=0, lo=0):
    """Format 0x16, shape 110: (r_hi : r_lo) <- multiplier(mode) of r_x, r_y with the 48-bit accumulator
    (r_acchi : r_acclo) - both words named, so the accumulation is exact."""
    # (w1 bit 18 has to be set: without it the instruction does not come back)
    return [0x16, (acchi & 7) << 29 | acclo << 24 | lo << 20 | 1 << 18, 0xC0000000 | acchi >> 3 | x << 1 | y << 5 | hi << 10 | mode << 14]


def STP(rs, p, step=0):
    """X[p] <- r_rs ; p <- step(p) (format 0x12, pointer form; step 0 = +1, 1 = -1, 5 = stay)."""
    return [0x12 | step << 21 | p << 26 | (p & 1) << 31, 0xA0100000 | p >> 1 | rs << 4 | 5 << 8 | p << 15]


def BX(load_ptr, load_dest, slot=0, step=None):
    """The 6-word bundle with a raw multiply slot: (dest << 9 | data << 5 | coef << 1) or 0; the load; the step."""
    w2, w3 = slot & 0x1FFF, 0
    if step:
        w2 |= step[0] << 17
        w3 = step[1]
    w4 = (0x00142B38 & ~(0x1F << 17) & ~(0xF << 3)) | (load_ptr << 17) | (load_dest << 3)
    return [0x00000002, 0x00002000, w2, w3, w4, 0x00004200]


def YST(k, src):
    """Y[a_k] <- r_src, the two-word store."""
    return [(0x24142450 & ~0xE0) | (k << 5), 0x42170000 | (src << 12)]


def TST(s, pair):
    """Test register `pair` <- Y[a_s]: its sign and its comparison with the limit pointer."""
    return 0x4000020A | (s << 5) | (pair << 22)


def CEVAL(k, mode, bit):
    """c_k <- a condition: test bit `bit` (bits 16-20) taken as `mode` says (bits 8-11)."""
    return (0x80240DAC & ~(0xF << 21) & ~(0xF << 8) & ~(0x1F << 16)) | (k << 21) | (mode << 8) | (bit << 16)


def GB(n, dest):
    """r_dest <- the next n bits (1..16) of the bitstream reader, first bit highest: the read and its companion word
    (a skip over the two instructions behind it, which are its delay slots)."""
    return [0x00000010 | ((0x20 | (dest << 10) | ((n - 1) << 14)) << 5), 0x00020001]


def BRC(k, off):
    """Branch if c_k is clear, the short form (format 0x08): an 11-bit distance, two delay slots."""
    return 0x08 | k << 26 | (off & 0x7FF) << 11
