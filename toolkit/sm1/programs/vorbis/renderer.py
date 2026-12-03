# SPDX-License-Identifier: GPL-3.0-or-later
"""The Vorbis program's renderer: the back half of the decoder. A packet's bits are read before it by the program's
own decoder (decoder.py), which leaves the residues and the floors' line segments with a list of operations; the
renderer runs the list:
  IMDCT   descriptor, data, out, blocks, data step, out step      (mdct.py's, three descriptors)
  OUTPUT  n, left, right, Y destination        n sample pairs to 16 bits (>> 6, rounded, saturated), interleaved
  COPY    destination, source, n               X words, ascending (the raw tail back to the area's start)
  YSET    address, value                       a Y word (the output ring's header)
  ZERO    destination, n                       X words to 0
  COUPLE  magnitude, angle, n                  the inverse channel coupling of two residue arrays, in place
  FLOOR   residue, scatter table, segments ... a channel's spectrum: residue * floor level, into the transform's input
and END. One Vorbis packet per start; the block's yield - (previous + this) / 4 sample pairs - goes out as one
buffer. A block with none before it (the stream's first, or the first after a seek) gives nothing by itself: the
list of its start clears the areas and hands over LEAD pairs of silence, so that OSOS gets a buffer from every start.
The whole program, its listing and the ARM's header: joined.py.
"""

from .. import kernel, mdct
from ..common import SAR, SAR_RND, SHL_SAT, STATUS, flat, loop, quads
from ...asm import Asm

SHIFT = 3
OPS = ["END", "IMDCT", "OUTPUT", "COPY", "YSET", "ZERO", "COUPLE", "FLOOR"]
LEAD = 32                                     # sample pairs of silence from a start whose block has none before it
OP = {n: i for i, n in enumerate(OPS)}
# X: a block's coefficients per channel; per channel an area of the last block's raw half and the new block
X_DATA = (0x0040, 0x0440)
X_AREA = (0x0840, 0x0E40)                     # 1,536 words each
X_SCR = 0x1440
X_D = 0x1500                                  # the transform's input: a channel's spectrum, in its order (1,024 words)
X_LTAB = 0x1900                               # the floor's levels: 256 words of Q23 (INVERSE_DB >> 8)
Y_PCM = (0x0080, 0x0880)                      # OSOS's two output buffers
Y_PSCR, Y_WIN_S, Y_WIN_L = 0x1080, 0x10C0, 0x1140   # (a scratch word: a pointer on its way from a register)
LIST_MAX = 1024
Y_TAB = Y_WIN_L + 1024
OUT_KERNEL = []
for c, ptr in ((0, 3), (1, 5)):
    OUT_KERNEL += [("ld", f"x{c}", ptr), ("alu", f"o{c}", f"x{c}", SAR_RND, 6, 1, 0), ("alu", f"q{c}", f"o{c}", SHL_SAT, 8, 1, 0),
                   ("alu", f"u{c}", f"q{c}", SAR, 8, 1, 0), ("sty", f"u{c}", 2)]


# The Vorbis I floor's inverse dB table (its section 10.1) as Q31, as the integer decoders carry it.
INVERSE_DB = [
    0x000000e5, 0x000000f4, 0x00000103, 0x00000114, 0x00000126, 0x00000139, 0x0000014e, 0x00000163,
    0x0000017a, 0x00000193, 0x000001ad, 0x000001c9, 0x000001e7, 0x00000206, 0x00000228, 0x0000024c,
    0x00000272, 0x0000029b, 0x000002c6, 0x000002f4, 0x00000326, 0x0000035a, 0x00000392, 0x000003cd,
    0x0000040c, 0x00000450, 0x00000497, 0x000004e4, 0x00000535, 0x0000058c, 0x000005e8, 0x0000064a,
    0x000006b3, 0x00000722, 0x00000799, 0x00000818, 0x0000089e, 0x0000092e, 0x000009c6, 0x00000a69,
    0x00000b16, 0x00000bcf, 0x00000c93, 0x00000d64, 0x00000e43, 0x00000f30, 0x0000102d, 0x0000113a,
    0x00001258, 0x0000138a, 0x000014cf, 0x00001629, 0x0000179a, 0x00001922, 0x00001ac4, 0x00001c82,
    0x00001e5c, 0x00002055, 0x0000226f, 0x000024ac, 0x0000270e, 0x00002997, 0x00002c4b, 0x00002f2c,
    0x0000323d, 0x00003581, 0x000038fb, 0x00003caf, 0x000040a0, 0x000044d3, 0x0000494c, 0x00004e10,
    0x00005323, 0x0000588a, 0x00005e4b, 0x0000646b, 0x00006af2, 0x000071e5, 0x0000794c, 0x0000812e,
    0x00008993, 0x00009283, 0x00009c09, 0x0000a62d, 0x0000b0f9, 0x0000bc79, 0x0000c8b9, 0x0000d5c4,
    0x0000e3a9, 0x0000f274, 0x00010235, 0x000112fd, 0x000124dc, 0x000137e4, 0x00014c29, 0x000161bf,
    0x000178bc, 0x00019137, 0x0001ab4a, 0x0001c70e, 0x0001e4a1, 0x0002041f, 0x000225aa, 0x00024962,
    0x00026f6d, 0x000297f0, 0x0002c316, 0x0002f109, 0x000321f9, 0x00035616, 0x00038d97, 0x0003c8b4,
    0x000407a7, 0x00044ab2, 0x00049218, 0x0004de23, 0x00052f1e, 0x0005855c, 0x0005e135, 0x00064306,
    0x0006ab33, 0x00071a24, 0x0007904b, 0x00080e20, 0x00089422, 0x000922da, 0x0009bad8, 0x000a5cb6,
    0x000b091a, 0x000bc0b1, 0x000c8436, 0x000d5471, 0x000e3233, 0x000f1e5f, 0x001019e4, 0x001125c1,
    0x00124306, 0x001372d5, 0x0014b663, 0x00160ef7, 0x00177df0, 0x001904c1, 0x001aa4f9, 0x001c603d,
    0x001e384f, 0x00202f0f, 0x0022467a, 0x002480b1, 0x0026dff7, 0x002966b3, 0x002c1776, 0x002ef4fc,
    0x0032022d, 0x00354222, 0x0038b828, 0x003c67c2, 0x004054ae, 0x004482e8, 0x0048f6af, 0x004db488,
    0x0052c142, 0x005821ff, 0x005ddc33, 0x0063f5b0, 0x006a74a7, 0x00715faf, 0x0078bdce, 0x0080967f,
    0x0088f1ba, 0x0091d7f9, 0x009b5247, 0x00a56a41, 0x00b02a27, 0x00bb9ce2, 0x00c7ce12, 0x00d4ca17,
    0x00e29e20, 0x00f15835, 0x0101074b, 0x0111bb4e, 0x01238531, 0x01367704, 0x014aa402, 0x016020a7,
    0x017702c3, 0x018f6190, 0x01a955cb, 0x01c4f9cf, 0x01e269a8, 0x0201c33b, 0x0223265a, 0x0246b4ea,
    0x026c9302, 0x0294e716, 0x02bfda13, 0x02ed9793, 0x031e4e09, 0x03522ee4, 0x03896ed0, 0x03c445e2,
    0x0402efd6, 0x0445ac4b, 0x048cbefc, 0x04d87013, 0x05290c67, 0x057ee5ca, 0x05da5364, 0x063bb204,
    0x06a36485, 0x0711d42b, 0x0787710e, 0x0804b299, 0x088a17ef, 0x0918287e, 0x09af747c, 0x0a50957e,
    0x0afc2f19, 0x0bb2ef7f, 0x0c759034, 0x0d44d6ca, 0x0e2195bc, 0x0f0cad0d, 0x10070b62, 0x1111aeea,
    0x122da66c, 0x135c120f, 0x149e24d9, 0x15f525b1, 0x176270e3, 0x18e7794b, 0x1a85c9ae, 0x1c3f06d1,
    0x1e14f07d, 0x200963d7, 0x221e5ccd, 0x2455f870, 0x26b2770b, 0x29363e2b, 0x2be3db5c, 0x2ebe06b6,
    0x31c7a55b, 0x3503ccd4, 0x3875c5aa, 0x3c210f44, 0x4009632b, 0x4432b8cf, 0x48a149bc, 0x4d59959e,
    0x52606733, 0x57bad899, 0x5d6e593a, 0x6380b298, 0x69f80e9a, 0x70dafda8, 0x78307d76, 0x7fffffff,
]


def levels():
    """The floor's 256 levels as Q23: INVERSE_DB >> 8, rounded."""
    return [min((v + 128) >> 8, 0x7FFFFF) for v in INVERSE_DB]


def _tables():
    """The Y image {address: [words]} - windows, the transforms' tables, the scatter tables, the level halves - and
    where things are in it: ({(N, L): descriptor}, {N: scatter table}, the level halves, the list, the end)."""
    y = {Y_WIN_S: mdct.window_table(128), Y_WIN_L: mdct.window_table(1024)}
    d_short, tabs, end = mdct.tables(128, Y_TAB, Y_WIN_S, 128)
    y.update(tabs)
    d_long, tabs, end = mdct.tables(1024, end, Y_WIN_L, 1024)
    y.update(tabs)
    words = list(y[d_long])
    words[-5:] = [64, 64 + 1024 - 1, Y_WIN_S, 127, 64]        # a long block behind a short one: the short window's mirror
    y[end] = words
    desc = {(128, 128): d_short, (1024, 1024): d_long, (1024, 128): end}
    end += len(words)
    # the scatter tables: where coefficient k of a block goes in the transform's input (word 2 i = coefficient
    # 2 order[i], word 2 i + 1 = coefficient N - 1 - 2 order[i])
    scatter = {}
    for n in (128, 1024):
        where = [0] * n
        for i, o in enumerate(mdct.order_of(n)):
            where[2 * o] = X_D + 2 * i
            where[n - 1 - 2 * o] = X_D + 2 * i + 1
        y[end] = where
        scatter[n] = end
        end += n
    y[end] = [h for v in levels() for h in (v >> 16, v & 0xFFFF)]
    return y, desc, scatter, end, end + 512, end + 512 + LIST_MAX


# the layout: the level halves and the list come behind the tables
Y_IMAGE, DESC, SCATTER, Y_LHALF, Y_LIST, Y_END = _tables()


def tables():
    """(Y image, {(N, L): descriptor address}, end)."""
    return dict(Y_IMAGE), DESC, Y_END


def program(rig=False, playback=False, parse_flag=None):
    """playback: the form the firmware loads in place of the iPod's AAC program, as the Opus program's: entry 0 runs
    the list, entry 4 (a start without input) only stops; the status word is set. Without it the bare list
    interpreter, for tests - `rig`: with no stop at its end either (a test rig that takes the end as its own).
    parse_flag: the Y word that, when not 0, sends a start to the label "parse" first (a packet decoder on the DSP,
    which writes the residues and the list and comes back to "render")."""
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
            A.endnop()                        # (the decoder lies in other pages of program memory)
            A.brs(3, "parse")
            A.label("render")
        A.pimm(3, X_SCR)                      # the bundles' idle load goes through p3: a mapped address from the start
    # the floor's level table: 24-bit words from their halves in Y (every start: 256 words)
    A.aptr(4, Y_LHALF)
    A.pimm(2, X_LTAB)
    A.aptr(1, 256)
    loop(A, "ltab", lambda: (A.by(2, 4, sel=5), A.shl(2, 2, 8), A.shl(2, 2, 8), A.by(7, 4, sel=5), A.or_(2, 2, 7)),
         lambda: (A.stx(2, 2), A.nop()))
    A.aptr(3, Y_LIST)
    A.label("next")
    A.by(1, 3, sel=5)
    A.tst(3, 1, 4)
    A.brs(3, "h_END", slots=False)
    A.addi(1, 1, -1)
    A.tst(5, 1, 4)
    for i, name in enumerate(OPS[1:]):
        flag = 5 if i % 2 == 0 else 3
        if i == len(OPS) - 2:
            A.brs(flag, "h_" + name)
        else:
            A.brs(flag, "h_" + name, slots=False)
            A.addi(1, 1, -1)
            A.tst(3 if flag == 5 else 5, 1, 4)
    A.jmp("h_END")
    mdct.handler(A, X_SCR)
    A.label("h_OUTPUT")
    A.aldy(1, 3)
    A.pldy(3, 3)
    A.pldy(5, 3)
    A.aldy(2, 3)
    kernel.kloop(A, "output", OUT_KERNEL)
    A.jmp("next")
    A.label("h_COPY")
    A.pldy(2, 3)
    A.pldy(3, 3)
    quads(A, "copy", lambda: None, lambda: A.ldx(2, 3), lambda: (A.stx(2, 2), A.nop()),
          lambda: (A.ldx(2, 3), A.ldx(7, 3), A.stx(2, 2), A.stx(7, 2), A.ldx(2, 3), A.ldx(7, 3)), lambda: (A.stx(2, 2), A.stx(7, 2)))
    A.jmp("next")
    A.label("h_YSET")
    A.aldy(4, 3)
    A.by(2, 3, sel=5)
    A.sty(2, 4)
    A.jmp("next")
    A.label("h_ZERO")
    A.pldy(2, 3)
    quads(A, "zero", lambda: A.ldi(2, 0), lambda: None, lambda: (A.stx(2, 2), A.nop()),
          lambda: (A.stx(2, 2), A.stx(2, 2)), lambda: (A.stx(2, 2), A.stx(2, 2)))
    A.jmp("next")
    # COUPLE magnitude, angle, n: Vorbis's inverse channel coupling of two residue arrays in place. With
    # t = angle (magnitude > 0) or -angle: angle > 0: (magnitude, magnitude - t); else (magnitude + t, magnitude).
    # (Selections as "c ? a + b : b", the conditional ALU form the range decoder runs on the device.)
    A.label("h_COUPLE")
    A.pldy(3, 3)
    A.pstep(2, 3, 5)
    A.pldy(5, 3)
    A.pstep(4, 5, 5)
    A.aldy(1, 3)
    loop(A, "couple", lambda: (A.ldx(2, 3), A.ldx(7, 5), A.neg(8, 7), A.add_(9, 7, 7), A.tst(1, 2, 0), A.aluf(9, 9, 8, 0x23, 1),
                               A.tst(2, 7, 0), A.neg(10, 9), A.add_(11, 2, 9), A.aluf(12, 10, 11, 0x23, 2), A.aluf(13, 10, 2, 0x23, 2)),
         lambda: (A.stx(12, 2), A.stx(13, 4)))
    A.jmp("next")
    # FLOOR residue, scatter table, segments, then per segment: n, level (its table address), base, ady, -adx, sy.
    # Per bin: spectrum = residue * level >> 10, rounded, stored where the table says (the transform's input order);
    # then the line's next step: level += base ; err += ady ; on err >= 0: err -= adx, level += sy (render_line).
    A.label("h_FLOOR")
    A.pldy(3, 3)
    A.aldy(4, 3)
    A.aldy(2, 3)
    A.aptr(5, Y_PSCR)
    A.label("floor_seg")
    A.aldy(1, 3)
    A.by(8, 3, sel=5)
    A.by(10, 3, sel=3)
    A.sar(10, 10, 8)
    A.by(11, 3, sel=5)
    A.by(12, 3, sel=3)
    A.sar(12, 12, 8)
    A.by(13, 3, sel=3)
    A.sar(13, 13, 8)
    A.mov(9, 12)
    loop(A, "floor_bin", lambda: (A.sty1(8, 5), A.pldy(5, 5, step=False), A.xl1(3, 5), A.ldx(2, 3),
                                  A.mac(4, 2, 3, 0x54, lo=7),
                                  A.shl(4, 4, 14), A.lsr(7, 7, 9), A.addi(7, 7, 1), A.lsr(7, 7, 1), A.add_(4, 4, 7),
                                  A.add_(8, 8, 10), A.add_(9, 9, 11), A.tst(5, 9, 2), A.aluf(9, 12, 9, 0x23, 5), A.aluf(8, 13, 8, 0x23, 5)),
         lambda: (A.pldy(2, 4), A.stx(4, 2, step=5)))
    A.cnt(2, 3)
    A.brc(3, "floor_seg")
    A.jmp("next")
    A.label("h_END")
    if not rig:
        A.stop()
    return A


def layout():
    """The renderer's part of the C header of the layout (joined.py: src/formats/vorbis_layout.h)."""
    desc = DESC
    order = {n: mdct.order_of(n) for n in (128, 1024)}
    h = ["/* SPDX-License-Identifier: GPL-3.0-or-later */",
         "/* The DSP's Vorbis program as the ARM sees it: where a block's residues go, the operation list's codes and",
         "   addresses. Written by the program's generator (python3 -m toolkit.sm1 layout vorbis <this file>): the",
         "   two must come from the same run. */",
         "#ifndef VORBIS_LAYOUT_H", "#define VORBIS_LAYOUT_H",
         "enum { " + ", ".join(f"SM1V_OP_{n} = {i}" for i, n in enumerate(OPS)) + " };",
         f"#define SM1V_SHIFT {SHIFT}               /* the residues are the decoded values >> this, rounded */",
         f"#define SM1V_LEAD {LEAD}               /* sample pairs of silence from a start whose block follows no other */",
         f"#define SM1V_X_DATA0 {X_DATA[0]:#x}", f"#define SM1V_X_DATA1 {X_DATA[1]:#x}",
         f"#define SM1V_X_AREA0 {X_AREA[0]:#x}", f"#define SM1V_X_AREA1 {X_AREA[1]:#x}", "#define SM1V_AREA_WORDS 1536",
         f"#define SM1V_Y_PCM0 {Y_PCM[0]:#x}", f"#define SM1V_Y_PCM1 {Y_PCM[1]:#x}", f"#define SM1V_Y_LIST {Y_LIST:#x}",
         f"#define SM1V_LIST_MAX {LIST_MAX}",
         f"#define SM1V_X_D {X_D:#x}                /* the transform's input: FLOOR writes it, IMDCT reads it */",
         f"#define SM1V_X_LEVELS {X_LTAB:#x}           /* the floor's 256 levels (the program sets them up) */",
         f"#define SM1V_Y_SCATTER_SHORT {SCATTER[128]:#x}   /* FLOOR's tables: where a block's coefficients go in SM1V_X_D */",
         f"#define SM1V_Y_SCATTER_LONG {SCATTER[1024]:#x}",
         f"#define SM1V_DESC_SHORT {desc[(128, 128)]:#x}        /* 128 coefficients, overlap 128 */",
         f"#define SM1V_DESC_LONG {desc[(1024, 1024)]:#x}         /* 1,024 coefficients, overlap 1,024 */",
         f"#define SM1V_DESC_MIXED {desc[(1024, 128)]:#x}        /* 1,024 coefficients behind a short block: overlap 128 */",
         "/* The transform's input order: the words 2 i and 2 i + 1 of a channel's data take the coefficients",
         "   2 order[i] and N - 1 - 2 order[i]. */"]
    h.append("#ifdef SM1V_ORDER_TABLES")
    for n in (128, 1024):
        o = order[n]
        h.append(f"static const unsigned short sm1v_order_{n}[{len(o)}] = {{")
        for i in range(0, len(o), 16):
            h.append("    " + ", ".join(str(v) for v in o[i:i + 16]) + ",")
        h.append("};")
    h.append("#endif")
    h.append("/* The floor's levels as the program holds them (Q23), for a model of it. */")
    h.append("#ifdef SM1V_LEVEL_TABLE")
    lv = levels()
    h.append("static const unsigned sm1v_levels[256] = {")
    for i in range(0, 256, 8):
        h.append("    " + ", ".join(f"{v:#x}" for v in lv[i:i + 8]) + ",")
    h.append("};")
    h.append("#endif")
    h.append("#endif")
    return "\n".join(h) + "\n"
