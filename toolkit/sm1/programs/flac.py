# SPDX-License-Identifier: GPL-3.0-or-later
"""The FLAC decoder for the DSP, as a program of the assembler: whole frames from the DSP's input, mono
or stereo, 8 to 24 bits a sample, blocks of up to 4,096 samples, 16 bits out.

A frame's first start (entry 0) reads the frame - headers, both residuals - and every start restores and puts out up
to 1,024 samples: the ARM starts the program ceil(block / 1,024) times a frame, the later ones at the second entry
(CONT_ENTRY), which reads nothing. Conventions: r1 / r2 are scratch of the loop counter, r6 / r7 of the multiplier and
the register shift, r0 of loads; a5 points at the scratch word, a3 / a4 are address temporaries; variables are Y
halfwords (V), sample arrays and coefficients 24-bit X words.

The pieces below are lists of operations (nested as they come); `assemble` makes the program of them. They were
written against the word-level helpers of the first programs: the names in capitals are those helpers, here each an
operation of the assembler.

    python3 -m toolkit.sm1 generate flac <flac.sm1>      its listing (the build makes the image the same way)
"""
from .. import listing as listing_text
from ..asm import Asm


# --- the helpers as operations ---------------------------------------------------------------------------------------
def op(name, *args, **kwargs):
    return ("op", name, args, tuple(sorted(kwargs.items())))


NOP = op("nop")
STOP = op("stop")
# the loop counter is a1: a pass begins with its decrement and the test into c1; ("loop", label) branches back on c1
COUNT = [op("cnt", 1, 1)]
SHR_R12_R9 = [op("shiftr", 6, 12, 9, "logical")]            # r6 <- r12 >> r9, zero-filling
# The bitstream reader's switch-on (Asm.bitstream_on is the same): bit 2 of the bitstream unit's register 1 set -
# the register read, r12 << 2 = 4 ORed in, written back - and X[0x14a0] <- 1. BS_INIT is what the decoder takes: a
# list, so that a test build can try another sequence.
READER_ON = [op("ldi", 12, 1), op("unit_read", 14, 12),
             op("ldi", 13, 1), op("pimm", 12, 0x14A0), op("xst1", 13, 12),
             op("alu", 15, 12, 0, 0x02, 2, 1, 0), op("alu", 14, 14, 15, 0x1F, 0, 1, 0), op("unit_write", 14, 12)]
BS_INIT = list(READER_ON)
LIMITS_1 = [op("pimm", d, 1) for d in range(16, 24)]        # every limit pointer = 1: "below the limit" is "< 1"


def ADD1(d, a, b):
    return op("add_", d, a, b)


def SUB1(d, a, b):
    return op("sub", d, a, b)


def MOV1(d, a):
    return op("mov", d, a)


def SHL1(d, a, n):
    return op("shl", d, a, n)


def SAR1(d, a, n):
    return op("sar", d, a, n)


def LSR1(d, a, n):
    return op("lsr", d, a, n)


def AND1(d, a, b):
    return op("and_", d, a, b)


def OR1(d, a, b):
    return op("or_", d, a, b)


def XOR1(d, a, b):
    return op("xor", d, a, b)


def NEG1(d, a):
    return op("neg", d, a)


def INC1(r):
    return op("inc", r)


def DEC1(r):
    return op("dec", r)


def SHIFT1(d, a, cnt):
    """d <- a shifted left by the signed count in r_cnt, arithmetically right when it is negative."""
    return op("shift", d, a, cnt, "arith")


def LDI2(r, imm):
    return op("ldi", r, imm)


def APTR(k, addr):
    return op("aptr", k, addr)


def YLD(k, dest):
    return [op("yld", dest, k)]


def YST(k, src):
    return [op("yst", k, src)]


def ALOAD(d, s):
    return op("aload", d, s)


def TST(s, pair):
    return op("ytst", s, pair)


def CEVAL(k, mode, bit):
    return op("ceval", k, mode, bit)


def GB(n, dest):
    """r_dest <- the next n bits, with its two delay slots."""
    return [op("gb", n, dest), NOP, NOP]


def AOP(dst, src, mod=5):
    return [op("pstep", dst, src, mod)]


def PIMM(dst, addr):
    return [op("pimm", dst, addr)]


def XST1(src, k):
    return op("xst1", src, 2 * k)


def BX(load_ptr, load_dest, slot=0, step=None):
    """The bundle: r_dest <- X[p_load]; slot = (hi dest << 9 | data << 5 | coef << 1) or 0: a multiply; the step."""
    mul = ((slot >> 9) & 0xF, (slot >> 5) & 0xF, (slot >> 1) & 0xF) if slot else None
    return [op("bx", load_ptr, load_dest, mul=mul, step=step)]


def BUNDLE(load_ptr, load_dest, step=None):
    return BX(load_ptr, load_dest, 0, step)


def COUNTER(n):
    return [op("aptr", 1, n)]


def assemble(items):
    """The program of a (nested) list of operations, ("label", name), ("br", 0x40 always / 0x48 on c2, name),
    ("loop", name) and ("loop2", name): the loop's branch with the two operations that follow it in its delay slots
    (they run in every pass, the last one too: the end of the loop's body)."""
    program = Asm()

    def walk(it):
        if isinstance(it, list):
            for x in it:
                walk(x)
        elif it[0] == "op":
            getattr(program, it[1])(*it[2], **dict(it[3]))
        elif it[0] == "label":
            program.label(it[1])
        elif it[0] == "br":
            program.jmp(it[2]) if it[1] == 0x40 else program.brs((it[1] - 0x40) // 4, it[2])
        elif it[0] == "loop2":
            program.loop(it[1], slots=False)  # (the two operations behind it are its delay slots: the loop's last)
        else:
            assert it[0] == "loop", it
            program.loop(it[1])

    walk(list(items))
    return program


SCR = 0x40


V = {n: 0x42 + i for i, n in enumerate(
    ("BCODE", "RCODE", "CHAN", "N1", "BLOCK", "TYPE", "WASTED", "ORDER", "PREC", "SHIFT", "METHOD", "PORDER", "K", "SIDE",
     "LEFT", "PARTS", "PN", "BUF"))}


T_BLOCK = 0x60


BLOCK_TABLE = [0, 192, 576, 1152, 2304, 4608, 0, 0, 256, 512, 1024, 2048, 4096, 8192, 16384, 32768]


def vload(r, name):
    """r (r0..r7) <- variable."""
    return [APTR(3, V[name])] + YLD(3, r)


def vstore(name, r):
    return [APTR(3, V[name])] + YST(3, r)


def brlt1(r, label):
    """Branch if r < 1 (signed 16-bit view of the scratch word; limit pointers hold 1)."""
    return [YST(5, r), TST(5, 5), CEVAL(2, 14, 11), ("br", 0x48, label)]


def brge1(r, label):
    return [YST(5, r), TST(5, 5), CEVAL(2, 1, 11), ("br", 0x48, label)]


def subi(d, a, imm, t=15):
    return [LDI2(t, imm), SUB1(d, a, t)]


def sext(r, bits):
    return [SHL1(r, r, 24 - bits), SAR1(r, r, 24 - bits)] if 24 - bits <= 15 else \
        [SHL1(r, r, 15), SHL1(r, r, 24 - bits - 15), SAR1(r, r, 15), SAR1(r, r, 24 - bits - 15)]


def counter_from(r):
    """The loop counter (a1) <- r."""
    return [YST(5, r), ALOAD(1, 5)]


def table_lookup(dest, base, idx, t=15):
    """dest (r0..r7) <- Y[base + idx]."""
    return [LDI2(t, base), ADD1(t, t, idx), YST(5, t), ALOAD(4, 5)] + YLD(4, dest)


def frame_header(tag="", synced=False):
    """The frame header from its sync code (or from its second bit, when the caller has read the first)."""
    L = lambda n: f"{tag}{n}"
    items = [GB(15 if synced else 16, 4),
             GB(4, 4), vstore("BCODE", 4), GB(4, 4), vstore("RCODE", 4), GB(4, 4), vstore("CHAN", 4), GB(4, 4),
             LDI2(9, 0), ("label", L("u1")), GB(1, 4), brlt1(4, L("u1done")), INC1(9), ("br", 0x40, L("u1")),
             ("label", L("u1done")), vstore("N1", 9),
             LDI2(10, 7), brlt1(9, L("skipset")), SHL1(10, 9, 3), SUB1(10, 10, 9), DEC1(10),
             ("label", L("skipset")), counter_from(10),
             ("label", L("sk")), list(COUNT), GB(1, 4), ("loop", L("sk")),
             # the block size
             vload(4, "BCODE"), subi(15, 4, 6), brlt1(15, L("bs_le6")),
             subi(15, 4, 7), brlt1(15, L("bs16")), ("br", 0x40, L("bstab")),
             ("label", L("bs_le6")), subi(15, 4, 5), brlt1(15, L("bstab")),
             GB(8, 4), INC1(4), ("br", 0x40, L("bsdone")),
             ("label", L("bs16")), GB(16, 4), INC1(4), ("br", 0x40, L("bsdone")),
             ("label", L("bstab")), table_lookup(4, T_BLOCK, 4),
             ("label", L("bsdone")), vstore("BLOCK", 4),
             # the optional sample-rate bytes, then the CRC-8
             vload(4, "RCODE"), subi(15, 4, 11), brlt1(15, L("crc")),
             GB(8, 4), vload(4, "RCODE"), subi(15, 4, 12), brlt1(15, L("crc")), GB(8, 4),
             ("label", L("crc")), GB(8, 4)]
    return items


def read_sample(L, n):
    """r4 <- the next sample: 16 bits signed, or 17 (one bit, then sixteen) when r5 = 1 (a side channel). r14 lost."""
    return [brlt1(5, L(f"{n}16")),
            GB(1, 4), SHL1(14, 4, 15), ADD1(14, 14, 14), GB(16, 4), SUB1(4, 4, 14), ("br", 0x40, L(f"{n}st")),
            ("label", L(f"{n}16")), GB(16, 4), sext(4, 16),
            ("label", L(f"{n}st"))]


def subframe_header(x_samples, x_coefs, tag=""):
    """A subframe of 16-bit samples up to its residual. Constant and verbatim subframes are finished here (then a
    branch to the label <tag>sfend). Otherwise: type, order, warm-up samples to X[x_samples ..]; the coefficients to
    X[x_coefs ..] last first and shifted left by 7 (what the predictor wants), with V_SHIFT; for a fixed predictor its
    integer coefficients and shift 0. r9 = type, r10 = order, r5 = the side flag on the way."""
    L = lambda n: f"{tag}{n}"
    items = [GB(1, 4), GB(6, 4), vstore("TYPE", 4), MOV1(9, 4), GB(1, 4), vstore("WASTED", 4),
             vload(4, "SIDE"), MOV1(5, 4), PIMM(6, x_samples),
             subi(15, 9, 1), brge1(15, L("coded")), brlt1(9, L("const")),
             # verbatim: the block's samples as they are
             vload(4, "BLOCK"), counter_from(4),
             ("label", L("vb")), list(COUNT), read_sample(L, "vs"), XST1(4, 3), AOP(6, 6, 0), ("loop", L("vb")),
             LDI2(10, 0), vstore("ORDER", 10), ("br", 0x40, L("sfend")),
             # constant: one sample for the whole block
             ("label", L("const")), read_sample(L, "cs"), MOV1(13, 4), vload(4, "BLOCK"), counter_from(4),
             ("label", L("cf")), list(COUNT), XST1(13, 3), AOP(6, 6, 0), ("loop", L("cf")),
             LDI2(10, 0), vstore("ORDER", 10), ("br", 0x40, L("sfend")),
             ("label", L("coded")),
             # order: type - 31 for LPC (type >= 32), type - 8 for fixed
             subi(10, 9, 31), brge1(10, L("order")), subi(10, 9, 8),
             ("label", L("order")), vstore("ORDER", 10),
             brlt1(10, L("warmed")), counter_from(10),
             ("label", L("warm")), list(COUNT), read_sample(L, "w"), XST1(4, 3), AOP(6, 6, 0), ("loop", L("warm")),
             ("label", L("warmed")),
             # p8 <- x_coefs + order - 1: the coefficients are written downwards
             PIMM(8, x_coefs - 1), vload(4, "ORDER"), brlt1(4, L("cptr")), counter_from(4),
             ("label", L("cstep")), list(COUNT), AOP(8, 8, 0), ("loop", L("cstep")),
             ("label", L("cptr")),
             subi(15, 9, 31), brlt1(15, L("fixed")),
             GB(4, 4), INC1(4), MOV1(11, 4), GB(5, 4), vstore("SHIFT", 4),
             vload(4, "ORDER"), MOV1(12, 4),                           # r12 = coefficients left, r11 = precision
             ("label", L("coef")), GB(1, 4), NEG1(13, 4),              # the sign bit: v = -b
             MOV1(14, 11), DEC1(14), brlt1(14, L("coefdone")), counter_from(14),
             ("label", L("cbit")), list(COUNT), GB(1, 4), ADD1(13, 13, 13), ADD1(13, 13, 4), ("loop", L("cbit")),
             ("label", L("coefdone")), SHL1(13, 13, 7), XST1(13, 4), AOP(8, 8, 1), DEC1(12), brge1(12, L("coef")),
             ("br", 0x40, L("res")),
             # fixed predictors as LPC with shift 0: order 1: 1; 2: 2 -1; 3: 3 -3 1; 4: 4 -6 4 -1
             ("label", L("fixed")), LDI2(4, 0), vstore("SHIFT", 4), vload(4, "ORDER")]
    for order, coefs in ((1, (1,)), (2, (2, -1)), (3, (3, -3, 1)), (4, (4, -6, 4, -1))):
        items += [DEC1(4), brge1(4, L(f"fx{order}"))]
        for c in coefs:
            items += [LDI2(13, abs(c) << 7)] + ([NEG1(13, 13)] if c < 0 else []) + [XST1(13, 4), AOP(8, 8, 1)]
        items += [("br", 0x40, L("res")), ("label", L(f"fx{order}"))]
    items += [("label", L("res"))]
    return items


def set_side(channel, tag):
    """V_SIDE <- 1 when this channel of a stereo pair carries the side signal (one more bit): channel 0 for
    right/side (9), channel 1 for left/side (8) and mid/side (10)."""
    L = lambda n: f"{tag}{n}"
    items = [vload(4, "CHAN"), MOV1(9, 4), LDI2(10, 0)]
    if channel == 0:
        items += [subi(15, 9, 8), brlt1(15, L("sd")), subi(15, 9, 9), brge1(15, L("sd")), LDI2(10, 1)]
    else:
        items += [subi(15, 9, 7), brlt1(15, L("sd")), LDI2(10, 1), subi(15, 9, 8), brlt1(15, L("sd")),
                  LDI2(10, 0), subi(15, 9, 9), brlt1(15, L("sd")), LDI2(10, 1)]
    return items + [("label", L("sd")), vstore("SIDE", 10)]


# --- The chunked decoder: blocks of up to 4096 samples, 1024 per start --------------------------------------------
# Memory (the map src/formats gives the program: all of X, and bank addresses from 0x2000 on Y words): channel 0 at X[0 ..],
# channel 1 at X[0x1000 ..], their coefficients at 0x2000 / 0x2020. A frame's first start parses it and decodes both
# residuals; every start restores and puts out the next 1024 samples (or what is left) and stops.
V.update({n: 0x54 + i for i, n in enumerate(("ORDER0", "SHIFT0", "ORDER1", "SHIFT1", "PIDX", "CHUNK", "STARTS"))})
V["PAIRS"] = 0x5b                             # a predictor order above the straight-line ones, halved


X0, X1, XC0, XC1 = 0x0000, 0x1000, 0x2000, 0x2020


CHUNK = 1024


STATUS = 0xFD94                                            # OSOS's status word, where the AAC memory map shows it to the DSP


UNROLLED = 12


def switch(reg, cases, tag):
    """Runs cases[reg] (reg = 0 .. len - 1; above that the last). r15 is used up."""
    items = [MOV1(15, reg)]
    for i, body in enumerate(cases[:-1]):
        items += [brge1(15, f"{tag}n{i}"), list(body), ("br", 0x40, f"{tag}end"), ("label", f"{tag}n{i}"), DEC1(15)]
    return items + [list(cases[-1]), ("label", f"{tag}end")]


def predict2(base, coefs, order_var, shift_var, tag):
    """The LPC restore of this start's chunk of one channel, in place: samples PIDX * 1024 .. + CHUNK - 1 (at PIDX 0
    from the order on: the warm-up samples stand). Orders 1 .. 12 have straight-line taps (5 instructions each:
    coefficient load, multiply with the next sample's load, the three adds); above that a counted loop of tap pairs.
    Sums: r3 = sum of (sample * coef) >> 16, r12 = sum of (sample * coef) mod 2^16; prediction =
    (r3 << (16 - shift)) + (r12 >> shift). r9 shift, r14 2^(15 - shift), r5 coefficient, r11 sample, r10 / r6 product."""
    L = lambda n: f"{tag}{n}"
    mul = (10 << 9) | (11 << 5) | (5 << 1)
    fin = (10 << 9) | (3 << 5) | (14 << 1)
    items = [vload(4, order_var), brlt1(4, L("done")), MOV1(5, 4),
             vload(4, "CHUNK"), MOV1(13, 4), vload(4, "PIDX"), MOV1(7, 4),
             switch(7, [PIMM(4, base + CHUNK * i) for i in range(4)], L("w")),
             brge1(7, L("back")), SUB1(13, 13, 5), ("br", 0x40, L("ready")),
             ("label", L("back")), counter_from(5),
             ("label", L("bk")), list(COUNT), AOP(4, 4, 1), ("loop", L("bk")),
             ("label", L("ready")), brlt1(13, L("done")),
             vload(4, shift_var), MOV1(9, 4),
             LDI2(14, 1), LDI2(15, 15), SUB1(15, 15, 9), brlt1(15, L("kdone")), counter_from(15),
             ("label", L("kdbl")), list(COUNT), ADD1(14, 14, 14), ("loop", L("kdbl")),
             ("label", L("kdone")),
             PIMM(3, 0x20), PIMM(10, coefs), DEC1(5)]
    final = [BX(3, 0, fin), ADD1(11, 11, 6), list(SHR_R12_R9), ADD1(11, 11, 6), XST1(11, 3), AOP(4, 4, 0)]
    blocks = []
    for n in range(1, UNROLLED + 1):
        b = [counter_from(13), ("label", L(f"s{n}")), list(COUNT),
             AOP(6, 4, 5), AOP(8, 10, 5), LDI2(3, 0), LDI2(12, 0), BX(6, 11, step=(6, 6))]
        for j in range(n):
            b += [BX(8, 5, step=(8, 8)), BX(6, 11, mul, step=(6, 6) if j < n - 1 else None),
                  ADD1(3, 3, 10), LSR1(15, 6, 8), ADD1(12, 12, 15)]
        b += final[:-2] + [("loop2", L(f"s{n}"))] + final[-2:]
        blocks.append(b)
    # any order above that: the taps two a pass of a counted loop (six instructions a tap), an odd order's first
    # tap before it; the samples are counted in r13
    tap = [BX(8, 5, step=(8, 8)), BX(6, 11, mul, step=(6, 6)), ADD1(3, 3, 10), LSR1(15, 6, 8), ADD1(12, 12, 15)]

    def samples(name, first):
        return [("label", L(name)), AOP(6, 4, 5), AOP(8, 10, 5), LDI2(3, 0), LDI2(12, 0), BX(6, 11, step=(6, 6)), ALOAD(1, 6),
                first,
                ("label", L(name + "t")), list(COUNT), tap, tap[:3], ("loop2", L(name + "t")), tap[3:],
                AOP(6, 6, 1), final, DEC1(13), brge1(13, L(name))]
    generic = [vload(4, order_var), LSR1(15, 4, 1), vstore("PAIRS", 15), LDI2(15, 1), AND1(15, 4, 15),
               APTR(6, V["PAIRS"]), brlt1(15, L("ge")),
               samples("go", tap), ("br", 0x40, L("gx")),
               samples("ge", []),
               ("label", L("gx"))]
    items += [switch(5, blocks + [generic], L("o")), ("label", L("done"))]
    return items


def out_header(tag):
    """The ring's header for the buffer just filled (r10 = V_BUF): length 2 * V_CHUNK, ready, and V_BUF toggled."""
    L = lambda n: f"{tag}{n}"
    return [("label", L("hdr")),
            LDI2(4, 2), APTR(3, 1), YST(3, 4), LDI2(4, 0x800), APTR(3, 2), YST(3, 4), LDI2(4, 0x10), APTR(3, 4), YST(3, 4),
            vload(4, "CHUNK"), ADD1(11, 4, 4), LDI2(12, 1),               # r11 = length in halfwords, r12 = ready
            brlt1(10, L("h0")),
            APTR(3, 8), YST(3, 11), APTR(3, 7), YST(3, 12), LDI2(4, 0), ("br", 0x40, L("hend")),
            ("label", L("h0")), APTR(3, 6), YST(3, 11), APTR(3, 5), YST(3, 12), LDI2(4, 1),
            ("label", L("hend")), vstore("BUF", 4)]


def silence_out(tag="z"):
    """1024 samples of silence into the buffer OSOS takes next."""
    L = lambda n: f"{tag}{n}"
    return [LDI2(9, CHUNK), vstore("CHUNK", 9), LDI2(11, 0),
            vload(4, "BUF"), MOV1(10, 4), LDI2(3, 0x80), brlt1(10, L("base")), LDI2(3, 0x880),
            ("label", L("base")), COUNTER(2 * CHUNK),
            ("label", L("fill")), list(COUNT), YST(5, 3), ALOAD(4, 5), YST(4, 11), INC1(3), ("loop", L("fill"))] + out_header(tag)


FILLER = b"SM1f"                                           # what the firmware's source puts in a filler packet


CONT_ENTRY = 4                                             # decoder4's second entry, in words from its start


# --- any sample size up to 24 bits ---
# Samples stay one 24-bit X word each and all arithmetic is mod 2^24, which is exact as long as a subframe's samples
# have at most 24 bits (a 24-bit stream's side channel has 25: not yet). New against decoder4: the sample size from
# the frame header, wasted bits, warm-up / verbatim / constant samples of any width, Rice parameters 0..30 by either
# method without the zigzag's overflow, escape partitions, and the output through shifts.
V.update({n: 0x70 + i for i, n in enumerate(("BPS", "SBITS", "OSH", "WAST0", "WAST1"))})


T_BPS = 0x78


BPS_TABLE = [16, 8, 12, 16, 16, 20, 24, 16]               # codes 0 (STREAMINFO's) and the reserved ones read as 16


def serial(rc, acc, L, n):
    """acc <- the next r_rc bits as a signed number (r_rc >= 1; r_rc is used up, r4 and the loop counter too)."""
    return [GB(1, 4), NEG1(acc, 4), DEC1(rc), brlt1(rc, L(f"{n}sd")), counter_from(rc),
            ("label", L(f"{n}sl")), list(COUNT), GB(1, 4), ADD1(acc, acc, acc), ADD1(acc, acc, 4), ("loop", L(f"{n}sl")),
            ("label", L(f"{n}sd"))]


def read_sample5(L, n):
    """r4 <- the next sample of V_SBITS bits, sign-extended (mod 2^24). r11, r14, r15 and the loop counter are lost;
    for a width above 16 other than 24, r11 = the sample's sign bit (bit 24 of a 25-bit one)."""
    return [vload(4, "SBITS"), LDI2(14, 16), SUB1(15, 4, 14),               # r15 = width - 16
            brlt1(15, L(f"{n}le")),
            # more than 16: the top bits (eight in one read, any other count bit by bit), then 16
            LDI2(11, 8), SUB1(11, 15, 11), brlt1(11, L(f"{n}t8")), ("br", 0x40, L(f"{n}ser")),
            ("label", L(f"{n}t8")), INC1(11), brlt1(11, L(f"{n}ser")),
            GB(8, 4), sext(4, 8), MOV1(14, 4), ("br", 0x40, L(f"{n}low")),
            ("label", L(f"{n}ser")), serial(15, 14, L, f"{n}a"), LSR1(11, 14, 15), LSR1(11, 11, 8),
            ("label", L(f"{n}low")), GB(16, 4), SHL1(14, 14, 15), ADD1(14, 14, 14), ADD1(4, 4, 14), ("br", 0x40, L(f"{n}st")),
            ("label", L(f"{n}le")), INC1(15), brlt1(15, L(f"{n}few")),
            GB(16, 4), sext(4, 16), ("br", 0x40, L(f"{n}st")),
            ("label", L(f"{n}few")), LDI2(14, 15), ADD1(15, 15, 14), serial(15, 14, L, f"{n}b"), MOV1(4, 14),
            ("label", L(f"{n}st"))]


def frame_header5(tag=""):
    """frame_header with the sample size kept: V_BPS, and V_OSH = 16 - size (the output's shift count)."""
    items = frame_header(tag)
    at = next(i for i, it in enumerate(items) if it == vstore("CHAN", 4)) + 1
    assert items[at] == GB(4, 4)
    items[at:at + 1] = [GB(3, 4), table_lookup(4, T_BPS, 4), vstore("BPS", 4), LDI2(15, 16), SUB1(15, 15, 4), vstore("OSH", 15),
                        GB(1, 4)]
    # A branch one instruction behind a get-bits runs away on the device (seen with the block sizes read from the
    # header, and the Rice parameter by method 1); two instructions between them are known to work. Keep three.
    out = []
    for i, it in enumerate(items):
        if isinstance(it, tuple) and it[0] == "br" and i >= 2 and items[i - 1] == INC1(4) and isinstance(items[i - 2], list):
            out += [NOP, NOP]
        out.append(it)
    assert len(out) == len(items) + 4
    return out


def push_sign(L, n, bit=None):
    """One more bit into the sign words (16 a word, the first sample in bit 0; r5 the word in the making, r7 the
    bits it still takes, p12 where it goes - a one-word store reaches p0..p14 only): `bit` = a register holding 0 / 1, or None for the Rice mask in r15.
    r14 is lost."""
    get = [AND1(14, 15, 8), SHL1(14, 14, 15)] if bit is None else [SHL1(14, bit, 15)]
    return get + [LSR1(5, 5, 1), ADD1(5, 5, 14), DEC1(7), brge1(7, L(f"{n}pk")), XST1(5, 6), AOP(12, 12, 0), LDI2(7, 16),
                  ("label", L(f"{n}pk"))]


def flush_signs():
    """The last, partly filled sign word (right-aligned). r13 is lost."""
    return [NEG1(13, 7), SHIFT1(5, 5, 13), XST1(5, 6)]


def subframe_header5(x_samples, x_coefs, tag="", signs=False):
    """subframe_header for samples of V_BPS + V_SIDE bits less the subframe's wasted bits (V_WASTED; the samples are
    kept without them). The loops over samples count in r12: reading a sample may loop itself."""
    L = lambda n: f"{tag}{n}"
    items = [GB(1, 4), GB(6, 4), vstore("TYPE", 4), MOV1(9, 4),
             GB(1, 4), LDI2(12, 0), brlt1(4, L("nw")),
             LDI2(12, 1), ("label", L("wz")), GB(1, 4), brge1(4, L("nw")), INC1(12), ("br", 0x40, L("wz")),
             ("label", L("nw")), vstore("WASTED", 12),
             vload(4, "BPS"), MOV1(11, 4), vload(4, "SIDE"), ADD1(11, 11, 4), SUB1(11, 11, 12), vstore("SBITS", 11),
             PIMM(6, x_samples),
             [PIMM(12, X_SIGNS), LDI2(5, 0), LDI2(7, 16)] if signs else [],
             subi(15, 9, 1), brge1(15, L("coded")), brlt1(9, L("const")),
             # verbatim: the block's samples as they are
             vload(4, "BLOCK"), MOV1(12, 4),
             ("label", L("vb")), read_sample5(L, "vs"), XST1(4, 3), AOP(6, 6, 0),
             push_sign(L, "vs", 11) if signs else [], DEC1(12), brge1(12, L("vb")),
             flush_signs() if signs else [],
             LDI2(10, 0), vstore("ORDER", 10), ("br", 0x40, L("sfend")),
             # constant: one sample for the whole block
             ("label", L("const")), read_sample5(L, "cs"), MOV1(13, 4), vload(4, "BLOCK"), counter_from(4),
             ("label", L("cf")), list(COUNT), XST1(13, 3), AOP(6, 6, 0), ("loop", L("cf")),
             [NEG1(15, 11), LSR1(15, 15, 8), COUNTER(0x101),
              ("label", L("cg")), list(COUNT), XST1(15, 6), AOP(12, 12, 0), ("loop", L("cg"))] if signs else [],
             LDI2(10, 0), vstore("ORDER", 10), ("br", 0x40, L("sfend")),
             ("label", L("coded")),
             # order: type - 31 for LPC (type >= 32), type - 8 for fixed
             subi(10, 9, 31), brge1(10, L("order")), subi(10, 9, 8),
             ("label", L("order")), vstore("ORDER", 10),
             brlt1(10, L("warmed")), MOV1(12, 10),
             ("label", L("warm")), read_sample5(L, "w"), XST1(4, 3), AOP(6, 6, 0),
             push_sign(L, "w", 11) if signs else [], DEC1(12), brge1(12, L("warm")),
             ("label", L("warmed")),
             vstore("PARTS", 7) if signs else []]              # (the residual's set-up loses r7)
    tail = subframe_header(x_samples, x_coefs, tag)
    at = next(i for i, it in enumerate(tail) if it == ("label", L("warmed"))) + 1
    return items + tail[at:]


def residual5(tag="", signs=False):
    """The residual to X[p6 ..], Rice-coded by method 0 or 1 with parameters 0..30 (one copy of the value loop each)
    or raw in an escape partition. A value is (q << (k - 1) | r >> 1) ^ -(r & 1): the same as the zigzag of
    q << k | r, without the bit that would not fit 24."""
    L = lambda n: f"{tag}{n}"
    items = [LDI2(8, 1), GB(2, 4), vstore("METHOD", 4), GB(4, 4), vstore("PORDER", 4), MOV1(9, 4),
             LDI2(10, 1), brlt1(9, L("pcount")), counter_from(9),
             ("label", L("pdbl")), list(COUNT), ADD1(10, 10, 10), ("loop", L("pdbl")),
             ("label", L("pcount")),
             vload(4, "BLOCK"), MOV1(12, 4), list(SHR_R12_R9), MOV1(11, 6), vstore("PN", 11),
             vload(4, "ORDER"), SUB1(11, 11, 4),
             [vload(4, "PARTS"), MOV1(7, 4)] if signs else [],
             ("label", L("part")),
             # (no branch right behind a get-bits: on the device the program then ran away)
             vload(4, "METHOD"), brlt1(4, L("m0")), GB(5, 4), MOV1(13, 4), NOP, NOP, ("br", 0x40, L("kgot")),
             ("label", L("m0")), GB(4, 4), MOV1(13, 4), subi(15, 13, 14), brlt1(15, L("kgot")), LDI2(13, 31),
             ("label", L("kgot")), vstore("K", 13),
             subi(15, 13, 30), brge1(15, L("esc")), brlt1(11, L("partdone"))]
    for k in range(31):
        items += [brlt1(13, L(f"rice{k}")), DEC1(13)]
    items += [("br", 0x40, L("partdone")),
              # an escape partition: 5 bits of width, then the values raw
              ("label", L("esc")), GB(5, 4), MOV1(12, 4), brlt1(11, L("partdone")), brge1(12, L("eraw")),
              LDI2(3, 0), counter_from(11),
              ("label", L("ez")), list(COUNT), XST1(3, 3), AOP(6, 6, 0), push_sign(L, "ez", 3) if signs else [],
              ("loop", L("ez")), ("br", 0x40, L("partdone")),
              ("label", L("eraw")), MOV1(15, 12),
              # (the value's first bit is its sign: bit 24 of a 25-bit one)
              [GB(1, 4), MOV1(13, 4), NEG1(14, 4), DEC1(15), brlt1(15, L("esd")), counter_from(15),
               ("label", L("esl")), list(COUNT), GB(1, 4), ADD1(14, 14, 14), ADD1(14, 14, 4), ("loop", L("esl")),
               ("label", L("esd"))] if signs else serial(15, 14, L, "e"),
              XST1(14, 3), AOP(6, 6, 0), push_sign(L, "er", 13) if signs else [],
              DEC1(11), brge1(11, L("eraw")), ("br", 0x40, L("partdone"))]
    for k in range(31):
        items += [("label", L(f"rice{k}")), counter_from(11),
                  ("label", L(f"rval{k}")), list(COUNT), LDI2(3, 0),
                  ("label", L(f"runa{k}")), GB(1, 4), brge1(4, L(f"rrem{k}")), INC1(3), ("br", 0x40, L(f"runa{k}")),
                  ("label", L(f"rrem{k}"))]
        if k == 0:
            items += [AND1(15, 3, 8), NEG1(15, 15), SAR1(3, 3, 1)]
        else:
            if k <= 16:
                items += [GB(k, 4), AND1(15, 4, 8), NEG1(15, 15), LSR1(4, 4, 1)]
            else:
                items += [GB(k - 16, 4), MOV1(14, 4), GB(16, 4), AND1(15, 4, 8), NEG1(15, 15), LSR1(4, 4, 1),
                          SHL1(14, 14, 15), ADD1(4, 4, 14)]
            up = k - 1
            if up >= 24:
                items += [MOV1(3, 4)]
            else:
                items += ([SHL1(3, 3, min(up, 15))] if up else []) + ([SHL1(3, 3, up - 15)] if up > 15 else []) + [ADD1(3, 3, 4)]
        items += [XOR1(3, 3, 15), XST1(3, 3), AOP(6, 6, 0), push_sign(L, f"r{k}") if signs else [],
                  ("loop", L(f"rval{k}")), ("br", 0x40, L("partdone"))]
    items += [("label", L("partdone")), vload(4, "PN"), MOV1(11, 4), DEC1(10), brge1(10, L("part")),
              flush_signs() if signs else []]
    return items


def ring_out5(tag="o"):
    """ring_out2 for any sample size: each channel shifted up by its wasted bits (r5, r7), the stereo matrix, then
    both shifted by V_OSH (r9) into the 16 bits of the output."""
    L = lambda n: f"{tag}{n}"
    store2 = lambda a, b: [YST(5, 3), ALOAD(4, 5), YST(4, a), INC1(3), YST(5, 3), ALOAD(4, 5), YST(4, b), INC1(3)]
    modes = {"mono": ([], 11, 11),
             "ind": ([], 11, 12),
             "ls": ([SUB1(14, 11, 12)], 11, 14),
             "rs": ([ADD1(13, 11, 12)], 13, 12),
             # mid / side: left = mid + h + b, right = mid - h with side = 2h + b. The side as stored, r12, lacks
             # its wasted bits: b from it shifted up (mod 2^24), h from it shifted by one less (r4; with no wasted
             # bit that is the shift right) - a 24-bit stream's side has 25 bits once shifted, h still 24.
             "ms": ([SHIFT1(15, 12, 7), AND1(15, 15, 8), SHIFT1(13, 12, 4), ADD1(14, 11, 13), ADD1(14, 14, 15),
                     SUB1(13, 11, 13)], 14, 13)}
    items = [vload(4, "PIDX"), MOV1(7, 4),
             switch(7, [PIMM(4, X0 + CHUNK * i) + PIMM(8, X1 + CHUNK * i) for i in range(4)], L("p")),
             vload(4, "WAST0"), MOV1(5, 4), vload(4, "WAST1"), MOV1(7, 4), vload(4, "OSH"), sext(4, 16), MOV1(9, 4),
             LDI2(8, 1), vload(4, "BUF"), MOV1(10, 4), LDI2(3, 0x80), brlt1(10, L("base")), LDI2(3, 0x880),
             ("label", L("base")), APTR(6, V["CHUNK"]), ALOAD(1, 6),
             vload(4, "CHAN"), MOV1(13, 4), MOV1(4, 7), DEC1(4),
             brlt1(13, L("mono")),
             subi(15, 13, 7), brlt1(15, L("ind")), subi(15, 13, 8), brlt1(15, L("ls")), subi(15, 13, 9), brlt1(15, L("rs")),
             ("br", 0x40, L("ms"))]
    for name, (ops, left, right) in modes.items():
        shifts = [SHIFT1(left, left, 9)] + ([SHIFT1(right, right, 9)] if right != left else [])
        items += [("label", L(name)), ("label", L(name + "loop")), list(COUNT),
                  BUNDLE(4, 11, step=(4, 4)), BUNDLE(8, 12, step=(8, 8)), SHIFT1(11, 11, 5),
                  [] if name == "ms" else SHIFT1(12, 12, 7),
                  list(ops), shifts, store2(left, right),
                  ("loop", L(name + "loop")), ("br", 0x40, L("hdr"))]
    return items + out_header(tag)


# --- the 25-bit side channel of a 24-bit stream -------------------------------------------------------------------
# A side subframe of 25 bits is never restored as such: the joint pass keeps left and right (24 bits each) and
# predicts from sum(c * L) - sum(c * R). V_JM: 0 none, 1 left/side, 2 side/right, 3 mid/side; V_JORD / V_JSH the side
# subframe's order and shift (its own V_ORDERn is set to 0, so predict2 leaves it alone).
V.update({n: 0x75 + i for i, n in enumerate(("JM", "JORD", "JSH"))})


# (a test harness of ours keeps a word block at bank address 0x2600: everything of the decoder's is below it)
LS = 0x2040                                               # mid/side: the chunk's left samples, 32 of the last chunk in front


X_SIGNS = 0x2460                                          # 257 words, to 0x2560


JOINT_MS = []


def joint_setup():
    """After both subframes are read: is this a frame for the joint pass?"""
    return [LDI2(4, 0), vstore("JM", 4),
            vload(4, "BPS"), subi(15, 4, 23), brlt1(15, "jnone"),
            vload(4, "CHAN"), subi(10, 4, 7), brlt1(10, "jnone"),            # r10 = 1 left/side, 2 side/right, 3 mid/side
            JOINT_MS,
            subi(15, 10, 1), brlt1(15, "js1"), subi(15, 10, 2), brge1(15, "js1"),
            vload(4, "WAST0"), brge1(4, "jnone"),
            vload(4, "ORDER0"), vstore("JORD", 4), vload(4, "SHIFT0"), vstore("JSH", 4), LDI2(4, 0), vstore("ORDER0", 4),
            ("br", 0x40, "jset"),
            ("label", "js1"), vload(4, "WAST1"), brge1(4, "jnone"),
            vload(4, "ORDER1"), vstore("JORD", 4), vload(4, "SHIFT1"), vstore("JSH", 4), LDI2(4, 0), vstore("ORDER1", 4),
            ("label", "jset"), vstore("JM", 10),
            ("label", "jnone")]


def joint_taps(L, n, shift_l, shift_r, before_final=()):
    """One sample's sums over the taps (the counter loaded from V_JORD through a6): r3 / r12 = high / low sum of
    c * (L - R), biased by -2^6 / +2^22; p6 / p14 end on the sample, r11 / r13 hold the two arrays' words there
    (shifted by r8 where the array holds samples without their wasted bits). Then, after `before_final`, the
    prediction: its low 24 bits = r15 + r6 (r15 = the high sum shifted up, with the bits above 24 of that in r10;
    r6 = the low sum shifted down)."""
    mul_l = (10 << 9) | (11 << 5) | (5 << 1)
    mul_r = (10 << 9) | (13 << 5) | (5 << 1)
    sl = [SHIFT1(11, 11, 8)] if shift_l else []
    sr = [SHIFT1(13, 13, 8)] if shift_r else []
    return [AOP(6, 4, 5), AOP(14, 12, 5), AOP(8, 10, 5),
            LDI2(3, 64), NEG1(3, 3), LDI2(12, 0x4000), SHL1(12, 12, 8),
            BX(6, 11, step=(6, 6)), sl, BX(14, 13, step=(14, 14)), sr, ALOAD(1, 6),
            ("label", L(f"{n}t")), list(COUNT), BX(8, 5, step=(8, 8)),
            BX(6, 11, mul_l, step=(6, 6)), ADD1(3, 3, 10), LSR1(15, 6, 8), ADD1(12, 12, 15), sl,
            BX(14, 13, mul_r, step=(14, 14)), SUB1(3, 3, 10),
            *([LSR1(15, 6, 8), ("loop2", L(f"{n}t")), SUB1(12, 12, 15), sr] if shift_r else
              [("loop2", L(f"{n}t")), LSR1(15, 6, 8), SUB1(12, 12, 15)]),
            AOP(6, 6, 1), AOP(14, 14, 1), list(before_final),
            BX(3, 0, (10 << 9) | (3 << 5) | (14 << 1)), MOV1(15, 6), list(SHR_R12_R9)]


def joint(tag="j"):
    """The joint pass over this start's chunk (V_JM != 0). r4 counts samples, r8 = the other channel's wasted bits
    (mid/side: the sign word being read), r9 the shift, r14 = 2^(15 - shift); p4 / p12 the left / right arrays at
    the sample less the order, p10 the coefficients; mid/side: p5 the mid channel, p7 the sign words."""
    L = lambda n: f"{tag}{n}"
    back = lambda n: [vload(7, "PIDX"), brge1(7, L(f"{n}p")), vload(7, "JORD"), brlt1(7, L(f"{n}p")), counter_from(7),
                      ("label", L(f"{n}k")), list(COUNT), AOP(4, 4, 1), AOP(12, 12, 1), ("loop", L(f"{n}k")),
                      ("label", L(f"{n}p"))]
    # mid/side: the next sample's sign as bit 23 of r3, and the word moved on (a new one when it is used up)
    sign = lambda n, d, t: [SHL1(d, 8, 15), SHL1(d, d, 8), LSR1(8, 8, 1), LSR1(t, 8, 1), brge1(t, L(f"{n}sg")),
                            BX(7, 8, step=(7, 7)), LDI2(t, 1), SHL1(t, t, 15), ADD1(t, t, t), OR1(8, 8, t),
                            ("label", L(f"{n}sg"))]
    items = [vload(4, "JM"), MOV1(7, 4),
             # the other channel's wasted bits; the side channel's coefficients (side/right: channel 0's)
             subi(15, 7, 1), brlt1(15, L("o0")), subi(15, 7, 2), brge1(15, L("o0")),
             vload(4, "WAST1"), MOV1(8, 4), PIMM(10, XC0), ("br", 0x40, L("o2")),
             ("label", L("o0")), vload(4, "WAST0"), MOV1(8, 4), PIMM(10, XC1),
             ("label", L("o2")),
             vload(4, "PIDX"), MOV1(7, 4),
             switch(7, [PIMM(4, X0 + CHUNK * i) + PIMM(12, X1 + CHUNK * i) + PIMM(5, X0 + CHUNK * i) + PIMM(7, X_SIGNS + 64 * i)
                        for i in range(4)], L("w")),
             vload(4, "JM"), subi(15, 4, 2), brlt1(15, L("nls")), PIMM(4, LS + 32),
             ("label", L("nls")),
             vload(4, "JSH"), MOV1(9, 4),
             LDI2(14, 1), LDI2(15, 15), SUB1(15, 15, 9), brlt1(15, L("kdone")), counter_from(15),
             ("label", L("kdbl")), list(COUNT), ADD1(14, 14, 14), ("loop", L("kdbl")),
             ("label", L("kdone")),
             PIMM(3, 0x20), APTR(6, V["JORD"]),
             # r5 = the samples that stand as read (all with no order, the order's in the first chunk), r13 the rest
             vload(4, "CHUNK"), MOV1(13, 4), vload(4, "JORD"), MOV1(5, 4),
             brge1(5, L("ord")), MOV1(5, 13), LDI2(13, 0), ("br", 0x40, L("cnt")),
             ("label", L("ord")), vload(4, "PIDX"), brge1(4, L("later")), SUB1(13, 13, 5), ("br", 0x40, L("cnt")),
             # a later chunk: none as read; the pointers back by the order
             ("label", L("later")), counter_from(5),
             ("label", L("bk")), list(COUNT), AOP(4, 4, 1), AOP(12, 12, 1), ("loop", L("bk")), LDI2(5, 0),
             ("label", L("cnt")),
             vload(4, "JM"), MOV1(7, 4), DEC1(7), brge1(7, L("rs")),
             # --- left / side: right = left - side
             brlt1(5, L("lsb")), counter_from(5),
             ("label", L("lsa")), list(COUNT), BX(4, 11, step=(4, 4)), BX(12, 12), SHIFT1(11, 11, 8), SUB1(11, 11, 12),
             XST1(11, 6), AOP(12, 12, 0), ("loop", L("lsa")),
             ("label", L("lsb")), MOV1(4, 13), brlt1(4, L("done")), back("ls"),
             ("label", L("lss")), joint_taps(L, "ls", True, False),
             SUB1(11, 11, 13), SUB1(11, 11, 15), SUB1(11, 11, 6), XST1(11, 7), AOP(4, 4, 0), AOP(12, 12, 0),
             DEC1(4), brge1(4, L("lss")), ("br", 0x40, L("done")),
             ("label", L("rs")), DEC1(7), brge1(7, L("ms")),
             # --- side / right: left = right + side
             brlt1(5, L("rsb")), counter_from(5),
             ("label", L("rsa")), list(COUNT), BX(12, 11, step=(12, 12)), BX(4, 12), SHIFT1(11, 11, 8), ADD1(11, 11, 12),
             XST1(11, 2), AOP(4, 4, 0), ("loop", L("rsa")),
             ("label", L("rsb")), MOV1(4, 13), brlt1(4, L("done")), back("rs"),
             ("label", L("rss")), joint_taps(L, "rs", False, True),
             ADD1(11, 11, 13), ADD1(11, 11, 15), ADD1(11, 11, 6), XST1(11, 3), AOP(4, 4, 0), AOP(12, 12, 0),
             DEC1(4), brge1(4, L("rss")), ("br", 0x40, L("done")),
             # --- mid / side: side = 2h + b from its low 24 bits (the array) and its bit 24 (the sign words);
             #     left = mid + h + b into LS, right = mid - h in place of the side
             ("label", L("ms")),
             BX(7, 8, step=(7, 7)), LDI2(10, 1), SHL1(10, 10, 15), ADD1(10, 10, 10), OR1(8, 8, 10),
             vload(4, "WAST0"), MOV1(14, 4), MOV1(4, 5), LDI2(5, 1), brlt1(4, L("msb")),
             # as read: r4 samples (r14 = the mid channel's wasted bits here; set again below)
             ("label", L("msa")), BX(5, 11, step=(5, 5)), BX(12, 12), SHIFT1(11, 11, 14),
             sign("a", 3, 10),
             AND1(15, 12, 5), LSR1(12, 12, 1), ADD1(12, 12, 3),             # r15 = b, r12 = h
             ADD1(7, 11, 12), ADD1(7, 7, 15), SUB1(12, 11, 12),
             XST1(7, 2), XST1(12, 6), AOP(4, 4, 0), AOP(12, 12, 0),
             DEC1(4), brge1(4, L("msa")),
             ("label", L("msb")),
             LDI2(14, 1), LDI2(15, 15), SUB1(15, 15, 9), brlt1(15, L("k2")), counter_from(15),
             ("label", L("k2l")), list(COUNT), ADD1(14, 14, 14), ("loop", L("k2l")),
             ("label", L("k2")),
             MOV1(4, 13), brlt1(4, L("done")), back("ms"),
             ("label", L("mss")),
             joint_taps(L, "ms", False, False,
                        # (the mid sample and the sign - r2 = bit 24 of the residual as bit 23 - before the
                        #  multiply: a load loses r0 and r6)
                        before_final=[BX(5, 11, step=(5, 5)), vload(7, "WAST0"), SHIFT1(11, 11, 7), sign("b", 2, 1)]),
             LDI2(5, 1),
             SHL1(3, 10, 15), SHL1(3, 3, 8), LSR1(15, 15, 1), ADD1(15, 15, 3),   # the high part's bits 1..24
             AND1(12, 6, 5), LSR1(7, 6, 1), ADD1(15, 15, 7),                     # r12 = pred & 1, r15 = pred >> 1
             AND1(10, 13, 5), LSR1(7, 13, 1), ADD1(7, 7, 2),                     # r10 = E & 1, r7 = E >> 1
             ADD1(15, 15, 7), AND1(3, 10, 12), ADD1(15, 15, 3), XOR1(3, 10, 12), # r15 = h, r3 = b
             ADD1(7, 11, 15), ADD1(7, 7, 3), SUB1(12, 11, 15),
             XST1(7, 3), XST1(12, 7), AOP(4, 4, 0), AOP(12, 12, 0),
             DEC1(4), brge1(4, L("mss")),
             ("label", L("done")),
             # mid/side with a whole chunk: its last 32 left samples in front of LS for the next one
             vload(4, "JM"), subi(15, 4, 2), brlt1(15, L("end")),
             vload(4, "CHUNK"), subi(15, 4, CHUNK - 1), brlt1(15, L("end")),
             PIMM(4, LS + CHUNK), PIMM(12, LS), COUNTER(32),
             ("label", L("cp")), list(COUNT), BX(4, 11, step=(4, 4)), XST1(11, 6), AOP(12, 12, 0), ("loop", L("cp")),
             ("label", L("end"))]
    return items


def ring_out6(tag="o"):
    """ring_out5; after a joint pass both arrays hold left and right (the side channel's shift count is 0)."""
    L = lambda n: f"{tag}{n}"
    items = ring_out5(tag)
    at = next(i for i, it in enumerate(items) if it == brlt1(13, L("mono")))
    items[at:at] = [vload(4, "JM"), brlt1(4, L("nj")), LDI2(13, 1),
                    subi(15, 4, 2), brlt1(15, L("nj")), PIMM(4, LS + 32), LDI2(5, 0),      # mid/side: left is in LS
                    ("label", L("nj")), MOV1(4, 7), DEC1(4)]
    return items


def decoder():
    """decoder5 with the joint pass for a 24-bit stream's 25-bit side channel."""
    setup = [list(LIMITS_1), APTR(5, SCR), LDI2(4, 1), APTR(3, STATUS), YST(3, 4)]
    items = [("br", 0x40, "frame"), NOP,
             list(setup), vload(4, "LEFT"), brge1(4, "chunk"),
             silence_out(), ("br", 0x40, "stop"),
             ("label", "frame"), list(setup), list(BS_INIT)]
    for i, v in enumerate(BLOCK_TABLE):
        items += [LDI2(4, v), APTR(3, T_BLOCK + i), YST(3, 4)]
    for i, v in enumerate(BPS_TABLE):
        items += [LDI2(4, v), APTR(3, T_BPS + i), YST(3, 4)]
    items += [frame_header5(),
              set_side(0, "a"), subframe_header5(X0, XC0, "a"), residual5("a"), ("label", "asfend"),
              vload(4, "ORDER"), vstore("ORDER0", 4), vload(4, "SHIFT"), vstore("SHIFT0", 4),
              vload(4, "WASTED"), vstore("WAST0", 4),
              LDI2(4, 0), vstore("ORDER1", 4), vstore("WAST1", 4), vstore("JM", 4),
              vload(4, "CHAN"), brlt1(4, "framed"),                      # mono: one subframe
              set_side(1, "b"), subframe_header5(X1, XC1, "b", signs=True),
              # a 25-bit side channel: the value loops that keep the signs (bit 24) for the joint pass
              vload(4, "SBITS"), subi(15, 4, 24), brge1(15, "bwide"),
              residual5("b"), ("br", 0x40, "bsfend"),
              ("label", "bwide"), residual5("c", signs=True),
              ("label", "bsfend"),
              vload(4, "ORDER"), vstore("ORDER1", 4), vload(4, "SHIFT"), vstore("SHIFT1", 4),
              vload(4, "WASTED"), vstore("WAST1", 4),
              joint_setup(),
              ("label", "framed"),
              vload(4, "BLOCK"), vstore("LEFT", 4), LDI2(4, 0), vstore("PIDX", 4),
              ("label", "chunk"),
              vload(4, "LEFT"), MOV1(9, 4), subi(15, 9, CHUNK), brlt1(15, "csz"), LDI2(9, CHUNK),
              ("label", "csz"), vstore("CHUNK", 9),
              predict2(X0, XC0, "ORDER0", "SHIFT0", "pa"), predict2(X1, XC1, "ORDER1", "SHIFT1", "pb"),
              vload(4, "JM"), brlt1(4, "nojoint"), joint(), ("label", "nojoint"),
              ring_out6(),
              vload(4, "LEFT"), MOV1(9, 4), vload(4, "CHUNK"), SUB1(9, 9, 4), vstore("LEFT", 9),
              vload(4, "PIDX"), INC1(4), vstore("PIDX", 4),
              ("label", "stop")]
    program = assemble(items + [STOP])
    labels, _ = program.layout()
    assert program.assemble()[CONT_ENTRY:CONT_ENTRY + 4] == assemble(list(LIMITS_1[:1])).assemble()
    return program


TITLE = """The FLAC decoder: whole frames from the DSP's input, mono or stereo, 8 to 24 bits a sample,
blocks of up to 4,096 samples; 1,024 samples a start, 16 bits out.
Written by the generator (toolkit/sm1/programs/flac.py); toolkit/sm1 assembles it."""


def listing():
    """The decoder as the text the build assembles (build.py dsp_images)."""
    return listing_text.write(decoder(), "SM1D", 0, title=TITLE)
