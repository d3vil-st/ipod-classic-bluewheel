# SPDX-License-Identifier: GPL-3.0-or-later
"""Passes over compiled code (the item list of an Asm), run after the compiler and before the layout:

  merge    an address register's immediate (`a_k <- #addr`) moves into the memory instruction before it: the
           dense forms set an address register after the access took its address (yl7 / sty2), so in straight-line
           code every load and store carries the address of the next one;
  fold     a one-word ALU instruction in front of a dense load moves into the load's ALU field;
  fill     the two delay slots behind a branch: an unconditional jump takes the two instructions before it, or
           copies of the first ones at its target; a conditional branch takes the first instructions of its
           fall-through path when they only write registers that are dead at any label (the scratch registers, the
           two cell address registers, the compare flag).

Instructions marked `hand` (the hand-written routines) are left alone and end every search. What an instruction
reads and writes is measured by running its effect on a recording state.
"""
import copy
import os

from ... import model
from ...asm import Asm, State


class _Reg(list):
    def __init__(self, name, n, val, log):
        super().__init__([val] * n)
        self.name, self.log = name, log

    def __getitem__(self, i):
        self.log[0].add((self.name, i))
        return super().__getitem__(i)

    def __setitem__(self, i, v):
        self.log[1].add((self.name, i))


class _Mem(dict):
    def __init__(self, name, log):
        super().__init__()
        self.name, self.log = name, log

    def __getitem__(self, k):
        self.log[0].add(self.name)
        return 7

    def get(self, k, d=None):
        return self[k]

    def __contains__(self, k):
        return True

    def __setitem__(self, k, v):
        self.log[1].add(self.name)


def effects(ins):
    """(what it reads, what it writes): sets of ("r", n) / ("a", n) / ("c", n) / ("p", n) / ("t", n) / "X" / "Y";
    None when the effect cannot be run on made-up values."""
    if hasattr(ins, "eff"):
        return ins.eff
    if getattr(ins, "ret", False):
        ins.eff = (set(), set())              # (a return reads the link, which no register holds)
        return ins.eff
    log = (set(), set())
    st = State()
    st.r, st.a, st.c = _Reg("r", 16, 5, log), _Reg("a", 16, 0x100, log), _Reg("c", 16, 1, log)
    st.p, st.t = _Reg("p", 32, 0x100, log), _Reg("t", 16, 3, log)
    st.x, st.y = _Mem("X", log), _Mem("Y", log)
    try:
        if getattr(ins, "target", None) is not None:
            ins.taken(st)
        else:
            ins.fn(st)
        ins.eff = log
    except Exception:
        ins.eff = None
    return ins.eff


def is_ins(it):
    return not isinstance(it, tuple)


def is_br(it):
    return is_ins(it) and (getattr(it, "target", None) is not None or getattr(it, "ret", False))


def plain(it):
    """An instruction a pass may move: compiled, not a branch, not the stop."""
    return is_ins(it) and not is_br(it) and not getattr(it, "hand", False) and not getattr(it, "stop", False)


def remake(ins, **changes):
    """The dense form of a memory instruction with an address or ALU field filled (a one-word load or store becomes
    the two-word form)."""
    kind, args = ins.spec
    args = dict(args)
    args.update(changes)
    B = Asm()
    if kind in ("yl1", "yl7"):
        B.yl7(args["dest"], args["a"], args.get("signed", True), args.get("set"), args.get("alu"))
    else:
        B.sty2(args["rs"], args["a"], args.get("set"))
    return B.items[0]


def free_set(ins):
    spec = getattr(ins, "spec", None)
    return spec is not None and (spec[0] in ("yl1", "sty1") or spec[0] in ("yl7", "sty2") and spec[1]["set"] is None)


# --- merge -------------------------------------------------------------------------------------------------------------
def merge(items):
    """Returns the new list and the number of address immediates merged."""
    out, n = [], 0
    last = None                               # index in `out` of a dense memory instruction with a free address field
    touched = set()                           # address registers read or written since
    for it in items:
        if not is_ins(it) or getattr(it, "hand", False) or getattr(it, "stop", False):
            last = None
            out.append(it)
            continue
        spec = getattr(it, "spec", None)
        if spec and spec[0] == "aptr" and last is not None and spec[1][0] not in touched:
            out[last] = remake(out[last], set=tuple(spec[1]))
            n += 1
            last = None
            continue
        if getattr(it, "call", False) or getattr(it, "ret", False):
            last = None                       # (the callee changes the address registers; nothing follows a return)
            out.append(it)
            continue
        eff = None if is_br(it) else effects(it)
        if not is_br(it):
            if eff is None:
                last = None
            else:
                touched |= {k for kind, k in (x for x in eff[0] | eff[1] if isinstance(x, tuple)) if kind == "a"}
        out.append(it)
        if free_set(it):
            last, touched = len(out) - 1, set()
    return out, n


# --- fold --------------------------------------------------------------------------------------------------------------
FOLDABLE = (0x00, 0x0C, 0x1D)                 # add / subtract, move / negate, the logic operations


def fold(items):
    out, n = [], 0
    for it in items:
        spec = getattr(it, "spec", None) if is_ins(it) else None
        if spec and (spec[0] == "yl1" or spec[0] == "yl7" and spec[1]["alu"] is None) and out and plain(out[-1]) and getattr(out[-1], "spec", ("", 0))[0] == "alu":
            d, a, b, code, s, func, b23 = out[-1].spec[1]
            if s == 0 and code in FOLDABLE and d and d != spec[1]["dest"]:
                out[-1] = remake(it, alu=(d, a, b, code, func, b23))
                n += 1
                continue
        out.append(it)
    return out, n


# --- immediates ----------------------------------------------------------------------------------------------------------
def immediates(items):
    """A register's immediate (`r <- #imm`) and the ALU instruction next to it become one instruction (`ialu`): the
    ALU reads the registers as they were, so the pair "ALU, then immediate" always joins, and
    "immediate, then ALU" when the ALU neither reads nor writes the immediate's register. Delay slots are left
    alone (two instructions there must stay two). The immediate may move up to NEAR instructions to reach one, over
    instructions that neither read nor write its register."""
    slot = set()
    for i, it in enumerate(items):
        if is_br(it):
            got, j = 0, i + 1
            while j < len(items) and got < 2:
                if is_ins(items[j]):
                    slot.add(id(items[j]))
                    got += 1
                j += 1
    FLAG = model.FLAG_CODES

    def kind(it, want):
        return is_ins(it) and not is_br(it) and not getattr(it, "stop", False) and id(it) not in slot and getattr(it, "spec", ("", 0))[0] == want

    def joined(ld, alu):
        r, imm = ld.spec[1]
        d, a, b, code, s, func, b23 = alu.spec[1]
        B = Asm()
        ins = B.ialu(r, imm, d, a, b, code, s, func, b23)
        for k in ("hand", ):
            if getattr(ld, k, False) or getattr(alu, k, False):
                setattr(ins, k, True)
        return ins

    def ok(alu):
        d, a, b, code, s, func, b23 = alu.spec[1]
        return d and code not in FLAG and code not in (0x20, 0x22)
    items = list(items)
    n, i = 0, 0
    while i < len(items):
        it = items[i]
        if not (kind(it, "ldi") and it.spec[1][0]):
            i += 1
            continue
        r = ("r", it.spec[1][0])
        done = False
        # an ALU instruction in front: the immediate moves up behind it, over instructions that do not touch its register
        j = i - 1
        while j >= 0 and i - j <= NEAR and is_ins(items[j]) and not is_br(items[j]) and id(items[j]) not in slot \
                and not getattr(items[j], "stop", False):
            x = items[j]
            if kind(x, "alu") and ok(x) and x.spec[1][0] != r[1]:
                items[j] = joined(it, x)
                del items[i]
                n += 1
                done = True
                break
            eff = effects(x)
            if eff is None or r in eff[0] or r in eff[1]:
                break
            j -= 1
        if done:
            continue
        # an ALU instruction behind that neither reads nor writes the register: the immediate moves down to it
        j = i + 1
        while j < len(items) and j - i <= NEAR and is_ins(items[j]) and not is_br(items[j]) and id(items[j]) not in slot \
                and not getattr(items[j], "stop", False):
            x = items[j]
            eff = effects(x)
            if eff is None or r in eff[0] or r in eff[1]:
                break
            if kind(x, "alu") and ok(x):
                items[j] = joined(it, x)
                del items[i]
                n += 1
                done = True
                break
            j += 1
        if not done:
            i += 1
    return items, n


NEAR = 5                                      # how far from an immediate its ALU instruction is looked for


# --- fill --------------------------------------------------------------------------------------------------------------
BACK = 6                                      # how far in front of a conditional branch its slots' instructions are looked for
# A return disturbs flag c1 for its delay slots (the device: an aluf on c1 in a return's slot, c1 set in front of
# the return, went the other way - round kern_units_p, 2026-12-02; c2 and c5 there are fine): an instruction that
# reads c1 goes into a return's slots only behind the one that sets it.
RET_FLAG = ("c", 1)


def ret_safe(xs):
    """The instructions `xs`, in their order, may be a return's delay slots."""
    written = set()
    for x in xs:
        e = effects(x)
        if e is None or (RET_FLAG in e[0] and RET_FLAG not in written):
            return False
        written |= e[1]
    return True


def fill(items, dead):
    """`dead`: what is dead at every label (a set as in effects)."""
    items = list(items)
    n_fill = 0
    # the positions that are delay slots already (hand code: branches without their own nops)
    def slot_ids():
        ids, i = set(), 0
        while i < len(items):
            if is_br(items[i]):
                j, got = i + 1, 0
                while j < len(items) and got < 2:
                    if is_ins(items[j]):
                        ids.add(id(items[j]))
                        got += 1
                    j += 1
            i += 1
        return ids
    slots = slot_ids()
    labels = {}
    fresh = [0]

    def label_index():
        labels.clear()
        for i, it in enumerate(items):
            if not is_ins(it) and it[0] == "label":
                labels[it[1]] = i
    i = 0
    while i < len(items):
        it = items[i]
        if not (is_br(it) and not getattr(it, "hand", False) and i + 2 < len(items) and all(is_ins(x) and x.text == "nop" and not getattr(x, "hand", False)
                                                                                                for x in items[i + 1:i + 3])):
            i += 1
            continue
        if it.text.startswith("jump") or getattr(it, "ret", False):
            # the instructions in front of the jump
            take = []
            j = i - 1
            while len(take) < 2 and j >= 0 and plain(items[j]) and id(items[j]) not in slots and items[j].text != "nop":
                take.insert(0, items[j])
                j -= 1
            while take and getattr(it, "ret", False) and not ret_safe(take):
                take.pop(0)
            if take:
                k = len(take)
                nops = items[i + 1:i + 3]
                items[i - k:i + 3] = [it] + take + nops[k:]
                i -= k
                n_fill += k
            k = len(take)
            if k < 2 and not getattr(it, "ret", False):
                # copies of the target's first instructions
                label_index()
                at = labels.get(it.target)
                copies, j = [], (at + 1 if at is not None else len(items))
                while at is not None and len(copies) < 2 - k and j < len(items):
                    x = items[j]
                    if not is_ins(x):
                        j += 1
                        continue
                    if not (is_ins(x) and not is_br(x) and not getattr(x, "stop", False)) or id(x) in slots or x.text == "nop" or x is it:
                        break
                    copies.append(copy.copy(x))
                    j += 1
                if copies:
                    fresh[0] += 1
                    name = f"{it.target}$s{fresh[0]}"
                    items.insert(j, ("label", name))
                    if j <= i:
                        i += 1
                    it.target = name
                    it.text = f"jump {name}"
                    items[i + 1 + k:i + 1 + k + len(copies)] = copies
                    n_fill += len(copies)
            slots = slot_ids()
            i += 3
            continue
        # a conditional branch: instructions from in front of it that neither feed what stays there (the compare)
        # nor depend on it - they run on both paths as before
        k0 = 0
        if "before" not in os.environ.get("SM1_OFF", ""):
            beff = effects(it)
            take, j = [], i - 1
            reads, writes = (set(beff[0]), set()) if beff is not None else (None, None)
            back = 0
            while reads is not None and len(take) < 2 and j >= 0 and back < BACK and plain(items[j]) and id(items[j]) not in slots \
                    and items[j].text != "nop":
                eff = effects(items[j])
                if eff is None:
                    break
                if not (eff[1] & reads) and not (eff[0] & writes) and not (eff[1] & writes):
                    take.insert(0, j)
                else:
                    reads |= eff[0]
                    writes |= eff[1]
                j -= 1
                back += 1
            if take:
                k0 = len(take)
                moved = [items[q] for q in take]
                nops = items[i + 1:i + 3]
                items[i + 1:i + 3] = moved + nops[k0:]
                for q in reversed(take):
                    del items[q]
                i -= k0
                n_fill += k0
                slots = slot_ids()
        if k0 == 2:
            i += 3
            continue
        # ... and the first instructions of the fall-through path
        take, j = [], i + 3
        while len(take) < 2 and j < len(items) and plain(items[j]) and items[j].text != "nop":
            eff = effects(items[j])
            if eff is None or not eff[1] <= dead:
                break
            take.append(items[j])
            j += 1
        take = take[:2 - k0]
        if take:
            k = len(take)
            items[i + 1 + k0:i + 3 + k] = take + items[i + 1 + k0:i + 3][k:]
            n_fill += k
            slots = slot_ids()
        i += 3
    return items, n_fill


# --- front: any branch's free slots from in front of it (hand-written code too) -----------------------------------------
def movable(it):
    return is_ins(it) and not is_br(it) and not getattr(it, "stop", False) and "nop" not in it.text


def front(items):
    """A branch, jump, call or return with a NOP in a delay slot takes instructions from in front of it (up to BACK
    back, in their order): ones that neither write what the instructions left in front or the branch read, nor
    read or rewrite what those write. Nothing is taken across a label, another branch or its slots. This needs no
    knowledge of what is dead, so it also serves the hand-written routines."""
    items = list(items)
    n_fill = 0
    i = 0
    while i < len(items):
        it = items[i]
        if not is_br(it) or i + 2 >= len(items) or not all(is_ins(x) for x in items[i + 1:i + 3]):
            i += 1
            continue
        free = [q for q in (i + 1, i + 2) if items[q].text == "nop"]
        if not free:
            i += 3
            continue
        if getattr(it, "target", None) is not None and not it.text.startswith(("jump", "call")):
            beff = effects(it)
            if beff is None:
                i += 3
                continue
            reads = set(beff[0])
        else:
            reads = set()                     # (a jump, a call, a return: what follows them sees the slots' work)
        writes = set()
        # the instructions in front that are not some branch's slots
        slot = set()
        for q in range(max(0, i - BACK - 3), i):
            if is_br(items[q]):
                slot |= {q + 1, q + 2}
        take, j, back = [], i - 1, 0
        while len(take) < len(free) and j >= 0 and back < BACK and movable(items[j]) and j not in slot:
            eff = effects(items[j])
            if eff is None:
                break
            if not (eff[1] & reads) and not (eff[0] & writes) and not (eff[1] & writes) \
                    and not (getattr(it, "ret", False) and RET_FLAG in eff[0]):
                take.insert(0, j)
            else:
                reads |= eff[0]
                writes |= eff[1]
            j -= 1
            back += 1
        if take:
            moved = [items[q] for q in take]
            kept = [items[q] for q in (i + 1, i + 2) if q not in free[:len(moved)]]
            # the instructions that were in the slots stay behind the moved ones (they ran after them before, too)
            items[i + 1:i + 3] = moved + kept
            for q in reversed(take):
                del items[q]
            i -= len(take)
            n_fill += len(take)
        i += 3
    return items, n_fill


def optimise(A, dead):
    off = os.environ.get("SM1_OFF", "")                     # (switches for finding a fault)
    m = f = s = 0
    if "merge" not in off:
        A.items, m = merge(A.items)
    if "fold" not in off:
        A.items, f = fold(A.items)
    k = 0
    if "imm" not in off:
        A.items, k = immediates(A.items)
    if "fill" not in off:
        A.items, s = fill(A.items, dead)
    return {"merged": m, "folded": f, "immediates": k, "filled": s}


def thread(items):
    """A jump to a place that only returns becomes the return itself (if its delay slots may be a return's); a jump
    to another jump with empty slots goes where that one goes. (Both keep the jump's own delay slots.)"""
    n = 0
    for _ in range(4):
        first = {}                            # label -> index of the first instruction behind it
        for i, it in enumerate(items):
            if not is_ins(it) and it[0] == "label":
                j = i + 1
                while j < len(items) and not is_ins(items[j]):
                    j += 1
                first[it[1]] = j
        changed = 0
        for i, it in enumerate(items):
            if not (is_ins(it) and getattr(it, "target", None) is not None and it.text.startswith("jump ") and not getattr(it, "call", False)):
                continue
            j = first.get(it.target)
            if j is None or j + 2 >= len(items):
                continue
            t = items[j]
            if not all(is_ins(x) and x.text == "nop" for x in items[j + 1:j + 3]):
                continue
            slots = [x for x in items[i + 1:i + 3] if is_ins(x)]
            if getattr(t, "ret", False) and ret_safe(slots):
                r = copy.copy(t)
                for k in ("hand", ):
                    if hasattr(it, k):
                        setattr(r, k, getattr(it, k))
                items[i] = r
                changed += 1
            elif getattr(t, "target", None) is not None and t.text.startswith("jump ") and not getattr(t, "call", False) and t is not it \
                    and t.target != it.target:
                it.target = t.target
                it.text = f"jump {t.target}"
                changed += 1
        n += changed
        if not changed:
            break
    return items, n


def optimise_all(A):
    """After the whole program is put together (compiled code and hand-written routines)."""
    off = os.environ.get("SM1_OFF", "")
    n = 0
    if "imm" not in off:
        A.items, n = immediates(list(A.items))
    if "thread" not in off:
        A.items, n = thread(list(A.items))
    if "front" not in off:
        A.items, m = front(A.items)
        n += m
    return n
