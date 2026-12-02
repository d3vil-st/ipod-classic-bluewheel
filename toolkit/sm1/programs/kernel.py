# SPDX-License-Identifier: GPL-3.0-or-later
"""A small intermediate form for straight-line signal kernels and its emitter: the kernel's operations become
instructions of the assembler, with a register allocator. Values are named; each is written once.

Operations (X memory, 24-bit; pointers are pointer-bank numbers and post-increment):
    ("ld", v, ptr)                      v <- X[ptr++]
    ("st", v, ptr)                      X[ptr++] <- v                      (ptr even)
    ("add", d, a, b) / ("sub", d, a, b) 24-bit wrap
    ("half", d, a)                      d <- a >> 1 (arithmetic)
    ("rot_r", d, xr, xi, c, s)          d <- round(xr * c - xi * s)        (48-bit sum of the two fractional products)
    ("rot_i", d, xr, xi, c, s)          d <- round(xr * s + xi * c)
    ("lin", d, a, ca, b, cb, sign)      d <- round(a * ca + sign * b * cb)
    ("pset", ptr, base)                 pointer ptr <- pointer base        (ptr even)
    ("padd", ptr, F)                    pointer ptr <- ptr + test register F
    ("std", v, ptr)                     X[ptr--] <- v                      (ptr even)
    ("imm", d, value)                   d <- a 16-bit constant
    ("dot", d, base, zero, pairs)       d <- round(base + sum of a * c over pairs), the 48-bit accumulator saturating;
                                        base None: no base (zero unused), else `zero` names a value that is 0
    ("alu", d, a, code, s, func, b23)   d <- the one-word ALU on a alone (a shift)
    ("sty", v, areg)                    Y[a++] <- the low 16 bits of v
    ("ldy", v, areg)                    v <- Y[a++] << 8 (a signed 16-bit table value as a 24-bit fraction)
    ("ldyd", v, areg)                   the same with a--
    ("aimm", areg, addr)                address register a <- a constant

lower() takes `pre` (values live on entry: name -> register), `fix` (values that must be defined into a given
register: the loop-carried ones) and `keep` (values alive at the end).
"""

POOL = [1, 2, 3, 4, 5, 7, 8, 10, 11, 12, 13, 14, 15]      # r6 = the product's low word, r9 = its high word
DUMMY_PTR = 3                                              # a pointer for the bundle's load when nothing is loaded


def uses(op):
    k = op[0]
    if k in ("ld", "ldy", "ldyd", "pset", "padd", "imm", "aimm"):
        return []
    if k in ("st", "std", "sty"):
        return [op[1]]
    if k == "dot":
        return ([op[2], op[3]] if op[2] is not None else []) + [v for pair in op[4] for v in pair]
    if k == "alu":
        return [op[2]]
    if k in ("add", "sub"):
        return list(op[2:4])
    if k == "half":
        return [op[2]]
    if k in ("rot_r", "rot_i"):
        return list(op[2:6])
    if k == "lin":
        return [op[2], op[3], op[4], op[5]]
    raise ValueError(k)


def defines(op):
    return None if op[0] in ("st", "std", "sty", "pset", "padd", "aimm") else op[1]


MULS = {"rot_r": 6, "rot_i": 6, "lin": 7}     # the two-instruction products and their plain lengths


def fuse_loads(ops):
    """X loads moved into the bundles of the two-instruction products (a bundle multiplies, loads and steps the
    load's pointer at once), which otherwise load nothing: a product takes the nearest load before it
    whose value nothing has used yet, else the next load after it. A load moves only past operations that neither
    store nor touch its pointer. The fused form is the product's tuple with (value, pointer) appended."""
    ops, out = [tuple(o) for o in ops], []
    blocks = lambda o, ptr: o[0] in ("st", "std") or (o[0] in ("pset", "padd") and o[1] == ptr) or \
        (o[0] == "ld" and o[2] == ptr) or (o[0] in MULS and len(o) > MULS[o[0]] and o[-1][1] == ptr)
    i = 0
    while i < len(ops):
        op = ops[i]
        i += 1
        if op[0] not in MULS or len(op) != MULS[op[0]]:
            out.append(op)
            continue
        found = None
        for j in range(len(out) - 1, -1, -1):
            o = out[j]
            if o[0] in ("st", "std"):
                break
            if o[0] == "ld" and o[1] not in uses(op) and not any(o[1] in uses(q) or blocks(q, o[2]) for q in out[j + 1:]):
                found = out.pop(j)
                break
        if found is None:
            for j in range(i, len(ops)):
                o = ops[j]
                if o[0] == "ld":
                    if not any(blocks(q, o[2]) for q in ops[i:j]):
                        found = ops.pop(j)
                    break
                if o[0] in ("st", "std"):
                    break
        out.append(op + ((found[1], found[2]),) if found else op)
    return out


def lower(A, ops, keep=(), pre=None, fix=None):
    """Appends the ops to the assembler A (asm.Asm): instructions with their effects. Returns (peak registers,
    register map, number of instructions). `keep`: values that must stay in a register to the end; `pre`: values live
    on entry (name -> register); `fix`: values that must be defined into a given register (the loop-carried ones).
    Registers are taken from POOL and freed after a value's last use."""
    ops = fuse_loads(ops)
    last = {}
    for n, op in enumerate(ops):
        for v in uses(op):
            last[v] = n
    pre, fix = dict(pre or {}), dict(fix or {})
    for v in list(keep) + list(fix):
        last[v] = len(ops)
    reserved = set(fix.values())                      # registers of the loop-carried values: never handed to others
    ready = reserved - set(pre.values())              # the reserved registers whose holder is dead
    free, reg, peak = [r for r in POOL if r not in pre.values() and r not in reserved], dict(pre), 0
    for v, r in pre.items():
        if v not in last:
            raise ValueError(f"{v} is live on entry but never used")
        if r not in reserved:
            last[v] = len(ops)                        # a constant of the loop: it stays
    start = len(A.items)

    def release(r):
        if r in reserved:
            ready.add(r)
        else:
            free.insert(0, r)                         # its register can take this op's result

    for n, op in enumerate(ops):
        k = op[0]
        src = [reg[v] for v in uses(op)]
        ride = (DUMMY_PTR, 0, None)                   # the bundle's load slot: (pointer, register, step)
        if k in MULS and len(op) == MULS[k] + 1:
            # a load riding in the multiply's bundle: its register is taken before the sources are released, as the
            # second instruction still reads them
            lv, lp = op[-1]
            if not free:
                raise ValueError(f"out of registers at op {n} {op}")
            reg[lv] = free.pop(0)
            if lv not in last:
                release(reg[lv])
            ride = (lp, reg[lv], (lp, lp))
        for v in dict.fromkeys(uses(op)):          # in order: the allocation is the same on every run
            if last[v] == n:
                release(reg[v])
        d = defines(op)
        if d is not None:
            if d in reg:
                raise ValueError(f"{d} written twice")
            if d in fix:
                if fix[d] not in ready:
                    raise ValueError(f"the register of {d} is still in use at op {n}")
                ready.discard(fix[d])
                reg[d] = fix[d]
            else:
                if not free:
                    raise ValueError(f"out of registers at op {n} {op}")
                reg[d] = free.pop(0)
            if d not in last:
                release(reg[d])                       # never used: the register is free again at once
        peak = max(peak, len(POOL) - len(free) - len(ready))
        if k == "pset":
            assert op[1] % 2 == 0
            A.pstep(op[1], op[2], 5)
        elif k == "padd":
            A.pstep(op[1], op[1], 2, op[2])
        elif k == "aimm":
            A.aptr(op[1], op[2])
        elif k == "std":
            A.stx(src[0], op[2], step=1)
        elif k == "imm":
            A.ldi(reg[d], op[2])
        elif k == "alu":
            A.alu(reg[d], src[0], 0, op[3], op[4], op[5], op[6])
        elif k == "sty":
            A.sty(src[0], op[2])
        elif k == "ldy":
            A.by(reg[d], op[2])
        elif k == "ldyd":
            A.by(reg[d], op[2], astep=4)
        elif k == "dot":
            base, pairs = op[2], [(reg[a], reg[c]) for a, c in op[4]]
            for i, (ra, rc) in enumerate(pairs):
                final = i == len(pairs) - 1
                if i == 0 and base is None:
                    if final:
                        A.mac(reg[d], rc, ra, 0x14)
                    else:
                        A.bx(DUMMY_PTR, 0, mul=(9, ra, rc))
                else:
                    hi, lo = (reg[base], reg[op[3]]) if i == 0 else (9, 6)
                    if final:
                        A.mac(reg[d], rc, ra, 0x1D, acchi=hi, acclo=lo)
                    else:
                        A.mac(9, rc, ra, 0x0D, acchi=hi, acclo=lo, lo=6)
        elif k == "ld":
            A.ldx(reg[d], op[2])
        elif k == "st":
            A.stx(src[0], op[2])
        elif k == "add":
            A.add_(reg[d], src[0], src[1])
        elif k == "sub":
            A.sub(reg[d], src[0], src[1])
        elif k == "half":
            A.sar(reg[d], src[0], 1)
        elif k == "rot_r":
            xr, xi, c, s = src
            A.bx(ride[0], ride[1], mul=(9, xr, c), step=ride[2])
            A.mac(reg[d], s, xi, 0x1F, acchi=9, acclo=6)
        elif k == "rot_i":
            xr, xi, c, s = src
            A.bx(ride[0], ride[1], mul=(9, xr, s), step=ride[2])
            A.mac(reg[d], c, xi, 0x1D, acchi=9, acclo=6)
        elif k == "lin":
            a, ca, b, cb = src
            A.bx(ride[0], ride[1], mul=(9, a, ca), step=ride[2])
            A.mac(reg[d], cb, b, 0x1D if op[6] > 0 else 0x1F, acchi=9, acclo=6)
        else:
            raise ValueError(k)
    return peak, reg, len(A.items) - start


def kloop(A, name, ops, counter=1, flag=4, **kw):
    """The ops as a counted loop in the assembler A: the last two instructions sit in the branch's delay slots."""
    A.label(name)
    lower(A, ops, **kw)
    tail = [A.items.pop(), A.items.pop()][::-1]
    assert not any(isinstance(t, tuple) for t in tail)
    A.cnt(counter, flag)
    A.brc(flag, name, slots=False)
    A.items += tail
