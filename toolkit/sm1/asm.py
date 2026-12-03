# SPDX-License-Identifier: GPL-3.0-or-later
"""An assembler for the audio DSP (SM1) of the iPod classic, and the hooks of an exact simulator.

A program is a list of instructions, each carrying its words and - for the simulator - its effect on the machine
state (data registers r, pointer bank p, address registers a, test registers t, flags c, X and Y memory), with labels
and branches (two delay slots). Every method of Asm that adds an instruction is an operation of the assembly
language (listing.py writes and reads programs as text by these names). The simulator runs the effects, not the
words, on the arithmetic of model.py.

Unknown values are None: reading one is an error (r0 and r6 after a bundle, for instance).
"""
from . import model
from .enc import ALU1, AOP, APTR, A_FROM_Y, BR1, LDI2, NOP, XLD, BRN, CNT, MAC48, STP, BX, FLAG_CODES
from .enc import BRC, CEVAL, GB, TST, YST

M = 0xFFFFFF


def sx(v, bits=24):
    v &= (1 << bits) - 1
    return v - (1 << bits) if v >> (bits - 1) else v


class State:
    def __init__(self, x=None, y=None):
        self.r, self.p, self.a, self.t, self.c = [None] * 16, [None] * 32, [None] * 16, [None] * 16, [None] * 16
        self.x, self.y = dict(x or {}), dict(y or {})
        self.cycles = 0

    def R(self, n):
        v = self.r[n]
        if v is None:
            raise ValueError(f"r{n} is read but holds nothing known")
        return v

    def X(self, addr):
        if addr not in self.x:
            raise ValueError(f"X[{addr:#x}] is read before it is written")
        return self.x[addr]

    def Y(self, addr):
        if addr not in self.y:
            raise ValueError(f"Y[{addr:#x}] is read before it is written")
        return self.y[addr]


class Ins:
    def __init__(self, words, fn, text=""):
        self.words, self.fn, self.text = list(words), fn, text


_calls = []                                      # the operations being carried out: [name, args, kwargs, instructions made]


def _operation(name, method):
    def call(self, *args, **kwargs):
        _calls.append([name, args, kwargs, 0])
        before = len(self.items)
        try:
            return method(self, *args, **kwargs)
        finally:
            _calls.pop()
            made = [it for it in self.items[before:] if not isinstance(it, tuple)]
            if len(made) == 1:
                made[0].op = (name, args, kwargs, 0)     # the widest operation that is this one instruction names it
    call.__name__, call.__doc__ = name, method.__doc__
    return call


class Asm:
    def __init__(self):
        self.items = []          # Ins, ("label", name), or branch placeholders (Ins with .target)

    # --- building ---------------------------------------------------------------------------------------------------
    def add(self, words, fn, text=""):
        ins = Ins(words if isinstance(words, list) else [words], fn, text)
        if _calls:
            # the operation that made it (the innermost one) and which of that call's instructions it is
            call = _calls[-1]
            ins.op = (call[0], call[1], call[2], call[3])
            call[3] += 1
        self.items.append(ins)
        return ins

    def label(self, name):
        self.items.append(("label", name))

    def extend(self, other):
        self.items += other.items

    # --- the idioms ---------------------------------------------------------------------------------------------------
    def nop(self, n=1):
        for _ in range(n):
            self.add(NOP, lambda s: None, "nop")

    def endnop(self):
        """A NOP with the end marker (0xc0000005): clears the state a taken skip or some multi-word instructions leave,
        which would make the next jump into another page of program memory fetch from the old one (seen on
        the device)."""
        self.add(0xC0000005, lambda st: None, "end-marked nop")

    def alu(self, d, a, b, code, s=0, func=1, b23=0):
        """r_d <- the one-word ALU (model.result) on r_a, r_b."""
        def fn(st):
            vb = st.r[b]
            if vb is None:
                # B holds nothing known: fine only if the operation does not read it
                probe = {model.result(code, func, b23, s, st.R(a), t) for t in (0, 1, 3, 0x17, 0x123456, 0x7FFFFF, 0xFFFFFE)}
                if len(probe) != 1:
                    raise ValueError(f"r{b} is read but holds nothing known")
                vb = 0
            v = model.result(code, func, b23, s, st.R(a), vb)
            assert v is not None, (code, func, b23, s)
            st.r[d] = v & M
        self.add(ALU1(d, a, b, code, s, func=func, bit23=b23), fn, f"r{d} <- alu{code:02x}.{func}.{b23}.{s}(r{a}, r{b})").spec = ("alu", (d, a, b, code, s, func, b23))

    def add_(self, d, a, b):
        self.alu(d, a, b, 0x00, 0, 0, 0)

    def sub(self, d, a, b):
        self.alu(d, a, b, 0x00, 0, 0, 1)

    def mov(self, d, a):
        self.alu(d, a, 0, 0x0C, 0, 1, 0)

    def shl(self, d, a, n, sat=False):
        self.alu(d, a, 0, 0x01 if sat else 0x00, n, 1, 0)

    def sar(self, d, a, n, rnd=False):
        self.alu(d, a, 0, 0x04 if rnd else 0x03, n, 1, 0)

    def lsr(self, d, a, n):
        self.alu(d, a, a, 0x19, n, 1, 0)

    def or_(self, d, a, b):
        self.alu(d, a, b, 0x1D, 0, 1, 0)

    def and_(self, d, a, b):
        self.alu(d, a, b, 0x1D, 0, 1, 1)

    def neg(self, d, a):
        self.alu(d, a, 0, 0x0C, 0, 3, 0)

    def addi(self, d, a, n):
        """r_d <- r_a + n (n = -15 .. 15)."""
        self.alu(d, a, 0, 0x09, abs(n), 0, 0 if n >= 0 else 1)

    def signbits(self, d, a):
        """r_d <- the number of redundant sign bits of r_a (24 for 0)."""
        self.alu(d, a, 0, 0x1F, 0, 2, 1)

    def lzc(self, d, a):
        """r_d <- the number of leading zero bits of r_a (24 bits)."""
        self.alu(d, a, 0, 0x19, 0, 2, 1)

    def shift(self, d, a, cnt, kind="sat"):
        """r_d <- r_a shifted left by the signed count in r_cnt (right when negative): "sat" saturates left and
        rounds right, "arith" and "logical" do neither."""
        self.alu(d, a, cnt, {"arith": 0x06, "sat": 0x07, "logical": 0x08}[kind], 8, 1, 0)

    def shiftr(self, d, a, cnt, kind="logical"):
        """r_d <- r_a shifted right by the count in r_cnt."""
        self.alu(d, a, cnt, {"arith": 0x06, "sat": 0x07, "logical": 0x08}[kind], 0, 1, 0)

    def aluf(self, d, a, b, code, k, func=0, b23=0):
        """The ALU codes that take a flag (format 0x0e): 0x3f = the operation plus c_k; 0x23 = the operation when
        c_k is set, r_b when it is clear."""
        def fn(st):
            v = model.result_flag(code, func, b23, 0, st.R(a), st.R(b), st.c[k])
            assert v is not None, (code, func, b23)
            st.r[d] = v & M
        self.add([0x0E | code << 25, a << 28 | k << 24 | 1 << 18 | func << 16 | b23 << 15 | d << 8 | b << 4], fn,
                 f"r{d} <- aluf{code:02x}.{func}.{b23}(r{a}, r{b}, c{k})")

    def ialu(self, ri, imm, d, a, b, code, s=0, func=1, b23=0):
        """r_ri <- #imm (16 bits, zero-extended) and r_d <- the one-word ALU on r_a, r_b as they were before the
        instruction - format 0x0e with the load selector 6 (the form of `aluf` with an immediate)."""
        assert ri and d and ri != d and code not in FLAG_CODES and code not in (0x20, 0x22)
        def fn(st):
            vb = st.r[b]
            if vb is None:
                probe = {model.result(code, func, b23, s, st.R(a), t) for t in (0, 1, 3, 0x17, 0x123456, 0x7FFFFF, 0xFFFFFE)}
                if len(probe) != 1:
                    raise ValueError(f"r{b} is read but holds nothing known")
                vb = 0
            v = model.result(code, func, b23, s, st.R(a), vb)
            assert v is not None, (code, func, b23, s)
            st.r[d] = v & M
            st.r[ri] = imm & 0xFFFF
        ins = self.add([0x0E | (imm & 0xFFFF) << 5 | ri << 21 | code << 25,
                        a << 28 | s << 20 | 1 << 18 | func << 16 | b23 << 15 | 6 << 12 | d << 8 | b << 4], fn,
                       f"r{d} <- alu{code:02x}.{func}.{b23}.{s}(r{a}, r{b}) ; r{ri} <- #{imm:#x}")
        ins.spec = ("ialu", (ri, imm, d, a, b, code, s, func, b23))
        return ins

    def amov(self, d, s):
        """a_d <- a_s."""
        self.add([0x10 | s << 5 | d << 9, 0x40000000 | 1 << 20 | 1 << 18], lambda st: st.a.__setitem__(d, st.a[s]), f"a{d} <- a{s}")

    def ldi(self, r, imm):
        self.add(LDI2(r, imm), lambda st: st.r.__setitem__(r, imm & 0xFFFF), f"r{r} <- #{imm:#x}").spec = ("ldi", (r, imm & 0xFFFF))

    def aptr(self, k, addr):
        self.add(APTR(k, addr), lambda st: st.a.__setitem__(k, addr & 0xFFFF), f"a{k} <- #{addr:#x}").spec = ("aptr", (k, addr))

    def timm(self, k, v):
        self.add(0x0200000C | k << 27 | (v & 0xFFFF) << 5, lambda st: st.t.__setitem__(k, sx(v, 16)), f"t{k} <- #{v}")

    def pimm(self, d, addr):
        """p_d <- addr (through p1; r0 is lost)."""
        assert d != 1
        def fn(st):
            st.p[1] = st.p[d] = addr
            st.r[0] = None
        self.add(XLD(addr, 0) + AOP(d, 1), fn, f"p{d} <- #{addr:#x}")

    def pstep(self, d, s, step=5, F=0):
        """p_d <- step(p_s): 5 = p, 0 = p + 1, 1 = p - 1 (format 0x12, the pointer copy); 2 = p + t_F (the
        form with w1 bit 20, d = s)."""
        def fn(st):
            st.p[d] = (st.p[s] + {5: 0, 0: 1, 1: -1, 2: st.t[F] if step == 2 else 0}[step]) & 0xFFFF
        if step == 2:
            assert d == s
            words = [0x12 | F << 13 | 2 << 21 | s << 26 | (d & 1) << 31, 0xA0100000 | d >> 1]
        else:
            words = AOP(d, s, step)
        self.add(words, fn, f"p{d} <- step{step}(p{s}, t{F})")

    def bx(self, load_ptr, dest, mul=None, step=None):
        """The 6-word bundle: r_dest <- X[p_load]; mul = (hi dest, data, coef): the fractional product's high word
        to r_hi and its low word to r6; step = (d, s): p_d <- p_s + 1. Without mul, r6 is lost; dest 0 = no load."""
        slot = (mul[0] << 9 | mul[1] << 5 | mul[2] << 1) if mul else 0
        def fn(st):
            # a word nothing has written loads as "unknown": an error only if the register is then used (a loop
            # that loads one element ahead reads past its last one)
            v = st.x.get(st.p[load_ptr]) if dest else None
            if mul:
                p2 = 2 * sx(st.R(mul[1])) * sx(st.R(mul[2]))
            st.r[0] = None
            st.r[6] = (p2 & M) if mul else None
            if mul:
                st.r[mul[0]] = (p2 >> 24) & M
            if dest:
                st.r[dest] = v
            if step:
                st.p[step[0]] = (st.p[step[1]] + 1) & 0xFFFF
        self.add(BX(load_ptr, dest, slot, step), fn, f"bundle: r{dest} <- X[p{load_ptr}] {mul or ''} {step or ''}")

    def ldx(self, dest, ptr):
        """r_dest <- X[p++]."""
        self.bx(ptr, dest, step=(ptr, ptr))

    def by(self, dest, a, sel=3, astep=2):
        """r_dest <- Y[a] through the load selector (3: << 8, 4: << 7, 5: as it is) ; a <- a + 1 (astep 2), a - 1
        (4) or a (0). The bundle with a Y load."""
        def fn(st):
            d = st.Y(st.a[a])
            st.r[dest] = {3: (d << 8) & M, 4: (d << 7) & M, 5: d & 0xFFFF}[sel]
            st.r[0] = None
            st.a[a] = (st.a[a] + {2: 1, 4: -1, 0: 0}[astep]) & 0xFFFF
        self.add([0x00000002, 0x2000 | a << 3 | astep << 7, 0, a << 27, sel << 11 | dest << 3, 0x1A00], fn, f"r{dest} <- Y[a{a}] sel {sel}")

    def yld(self, dest, a, shl8=False):
        """r_dest <- Y[a] zero-extended (or << 8), the address register unchanged: a two-word pair
        (format 0x10 shape 000, an empty ALU word with a Y load)."""
        def fn(st):
            d = st.Y(st.a[a])
            st.r[dest] = (d << 8) & M if shl8 else d & 0xFFFF
        self.add([0x00000010, (0x19 if shl8 else 0x29) << 19 | 1 << 13 | a << 25 | dest << 9], fn, f"r{dest} <- Y[a{a}]{' << 8' if shl8 else ''}")

    def yl7(self, dest, a, signed=True, set=None, alu=None):
        """r_dest <- Y[a], sign-extended from 16 bits (or as it is); set = (k, addr): a_k <- addr, after the read took
        its address (k may be a); alu = (d, ra, rb, code, func, b23): r_d <- the ALU on r_ra, r_rb as they were before
        the instruction (shift field 0). Format 0x10 shape 111, the dense load (the model agrees with the device on 245
        distinct instructions, 108 of them sign-extending through the register they set)."""
        ad, imm = set if set else (0, 0)
        d2, ra, rb, code, func, b23 = alu if alu else (0, 0, 0, 0, 0, 0)
        assert dest and not (alu and d2 == dest) and code not in FLAG_CODES and code not in (0x20, 0x22)
        def fn(st):
            d = st.Y(st.a[a])
            if alu:
                vb = st.r[rb]
                if vb is None:
                    probe = {model.result(code, func, b23, 0, st.R(ra), t) for t in (0, 1, 3, 0x17, 0x123456, 0x7FFFFF, 0xFFFFFE)}
                    if len(probe) != 1:
                        raise ValueError(f"r{rb} is read but holds nothing known")
                    vb = 0
                v = model.result(code, func, b23, 0, st.R(ra), vb)
                assert v is not None, (code, func, b23)
            st.r[dest] = sx(d, 16) & M if signed else d & 0xFFFF
            if alu:
                st.r[d2] = v & M
            if set:
                st.a[ad] = imm & 0xFFFF
        text = (f"r{d2} <- alu{code:02x}.{func}.{b23}.0(r{ra}, r{rb}) ; " if alu else "") + f"r{dest} <- Y[a{a}]{' sx' if signed else ''}" \
            + (f" ; a{ad} <- #{imm:#x}" if set else "")
        ins = self.add([0x10 | (imm & 0xFFFF) << 5 | dest << 21 | code << 25 | (ad & 1) << 31,
                        7 << 29 | a << 25 | (1 if signed else 5) << 22 | ra << 18 | 2 << 16 | rb << 12 | func << 10 | b23 << 9 | 1 << 7
                        | d2 << 3 | ad >> 1], fn, text)
        ins.spec = ("yl7", dict(dest=dest, a=a, signed=signed, set=set, alu=alu))
        return ins

    def sty2(self, rs, a, set=None):
        """Y[a] <- the low 16 bits of r ; set = (k, addr): a_k <- addr, after the store took its address (k may be
        a). Format 0x10 shape 010 with the address unit's op 10 (0 + immediate), the dense store (the model
        agrees with the device on 245 distinct instructions)."""
        ad, imm = set if set else (0, 0)
        assert rs
        def fn(st):
            st.y[st.a[a]] = st.R(rs) & 0xFFFF
            if set:
                st.a[ad] = imm & 0xFFFF
        ins = self.add([0x10 | a << 5 | ad << 9 | 10 << 17 | (imm & 0xF) << 28, 0x40000000 | 1 << 20 | 1 << 18 | 3 << 16 | rs << 12 | (imm & 0xFFFF) >> 4],
                       fn, f"Y[a{a}] <- r{rs}" + (f" ; a{ad} <- #{imm:#x}" if set else ""))
        ins.spec = ("sty2", dict(rs=rs, a=a, set=set))
        return ins

    def yl1(self, dest, a):
        """r_dest <- Y[a] sign-extended, one word (format 0x09 with bit 13: the model agrees with the device on
        121 instructions of this plain shape, every register pair tried)."""
        def fn(st):
            st.r[dest] = sx(st.Y(st.a[a]), 16) & M
        ins = self.add(0x40002009 | dest << 26 | a << 5, fn, f"r{dest} <- Y[a{a}] sx")
        ins.spec = ("yl1", dict(dest=dest, a=a))
        return ins

    def sty1(self, rs, a):
        """Y[a] <- the low 16 bits of r, one word (format 0x08, top bits 01: the model agrees with the device on
        165 instructions)."""
        assert rs
        def fn(st):
            st.y[st.a[a]] = st.R(rs) & 0xFFFF
        ins = self.add(0x40000608 | rs << 22 | a << 5, fn, f"Y[a{a}] <- r{rs}")
        ins.spec = ("sty1", dict(rs=rs, a=a))
        return ins

    def ppt(self, d, addr):
        """p_d <- addr, one word (format 0x06 with the pointer field: the model agrees with the device on 384
        instructions; p25 .. p31 do not take a value)."""
        assert 0 < d < 25
        self.add(0x40000006 | d << 21 | (addr & 0xFFFF) << 5, lambda st: st.p.__setitem__(d, addr & 0xFFFF), f"p{d} <- #{addr:#x}")

    def xl1(self, dest, ptr):
        """r_dest <- X[p], one word (format 0x09 with bit 20; the model agrees with the device on 52 instructions)."""
        assert dest
        self.add(0x40100009 | dest << 22 | ptr << 15, lambda st: st.r.__setitem__(dest, st.X(st.p[ptr])), f"r{dest} <- X[p{ptr}]")

    def xst1(self, rs, ptr):
        """X[p] <- r, one word (format 0x0a; the model agrees with the device on 105 instructions)."""
        assert rs
        # (a register that holds nothing known is stored as that: a callee saving a register its caller never set)
        self.add(0x4030000A | ptr << 11 | rs << 16, lambda st: st.x.__setitem__(st.p[ptr], st.r[rs]), f"X[p{ptr}] <- r{rs}")

    def mac(self, hi, x, y, mode, acchi=0, acclo=0, lo=0):
        """(r_hi : r_lo) <- the multiplier in `mode` on r_x, r_y with the accumulator (r_acchi : r_acclo)."""
        def fn(st):
            acc = mode & 3
            # the integer modes with one signed operand: this format's x and y are the other way round (round kern_asm)
            vx, vy = (st.R(y), st.R(x)) if mode & 64 else (st.R(x), st.R(y))
            res = model.multiply(mode, vx, vy, st.R(acchi) if acc else None, st.R(acclo) if acc else None)
            assert res is not None and res[1] is not None, mode
            if lo:
                st.r[lo] = res[0]
            if hi:
                st.r[hi] = res[1]
        self.add(MAC48(hi, x, y, mode, acchi, acclo, lo), fn, f"r{hi}:r{lo} <- mul{mode:02x}(r{x}, r{y}; r{acchi}:r{acclo})")

    def stx(self, rs, ptr, step=0):
        """X[p] <- r ; p <- p + 1 (step 0), p - 1 (1), p (5). The pointer is even."""
        assert ptr % 2 == 0
        def fn(st):
            st.x[st.p[ptr]] = st.r[rs]        # (nothing known is stored as that, as by xst1)
            st.p[ptr] = (st.p[ptr] + {0: 1, 1: -1, 5: 0}[step]) & 0xFFFF
        self.add(STP(rs, ptr, step), fn, f"X[p{ptr}] <- r{rs}")

    def sty(self, rs, a):
        """Y[a] <- the low 16 bits of r ; a <- a + 1."""
        def fn(st):
            st.y[st.a[a]] = st.R(rs) & 0xFFFF
            st.a[a] = (st.a[a] + 1) & 0xFFFF
        self.add([0x10 | a << 5 | a << 9 | 2 << 17, 0x40000000 | 1 << 20 | 1 << 18 | 3 << 16 | rs << 12], fn, f"Y[a{a}++] <- r{rs}")

    def pldy(self, pd, a, step=True):
        """p_pd <- Y[a] (; a <- a + 1)."""
        def fn(st):
            st.p[pd] = st.Y(st.a[a])
            if step:
                st.a[a] = (st.a[a] + 1) & 0xFFFF
        self.add([0x10 | a << 5 | (a << 9 | 2 << 17 if step else 0) | pd << 21, 0x40000000 | 1 << 20 | 1 << 18 | 2 << 16], fn, f"p{pd} <- Y[a{a}]")

    def aldy(self, ad, a, variant=0):
        """a_ad <- Y[a] ; a <- a + 1: the address load, then the step (two instructions). variant 1: one
        instruction, the datum to a_d and the stepped address to the second address register (under test)."""
        assert ad != a
        def load(st):
            st.a[ad] = st.Y(st.a[a])
        def step(st):
            st.a[a] = (st.a[a] + 1) & 0xFFFF
        if variant:
            self.add([0x10 | a << 5 | ad << 9 | 2 << 17 | 1 << 27, 0x40000000 | 1 << 20 | 1 << 18 | 2 << 16 | a << 21],
                     lambda st: (load(st), step(st)), f"a{ad} <- Y[a{a}++]")
            return
        self.add((A_FROM_Y & ~(7 << 9) & ~(7 << 5)) | ad << 9 | a << 5, load, f"a{ad} <- Y[a{a}]")
        self.add([0x10 | a << 5 | a << 9 | 2 << 17, 0x40000000 | 1 << 20 | 1 << 18], step, f"a{a} <- a{a} + 1")

    def aload(self, ad, a):
        """a_ad <- Y[a] (the address load; both registers below 8)."""
        assert ad < 8 and a < 8
        self.add((A_FROM_Y & ~(7 << 9) & ~(7 << 5)) | ad << 9 | a << 5, lambda st: st.a.__setitem__(ad, st.Y(st.a[a])), f"a{ad} <- Y[a{a}]")

    def astep(self, a, by):
        """a <- a + 1 or a - 1."""
        op = {1: 2, -1: 4}[by]
        self.add([0x10 | a << 5 | a << 9 | op << 17, 0x40000000 | 1 << 20 | 1 << 18],
                 lambda st: st.a.__setitem__(a, (st.a[a] + by) & 0xFFFF), f"a{a} <- a{a} {by:+d}")

    def astep1(self, a, by):
        """a <- a + 1 or a - 1, one word (format 0x07, the address unit alone; checked on the device)."""
        self.add(0x40200007 | {1: 1, -1: 2}[by] << 18 | a << 5 | a << 9, lambda st: st.a.__setitem__(a, (st.a[a] + by) & 0xFFFF), f"a{a} <- a{a} {by:+d}")

    def ar(self, ad, rs):
        """a_ad <- the low 16 bits of r_rs (format 0x10, shape 110, with the code the register move has)."""
        self.add([0x10 | 0x0E << 5, 0xC0000000 | 1 << 14 | 2 << 11 | ad << 3 | rs << 18],
                 lambda st: st.a.__setitem__(ad, st.R(rs) & 0xFFFF), f"a{ad} <- r{rs}")

    def ra(self, d, k):
        """r_d <- a_k (format 0x07)."""
        assert k < 8
        self.add(0x40200007 | d << 26 | k << 5, lambda st: st.r.__setitem__(d, st.a[k] & 0xFFFF), f"r{d} <- a{k}")

    def tldy(self, T, a):
        """t_T <- Y[a] (signed) ; a <- a + 1."""
        def fn(st):
            st.t[T] = sx(st.Y(st.a[a]), 16)
            st.a[a] = (st.a[a] + 1) & 0xFFFF
        self.add([0x10 | a << 5 | a << 9 | 2 << 17, 0x40000000 | 1 << 20 | 1 << 18 | 2 << 16 | T << 25], fn, f"t{T} <- Y[a{a}++]")

    def cnt(self, a, k):
        """a <- a - 1 ; c_k <- (a - 1 <= 0)."""
        def fn(st):
            st.a[a] = (st.a[a] - 1) & 0xFFFF
            st.c[k] = int(sx(st.a[a], 16) <= 0)
        self.add(CNT(a, k), fn, f"a{a} <- a{a} - 1 ; c{k} <- (<= 0)")

    def cmp(self, k, a, b, cc, code=0x0B, func=0, b23=1):
        """c_k <- condition cc of (r_a - r_b) by default: 0 > 0, 1 < 0, 2 >= 0, 3 <= 0, 4 == 0, 5 != 0."""
        def fn(st):
            v = model.compare(code, cc, func, b23, st.R(a), st.R(b) if (func, b23) in ((0, 0), (0, 1), (2, 1)) else 0)
            assert v is not None
            st.c[k] = int(bool(v))
        self.add(0x4000000D | k << 26 | func << 24 | b23 << 23 | a << 19 | cc << 15 | b << 11 | code << 5, fn, f"c{k} <- cmp(r{a}, r{b}) cc{cc}")

    def tst(self, k, a, cc):
        """c_k <- condition cc of r_a alone."""
        self.cmp(k, a, 0, cc, func=1, b23=0)

    def _branch(self, word_fn, taken, label, text, slots, absolute=False):
        ins = self.add(0, None, text)
        ins.target, ins.word_fn, ins.taken, ins.absolute = label, word_fn, taken, absolute
        if slots:
            self.nop(2)
        return ins

    def call(self, label, slots=True):
        """A call: the one-word absolute jump (variant 0, type 4, flag 0), which leaves the address behind its two
        delay slots for `ret` (relative branches leave it alone)."""
        ins = self._branch(lambda a: 0x4080000B | (a & 0xFFFF) << 5, lambda st: True, label, f"jump+link {label}", slots, absolute=True)
        ins.call = True
        return ins

    def ret(self, slots=True):
        """Return to the address the last call left (the format-0x00 word; two delay slots)."""
        ins = self.add([0x00000000, 0x00000000, 0x00004000, 0x00000005, 0x00000020, 0x80000010, 0x00000000], None, "return")
        ins.ret = True
        if slots:
            self.nop(2)
        return ins

    def jmp(self, label, slots=True):
        self._branch(lambda off: BR1(0x40, off), lambda st: True, label, f"jump {label}", slots)

    def brc(self, k, label, slots=True):
        """Branch if c_k is clear. With slots=False the next two instructions are the delay slots."""
        self._branch(lambda off: BRN(k, off), lambda st: st.c[k] == 0, label, f"branch if c{k} clear -> {label}", slots)

    def brs(self, k, label, slots=True):
        """Branch if c_k is set."""
        self._branch(lambda off: BR1(0x40 + 4 * k, off), lambda st: st.c[k] == 1, label, f"branch if c{k} set -> {label}", slots)

    def stop(self):
        """The stop OSOS waits for after an output buffer: the DSP comes to rest and signals the ARM. Format 0x16 with
        bits 20 and 21 of its second word (both needed: without either the DSP does not come to rest) and the third
        word's shape 100; two NOPs in its delay slots."""
        ins = self.add([0x16, 3 << 20, 4 << 29], lambda st: None, "stop")
        ins.stop = True
        self.nop(2)

    # --- the operations of the first programs (the FLAC decoder) ----------------------------------------------------------
    # They run on the device as that decoder does; the simulator here does not carry them out (the decoder is checked
    # in a simulator of its own, on the assembled words).
    def _unsimulated(self, words, text):
        def fn(st):
            raise NotImplementedError(f"the simulator does not carry out: {text}")
        return self.add(words, fn, text)

    def xor(self, d, a, b):
        self.alu(d, a, b, 0x1D, 0, 0, 0)

    def inc(self, r):
        self.alu(r, r, 0, 0x00, 0, 1, 1)

    def dec(self, r):
        self.alu(r, r, 0, 0x00, 0, 2, 0)

    def addsar(self, d, a, b, n):
        """r_d <- (r_a + r_b) >> n, arithmetic."""
        self.alu(d, a, b, 0x03, n, 0, 0)

    def gb(self, n, dest):
        """r_dest <- the next n bits (1..16) of the bitstream reader. The two instructions behind it are its delay
        slots; a branch must not follow it closely (keep three instructions between)."""
        self._unsimulated(GB(n, dest), f"r{dest} <- the next {n} bits")

    def rtimm(self, r, k, v):
        """r_r and t_k <- #v, one word (the immediate of `timm` with a data register named too)."""
        def fn(st):
            st.r[r] = v & 0xFFFF
            st.t[k] = sx(v, 16)
        self.add(0x0200000C | k << 27 | r << 21 | (v & 0xFFFF) << 5, fn, f"r{r}, t{k} <- #{v}")

    def unit_read(self, d, n):
        """r_d <- the bitstream unit's register whose number r_n holds (ALU code 0x22: func 1, bit 23, s = 2)."""
        self.alu(d, 0, n, 0x22, 2, 1, 1)

    def unit_write(self, v, n):
        """The bitstream unit's register whose number r_n holds <- r_v (the command of unit_read without bit 23, the
        value in A and no destination)."""
        self.alu(0, v, n, 0x22, 2, 1, 0)

    def bitstream_on(self):
        """Switches the bitstream reader on, at the start of a frame: bit 2 of the bitstream unit's register 1 is
        set (read, OR, written back), and X[0x14a0] is set to 1. r12 .. r15 and p12 are used."""
        self.ldi(12, 1)
        self.unit_read(14, 12)
        self.ldi(13, 1)
        self.pimm(12, 0x14A0)
        self.xst1(13, 12)
        self.alu(15, 12, 0, 0x02, 2, 1, 0)
        self.alu(14, 14, 15, 0x1F, 0, 1, 0)
        self.unit_write(14, 12)

    def yst(self, a, rs):
        """Y[a] <- the low 16 bits of r, the two-word store."""
        self._unsimulated(YST(a, rs), f"Y[a{a}] <- r{rs}")

    def ytst(self, a, pair):
        """Test register `pair` <- Y[a]: below 0, and below the limit pointer (p16: kept at 1, so "< 1")."""
        self._unsimulated(TST(a, pair), f"t{pair} <- tests of Y[a{a}]")

    def ceval(self, k, mode, bit):
        """c_k <- test bit `bit` taken as `mode` says (14 with bit 11: below the limit; 1: not below it)."""
        self._unsimulated(CEVAL(k, mode, bit), f"c{k} <- test bit {bit}, mode {mode}")

    def loop(self, label, slots=True):
        """Back to `label` while c1 is clear (a loop counted with `cnt a, 1`): the short branch, two delay slots."""
        ins = self._branch(lambda off: BRC(1, off), lambda st: not st.c[1], label, f"loop -> {label}", slots)
        return ins

    # --- assembling and running ---------------------------------------------------------------------------------------
    def layout(self):
        at, labels, addr = [], {}, 0
        for it in self.items:
            if isinstance(it, tuple):
                labels[it[1]] = addr
            else:
                at.append(addr)
                addr += len(it.words)
        return labels, addr

    def assemble(self, base=0):
        """The words; `base` = the program word address of the first (for the absolute jumps)."""
        labels, _ = self.layout()
        out = []
        for it in self.items:
            if isinstance(it, tuple):
                continue
            if getattr(it, "target", None) is not None:
                it.words = [it.word_fn(base + labels[it.target]) if getattr(it, "absolute", False) else it.word_fn(labels[it.target] - len(out))]
            out += it.words
        return out

    def run(self, st, limit=5_000_000, trace=None):
        """Executes from the first instruction until control runs off the end; returns the state (st.cycles counted)."""
        ins = [it for it in self.items if not isinstance(it, tuple)]
        index, n = {}, 0
        for it in self.items:
            if isinstance(it, tuple):
                index[it[1]] = n
            else:
                n += 1
        pc, pending = 0, []          # pending: [instructions left before the jump, target]
        while pc < len(ins):
            it = ins[pc]
            st.cycles += 1
            if st.cycles > limit:
                raise RuntimeError("cycle limit")
            if trace:
                trace(pc, it, st)
            nxt = pc + 1
            if getattr(it, "stop", False):
                return st
            if getattr(it, "ret", False):
                assert not pending, "a return in a delay slot"
                if getattr(st, "link", None) is None:
                    raise ValueError(f"at instruction {pc}: a return with no call before it")
                pending = [2, st.link]
            elif getattr(it, "target", None) is not None:
                assert not pending, f"a branch in a delay slot: {it.text}"
                if it.taken(st):
                    pending = [2, index[it.target]]
                    if getattr(it, "call", False):
                        st.link = pc + 3
            else:
                try:
                    it.fn(st)
                except Exception as e:
                    raise type(e)(f"at instruction {pc} ({it.text}): {e}") from e
                if pending:
                    pending[0] -= 1
                    if pending[0] == 0:
                        nxt, pending = pending[1], []
            pc = nxt
        return st


OPERATIONS = sorted(n for n, f in vars(Asm).items()
                    if callable(f) and not n.startswith("_") and n not in ("add", "label", "extend", "layout", "assemble", "run"))
for _name in OPERATIONS:
    setattr(Asm, _name, _operation(_name, getattr(Asm, _name)))
