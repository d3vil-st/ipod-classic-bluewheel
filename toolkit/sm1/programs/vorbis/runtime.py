# SPDX-License-Identifier: GPL-3.0-or-later
"""The Vorbis packet decoder's runtime as DSP code (the Python of each routine is in decoder.py): the bit reader, the
codeword decode through a book's fast table and tree, the two-channel partition, the list writes.

The bit reader's state lives in registers the compiled code leaves alone: r10 the window (the packet's next bits, the
first one lowest), r11 how many of them are there, r12 the packet's bits left (below 0: a read went past the end);
a6 the next halfword of the packet. Routines take their arguments in r1 .. and use r2 - r5, r9, a7, c2, c3 (and
what they say)."""
from .decoder import FAST
from ..opus import runtime as _opus
from ..opus.compiler import Runtime

W, NV, LEFT = 10, 11, 12
A_PKT, A_T = 6, 7


def refill(A, tag):
    """At least 8 bits in the window (r2 is used)."""
    A.addi(2, NV, -8)
    A.tst(2, 2, 2)
    A.brs(2, tag)
    A.by(2, A_PKT, sel=5)
    A.shift(2, 2, NV, "logical")
    A.or_(W, W, 2)
    A.addi(NV, NV, 15)
    A.addi(NV, NV, 1)
    A.label(tag)


def codeword(A, tag, y_root):
    """One codeword of the book whose fast table is at the address in r5 and whose root's address is in Y[y_root]:
    r3 <- its leaf (payload in the low 15 bits). The window, its count and the bits left move on."""
    refill(A, tag + "_r")
    A.ldi(2, (1 << FAST) - 1)
    A.and_(2, W, 2)
    A.add_(2, 2, 2)
    A.add_(2, 2, 5)
    A.ar(A_T, 2)
    A.by(3, A_T, sel=5)
    A.yld(4, A_T)
    A.shiftr(W, W, 4, "logical")
    A.sub(NV, NV, 4)
    A.sub(LEFT, LEFT, 4)
    A.lsr(2, 3, 15)
    A.tst(2, 2, 5)
    A.brs(2, tag + "_leaf")
    # a code longer than the fast table: on through the tree, a bit at a time, from the node in r3
    A.aptr(A_T, y_root)
    A.yld(4, A_T)
    A.label(tag + "_bit")
    A.add_(3, 3, 3)
    A.add_(3, 3, 4)
    refill(A, tag + "_r2")
    A.ldi(2, 1)
    A.and_(2, W, 2)
    A.lsr(W, W, 1)
    A.addi(NV, NV, -1)
    A.addi(LEFT, LEFT, -1)
    A.add_(3, 3, 2)
    A.ar(A_T, 3)
    A.yld(3, A_T)
    A.lsr(2, 3, 15)
    A.tst(2, 2, 5)
    A.brc(2, tag + "_bit")
    A.label(tag + "_leaf")


def book_entry(A, table, books_at, y_root, dim=None):
    """Book r1's entry: its root's address into Y[y_root], its fast table's address into r5 (its dimension into
    r_dim)."""
    A.add_(2, 1, 1)
    A.add_(2, 2, 1)
    A.ldi(3, table + books_at)
    A.add_(2, 2, 3)
    A.ar(A_T, 2)
    A.by(4, A_T, sel=5)
    A.ldi(3, table)
    A.add_(4, 4, 3)
    A.aptr(2, y_root)
    A.sty(4, 2)
    A.by(dim or 5, A_T, sel=5)
    A.yld(5, A_T)
    A.add_(5, 5, 3)


def runtime(y_pkt, y_scratch, table, books_at, x_data, y_list):
    """The routines for the compiler. y_scratch: three halfwords of the runtime's own; table: the setup's address."""
    y_root, y_ptr = y_scratch, y_scratch + 1
    _opus.Y_LIST = y_list

    def b_init(A):
        A.shl(LEFT, 1, 3)
        A.ldi(W, 0)
        A.ldi(NV, 0)
        A.aptr(A_PKT, y_pkt)

    def b_eop(A):
        A.lsr(1, LEFT, 15)
        A.lsr(1, 1, 8)

    def b_bits(A):
        refill(A, "r")
        A.sub(LEFT, LEFT, 1)
        A.tst(2, LEFT, 1)
        A.brs(2, "eop")
        A.ldi(2, 1)
        A.shift(2, 2, 1, "logical")
        A.addi(2, 2, -1)
        A.and_(3, W, 2)
        A.shiftr(W, W, 1, "logical")
        A.sub(NV, NV, 1)
        A.mov(1, 3)
        A.jmp("end")
        A.label("eop")
        A.ldi(1, 0)
        A.label("end")

    def b_book(A):
        book_entry(A, table, books_at, y_root)
        codeword(A, "c", y_root)
        A.ldi(2, 0x7FFF)
        A.and_(1, 3, 2)
        A.tst(2, LEFT, 1)
        A.brc(2, "end")
        A.ldi(1, 0)
        A.addi(1, 1, -1)
        A.label("end")

    def b_part2(A):
        # r1 the book, r2 the first coefficient, r3 the values; p2 / p4 the two channels' places, r9 the values left,
        # r13 the book's dimension
        A.ldi(4, x_data)
        A.add_(4, 4, 2)
        A.aptr(2, y_ptr)
        A.sty(4, 2)
        A.ldi(5, 1024)
        A.add_(4, 4, 5)
        A.sty(4, 2)
        A.aptr(2, y_ptr)
        A.pldy(2, 2)
        A.pldy(4, 2)
        A.mov(9, 3)
        book_entry(A, table, books_at, y_root, dim=13)
        A.label("cw")
        codeword(A, "c", y_root)
        A.tst(2, LEFT, 1)
        A.brs(2, "eop")
        A.ldi(2, 0x7FFF)
        A.and_(3, 3, 2)
        A.ldi(2, table)
        A.add_(3, 3, 2)
        A.ar(A_T, 3)
        A.lsr(2, 13, 1)
        A.ar(1, 2)
        A.label("pair")
        A.by(2, A_T, sel=3)
        A.xl1(3, 2)
        A.add_(3, 3, 2)
        A.stx(3, 2)
        A.by(2, A_T, sel=3)
        A.xl1(3, 4)
        A.add_(3, 3, 2)
        A.stx(3, 4)
        A.cnt(1, 3)
        A.brc(3, "pair")
        A.sub(9, 9, 13)
        A.tst(2, 9, 0)
        A.brs(2, "cw")
        A.ldi(1, 1)
        A.jmp("end")
        A.label("eop")
        A.ldi(1, 0)
        A.label("end")

    def b_zero(A):
        A.ldi(4, x_data)
        A.add_(4, 4, 1)
        A.aptr(1, y_ptr)
        A.sty(4, 1)
        A.aptr(1, y_ptr)
        A.pldy(2, 1)
        A.lsr(2, 2, 1)
        A.ar(1, 2)
        A.ldi(3, 0)
        A.label("z")
        A.cnt(1, 3)
        A.brc(3, "z", slots=False)
        A.stx(3, 2)
        A.stx(3, 2)

    sub = _opus.sub
    return {
        "bs_init": sub(b_init, 0), "bs_eop": sub(b_eop), "bits": sub(b_bits), "book": sub(b_book), "part2": sub(b_part2),
        "res_zero": sub(b_zero, 0),
        "udiv": sub(_opus.b_udiv),
        "put": Runtime("stmt", gen=_opus.put_gen), "list_pos": Runtime("expr", gen=_opus.list_pos_gen),
        "list_set": Runtime("stmt", gen=_opus.list_set_gen), "list_poke": Runtime("stmt", gen=_opus.list_poke_gen),
    }
