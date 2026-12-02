# SPDX-License-Identifier: GPL-3.0-or-later
"""The Opus program's hand-written search routines (toolkit/sm1/programs/opus/runtime.py) against the parser's
model, in the assembler's simulator: the bit allocation's two searches on random arrays, the cases where only the
lowest band or no band reaches its threshold among them, and the registers they borrow given back - for frames of two
channels and of one (the floor 16 or 8, the allocation table's entries taken twice or once).
No toolchain and no Apple inputs needed."""

import random
import unittest

from toolkit.sm1.asm import Asm, State
from toolkit.sm1.programs.opus import compiled, parser as P, runtime as RT

KEPT = {7: 0x123456, 8: 0x7, 9: 0xFFFF00, 10: 0x8000, 11: 0x2345, 12: 0x5A5A5A, 14: 0x10, 15: 0xABCDEF}


class Searches(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        compiled.build()                      # (the arrays' places, as in the program)
        cls.x_save = P.ALLOCW.addr + 4000      # (an X area of its own; the program's is behind the tables)
        cls.y_ptr = 0x1D8C

    def run_routine(self, build, total):
        A = Asm()
        for r, v in KEPT.items():
            A.ldi(r, v >> 8)
            A.shl(r, r, 8)
            A.ldi(1, v & 0xFF)
            A.or_(r, r, 1)
        A.ldi(1, total >> 8)
        A.shl(1, 1, 8)
        A.ldi(2, total & 0xFF)
        A.or_(1, 1, 2)
        A.ldi(2, P.a_floor)                   # (the second argument: the floor)
        A.call("fn")
        A.jmp("end")
        A.label("fn")
        build(A)
        A.ret()
        A.label("end")
        A.nop()
        st = State()
        for arr in (P.BITS1, P.BITS2, P.CAP, P.OFFSETS, P.THRESH, P.TRIM_OFF, P.ALLOCW):
            mem = st.x if getattr(arr, "mem", "Y") == "X" else st.y
            for i, v in enumerate(arr):
                mem[arr.at(i)] = v & (0xFFFFFF if mem is st.x else 0xFFFF)
        for arr in (P.BITS1, P.OFFSETS, P.CAP):    # (the loops read one word below the lowest band)
            st.y[arr.addr - 1] = 0
        st.y[self.y_ptr] = 0
        A.run(st, limit=200_000)
        self.assertEqual({r: st.r[r] for r in KEPT}, KEPT, "registers given back")
        return st.r[1]

    def arrays(self, rnd, low_only=False, none=False):
        for j in range(21):
            P.CAP[j] = rnd.randint(1072, 9792)
            P.THRESH[j] = rnd.randint(P.a_floor, 264)
            P.OFFSETS[j] = rnd.choice([0, 0, 0, rnd.randint(0, 4576)])
            P.TRIM_OFF[j] = P.OFFSETS[j] + rnd.randint(-512, 128)
            P.BITS1[j] = rnd.randint(0, 6336)
            P.BITS2[j] = rnd.randint(0, 7392)
            if (low_only and j) or none:
                P.BITS1[j], P.BITS2[j], P.THRESH[j], P.OFFSETS[j] = rnd.randint(0, 15), 0, 264, 0
                P.TRIM_OFF[j] = -2048
            if low_only and not j:
                P.BITS1[j], P.THRESH[j] = 200, P.a_floor

    def test_the_searches_against_the_model(self):
        rnd = random.Random(1)
        alloc = {"bits1": P.BITS1.addr, "bits2": P.BITS2.addr, "cap": P.CAP.addr, "thresh": P.THRESH.addr, "x_save": self.x_save}
        bits = RT.b_bits_search(**alloc)
        rows = RT.b_alloc_search(allocw=P.ALLOCW.addr, trim=P.TRIM_OFF.addr, offsets=P.OFFSETS.addr, cap=P.CAP.addr, thresh=P.THRESH.addr,
                                 x_save=self.x_save, y_ptr=self.y_ptr)
        try:
            for case in range(240):
                P.ch = 2 if case < 120 else 1
                P.a_floor = P.ch << P.BITRES
                self.arrays(rnd, low_only=case % 6 == 1, none=case % 6 == 2)
                total = rnd.choice([0, 1, 300, rnd.randint(0, 81600)])
                with self.subTest(case=case, ch=P.ch, total=total):
                    self.assertEqual(self.run_routine(bits, total), P.bits_search(21, total), "interp_bits2pulses' search")
                    self.assertEqual(self.run_routine(rows, total), P.alloc_search(21, total), "compute_allocation's search")
        finally:
            P.ch, P.a_floor = 2, 16


if __name__ == "__main__":
    unittest.main()
