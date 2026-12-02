# SPDX-License-Identifier: GPL-3.0-or-later
"""A compiler from a restricted Python to DSP code, so that the Opus parser is written once: its source (parser.py)
runs as it is - the model, checked against libopus - and compiles to the program, checked against the model.

The language: a module's functions over integers.
  - storage per variable: a Y word of 16 bits, signed or not, or an X word of 24 bits (`kinds`: qualified name ->
    "s16" / "u16" / "w24"; from the model's measured ranges);
  - functions whose body is one `return <expression>` are expanded in place (no call);
  - calls inside expressions are taken out into hidden variables first (an AST pass, so every function's set of
    variables is known before code is made);
  - recursion: a call into the caller's own strongly connected part of the call graph saves the caller's variables
    on a stack in Y (address register a4; a 24-bit one as two words) and restores them afterwards;
  - runtime routines: "expr" (code made in place from the arguments' AST), "stmt" (likewise, as a statement), "sub"
    (hand-written code, one copy, arguments in r1.., results in r1, r2, returned to by a site number like compiled
    functions);
  - the data image: initial values of globals and arrays ({Y address: value}, {X address: value}).
"""
import ast
import collections
import copy
import inspect
import os

from . import optimise as optimiser

TEMPS = [1, 2, 3, 4, 5, 9]                    # (r6 is lost by every load bundle; r7, r8, r10 - r15 belong to the decoder)
CC = {ast.Lt: (1, 2), ast.LtE: (3, 0), ast.Gt: (0, 3), ast.GtE: (2, 1), ast.Eq: (4, 5), ast.NotEq: (5, 4)}   # (true, false)
P_LD, P_ST = 3, 2                             # pointers for X cells
A_LD, A_ST, A_SP = 1, 2, 4                    # address registers: Y loads, Y stores, the recursion stack
FLAG = 1
SITE_REG = 9                                  # the return chain's register (r1, r2 carry results)
VREGS = [7, 8, 14, 15]                        # registers for variables (a routine that uses one names it: sub_touch)
CALLEE_REGS = [14, 15]                        # those a variable may keep over a call (the callee saves what it changes)


class CompileError(Exception):
    pass


class Arr(list):
    """An array of the source: a list that checks what is stored against its element type (16 bits)."""

    def __init__(self, n, signed=False, init=None, rom=False, bits=16):
        super().__init__(init if init is not None else [0] * n)
        assert len(self) == n
        self.signed, self.rom, self.addr, self.bits = signed or bits == 24, rom, None, bits
        self.reverse = False                  # stored last element first (a DSP loop walks it downwards)

    def at(self, i):
        """The memory address of element i."""
        return self.addr + (len(self) - 1 - i if self.reverse else i)

    def __setitem__(self, i, v):
        assert not self.rom, "a table is written"
        assert isinstance(i, int) and 0 <= i < len(self), ("index", i, len(self))
        b = self.bits
        lo, hi = (-(1 << (b - 1)), (1 << (b - 1)) - 1) if self.signed else (0, (1 << b) - 1)
        assert lo <= v <= hi, ("element out of range", v)
        super().__setitem__(i, v)

    def __getitem__(self, i):
        assert isinstance(i, int) and 0 <= i < len(self), ("index", i, len(self))
        return super().__getitem__(i)


class Runtime:
    """kind "expr" / "stmt": gen(compiler, [arg AST nodes]) -> register (expr) or None. kind "cond": gen(compiler,
    [arg AST nodes], sense) leaves the condition (or its opposite when sense is False) in the compare flag. kind
    "sub": asm (an Asm ending where the routine returns), nres results; keeps: it restores every variable register
    it changes (its callers' variables may stay in them)."""

    def __init__(self, kind, gen=None, asm=None, nres=1):
        self.kind, self.gen, self.asm, self.nres, self.keeps = kind, gen, asm, nres, False


class Lifter(ast.NodeTransformer):
    """Calls of compiled functions and subs inside expressions become assignments to hidden variables in front of
    the statement. A while test with such a call becomes `while 1: if not test: break`."""

    def __init__(self, comp):
        self.comp, self.n = comp, 0

    def callish(self, node):
        return isinstance(node, ast.Call) and isinstance(node.func, ast.Name) and self.comp.is_call_name(node.func.id)

    def lift_expr(self, expr, out, top_ok):
        """Returns the expression with inner calls replaced; the assignments go to `out`."""
        comp = self

        class Inner(ast.NodeTransformer):
            def visit_Call(self, node):
                self.generic_visit(node)
                if comp.callish(node):
                    comp.n += 1
                    name = f"$c{comp.n}"
                    comp.comp.lifted[f"{comp.fn}.{name}"] = node.func.id
                    out.append(ast.Assign(targets=[ast.Name(id=name, ctx=ast.Store())], value=node, lineno=getattr(node, "lineno", 0)))
                    return ast.Name(id=name, ctx=ast.Load())
                return node

            def visit_BoolOp(self, node):
                # a call in a later part of `and` / `or` would run when it should not: not allowed
                for v in node.values[1:]:
                    if any(comp.callish(n) for n in ast.walk(v)):
                        raise CompileError(f"a call inside the later part of a short-circuit condition (line {node.lineno})")
                self.generic_visit(node)
                return node

            def visit_IfExp(self, node):
                for v in (node.body, node.orelse):
                    if any(comp.callish(n) for n in ast.walk(v)):
                        raise CompileError(f"a call inside a conditional expression's arm (line {node.lineno})")
                self.generic_visit(node)
                return node

        if top_ok and self.callish(expr):
            expr.args = [Inner().visit(a) for a in expr.args]
            return expr
        return Inner().visit(expr)

    def body(self, stmts):
        out = []
        for s in stmts:
            out += self.stmt(s)
        return out

    def stmt(self, s):
        pre = []
        if isinstance(s, ast.Assign):
            s.value = self.lift_expr(s.value, pre, True)
        elif isinstance(s, ast.AugAssign):
            s.value = self.lift_expr(s.value, pre, False)
        elif isinstance(s, ast.Expr):
            s.value = self.lift_expr(s.value, pre, True)
        elif isinstance(s, ast.Return) and s.value is not None:
            s.value = self.lift_expr(s.value, pre, True)
        elif isinstance(s, ast.If):
            s.test = self.lift_expr(s.test, pre, False)
            s.body, s.orelse = self.body(s.body), self.body(s.orelse)
        elif isinstance(s, ast.For):
            s.iter = self.lift_expr(s.iter, pre, False)
            s.body = self.body(s.body)
        elif isinstance(s, ast.While):
            if any(self.callish(n) for n in ast.walk(s.test)):
                test = s.test
                s = ast.While(test=ast.Constant(1), body=[ast.If(test=ast.UnaryOp(op=ast.Not(), operand=test), body=[ast.Break()], orelse=[])] + s.body,
                              orelse=[], lineno=s.lineno)
                ast.fix_missing_locations(s)
            s.body = self.body(s.body)
        return pre + [s]


class Compiler:
    def __init__(self, A, module, y_cells, x_cells, kinds=None, runtime=None, y_arrays=None, stack=None, regs=None,
                 inline_calls=()):
        # regs: (scratch registers, variable registers, the return chain's register, the variable registers a callee
        # keeps); the module's by default
        self.TEMPS, self.VREGS, self.SITE_REG, self.CALLEE_REGS = regs or (TEMPS, VREGS, SITE_REG, CALLEE_REGS)
        self.A, self.mod = A, module
        self.y_next, self.x_next = y_cells, x_cells
        self.y_base, self.x_base = y_cells, x_cells
        self.kinds = dict(kinds or {})
        self.rt = dict(runtime or {})
        self.cells, self.ycells, self.xcells = {}, {}, {}
        self.n_label = 0
        tree = ast.parse(inspect.getsource(module))
        self.consts = {k: v for k, v in vars(module).items() if k.isupper() and isinstance(v, int) and not isinstance(v, bool)}
        self.arrays = {k: v for k, v in vars(module).items() if isinstance(v, Arr)}
        self.globals_init = {k: v for k, v in vars(module).items() if not k.isupper() and not k.startswith("_") and isinstance(v, int)
                             and not isinstance(v, bool) and not inspect.ismodule(v)}
        funcs = {n.name: n for n in tree.body if isinstance(n, ast.FunctionDef)}
        # runtime names imported by the module (from rt import ...) are runtime calls; functions defined in the module
        # override them
        self.inline = {}
        for name, fn in funcs.items():
            body = [s for s in fn.body if not (isinstance(s, ast.Expr) and isinstance(s.value, ast.Constant))]
            if len(body) == 1 and isinstance(body[0], ast.Return) and body[0].value is not None and name not in self.rt:
                self.inline[name] = ([a.arg for a in fn.args.args], body[0].value)
        # a runtime routine wins over the module's own definition of the name (that is the model of the routine)
        self.funcs = {k: v for k, v in funcs.items() if k not in self.inline and k not in self.rt}
        # arrays: addresses
        at = y_arrays
        for name in sorted(self.arrays):
            arr = self.arrays[name]
            if arr.addr is None:
                arr.addr = at
                at += len(arr)
        self.y_arrays_end = at
        self.stack_base = stack
        self.sites, self.line = {}, 0
        self.optimise = "SM1_NOOPT" not in os.environ         # (switches for finding a fault)
        self.use_link = "SM1_NOLINK" not in os.environ
        self._leaf = {}
        self.use_regs = "SM1_NOREG" not in os.environ
        self.regmap, self.save, self._touch = {}, {}, {}
        self.save_cost = 4                    # words: a register saved and restored
        # routines that leave a value in registers for another routine: (the setters, the users, the registers)
        self.carry_set, self.carry_use, self.carry_regs = set(), set(), set()
        self.xcell_funcs = set()              # functions whose variables live in X (the seldom-run ones: Y is short)
        # the register cache: register -> the variable whose value it holds (valid until the register is handed out
        # again, a label, or a call)
        self.content = {}
        orig_label = A.label

        def label(name):
            self.content.clear()
            orig_label(name)
        A.label = label
        # the passes over the functions: expand the inline functions, lift calls, find variables
        lifter = Lifter(self)
        self.lifted = {}
        for name, fn in self.funcs.items():
            lifter.fn = name
            fn.body = [self.expand(s) for s in lifter.body(fn.body)]
            ast.fix_missing_locations(fn)
        self.inline_single(inline_calls)
        self.calls = {name: sorted({n.func.id for n in ast.walk(fn) if isinstance(n, ast.Call) and isinstance(n.func, ast.Name)
                                    and n.func.id in self.funcs}) for name, fn in self.funcs.items()}
        self.scc = self.components()
        self.locals = {}
        for name, fn in self.funcs.items():
            g = set()
            for n in ast.walk(fn):
                if isinstance(n, ast.Global):
                    g.update(n.names)
            names = {a.arg for a in fn.args.args}
            for n in ast.walk(fn):
                if isinstance(n, ast.Name) and isinstance(n.ctx, ast.Store) and n.id not in g:
                    names.add(n.id)
                if isinstance(n, ast.For):
                    names.add(f"$for{n.lineno}")
            self.locals[name] = (sorted(names), g)

    # --- passes ---------------------------------------------------------------------------------------------------
    def inline_single(self, which):
        """The functions of `which` that are called from one place and do not recurse, put in place of their call
        (after the lifting: a call of a compiled function is a statement of its own). The callee's variables become
        the caller's, named `callee__name`; its parameters are assigned from the arguments; a return that is not its
        last statement leaves a `while 1` around the body by `break`."""
        while True:
            count = collections.Counter(n.func.id for fn in self.funcs.values() for n in ast.walk(fn)
                                        if isinstance(n, ast.Call) and isinstance(n.func, ast.Name) and n.func.id in self.funcs)
            site = {}
            for f, fn in self.funcs.items():
                for st in ast.walk(fn):
                    if isinstance(st, (ast.Assign, ast.Expr, ast.Return)) and isinstance(getattr(st, "value", None), ast.Call) \
                            and isinstance(st.value.func, ast.Name) and st.value.func.id in self.funcs:
                        site.setdefault(st.value.func.id, []).append((f, st))
            todo = []
            for g in which:
                if g not in self.funcs or count[g] != 1 or len(site.get(g, ())) != 1:
                    continue
                f, st = site[g][0]
                callees = {n.func.id for n in ast.walk(self.funcs[g]) if isinstance(n, ast.Call) and isinstance(n.func, ast.Name)}
                if f == g or g in callees or f in callees:
                    continue
                todo.append((g, f, st))
            if not todo:
                return
            g, f, st = todo[0]
            self.inline_at(g, f, st)
            del self.funcs[g]

    def inline_at(self, g, f, st):
        gfn, ffn = self.funcs[g], self.funcs[f]
        params = [a.arg for a in gfn.args.args]
        gglob = {x for n in ast.walk(gfn) if isinstance(n, ast.Global) for x in n.names}
        fglob = {x for n in ast.walk(ffn) if isinstance(n, ast.Global) for x in n.names}
        flocal = {a.arg for a in ffn.args.args} | {n.id for n in ast.walk(ffn) if isinstance(n, ast.Name) and isinstance(n.ctx, ast.Store)}
        if (gglob - fglob) & flocal:
            raise CompileError(f"inlining {g} into {f}: a global of {g} is a variable of {f}")
        locs = (set(params) | {n.id for n in ast.walk(gfn) if isinstance(n, ast.Name) and isinstance(n.ctx, ast.Store)}) - gglob
        ren = {v: v if v.startswith("$") else f"{g}__{v}" for v in locs}
        body = [x for x in copy.deepcopy(gfn.body)
                if not (isinstance(x, ast.Expr) and isinstance(x.value, ast.Constant)) and not isinstance(x, ast.Global)]

        class Ren(ast.NodeTransformer):
            def visit_Name(self, n):
                if n.id in ren:
                    n.id = ren[n.id]
                return n
        body = [Ren().visit(x) for x in body]
        for v in locs:
            if f"{g}.{v}" in self.kinds:
                self.kinds[f"{f}.{ren[v]}"] = self.kinds[f"{g}.{v}"]
            if f"{g}.{v}" in self.lifted:
                self.lifted[f"{f}.{ren[v]}"] = self.lifted[f"{g}.{v}"]
        for n in ast.walk(gfn):
            if isinstance(n, ast.For) and f"{g}.$for{n.lineno}" in self.kinds:
                self.kinds[f"{f}.$for{n.lineno}"] = self.kinds[f"{g}.$for{n.lineno}"]
        tail = isinstance(st, ast.Return)
        target = st.targets[0] if isinstance(st, ast.Assign) else None
        n_ret = sum(isinstance(n, ast.Return) for n in ast.walk(ast.Module(body=body, type_ignores=[])))
        last_ret = bool(body) and isinstance(body[-1], ast.Return)
        loop = not tail and (n_ret > 1 or (n_ret == 1 and not last_ret))
        if tail and not last_ret:
            raise CompileError(f"inlining {g} into {f}: a tail call of a function that may fall off its end")
        rkind = self.kinds.get(f"{g}.$ret")

        def ret(r):
            if tail:
                return [r]
            out = []
            if r.value is not None and target is not None:
                if isinstance(target, ast.Tuple):
                    for i, e in enumerate(r.value.elts):
                        t = f"{g}__$r{i}"
                        if rkind:
                            self.kinds[f"{f}.{t}"] = rkind
                        out.append(ast.Assign(targets=[ast.Name(id=t, ctx=ast.Store())], value=e, lineno=r.lineno))
                    for i, tn in enumerate(target.elts):
                        out.append(ast.Assign(targets=[copy.deepcopy(tn)], value=ast.Name(id=f"{g}__$r{i}", ctx=ast.Load()), lineno=r.lineno))
                else:
                    out.append(ast.Assign(targets=[copy.deepcopy(target)], value=r.value, lineno=r.lineno))
            if loop:
                out.append(ast.Break(lineno=r.lineno))
            return out

        def stmts(lst):
            out = []
            for x in lst:
                if isinstance(x, ast.Return):
                    out += ret(x)
                    continue
                if isinstance(x, ast.If):
                    x.body, x.orelse = stmts(x.body), stmts(x.orelse)
                out.append(x)
            return out
        body = stmts(body)
        # a parameter the body never assigns, given a constant or a variable of the caller's own (which nothing in
        # the body can change: the callee's variables are renamed, and the return's target is assigned last), is
        # that argument itself - no copy (SM1_NOSAME: copies all the same, for finding a fault)
        stored = {n.id for x in body for n in ast.walk(x) if isinstance(n, ast.Name) and isinstance(n.ctx, ast.Store)}
        same = {}
        for p, a in zip(params, st.value.args):
            if "SM1_NOSAME" not in os.environ and ren[p] not in stored and \
                    (isinstance(a, ast.Constant) or (isinstance(a, ast.Name) and a.id in flocal - fglob)):
                same[ren[p]] = a

        class Same(ast.NodeTransformer):
            def visit_Name(self, n):
                return copy.deepcopy(same[n.id]) if n.id in same else n
        body = [Same().visit(x) for x in body]
        new = [ast.Assign(targets=[ast.Name(id=ren[p], ctx=ast.Store())], value=a, lineno=st.lineno) for p, a in zip(params, st.value.args)
               if ren[p] not in same]
        if gglob - fglob:
            ffn.body.insert(0, ast.Global(names=sorted(gglob - fglob)))
        if loop:
            if not body or not isinstance(body[-1], (ast.Break, ast.Return)):
                body.append(ast.Break())
            new.append(ast.While(test=ast.Constant(1), body=body, orelse=[], lineno=st.lineno))
        else:
            new += body

        class Splice(ast.NodeTransformer):
            def generic_visit(self, node):
                for field in ("body", "orelse"):
                    lst = getattr(node, field, None)
                    if isinstance(lst, list):
                        out = []
                        for x in lst:
                            out += new if x is st else [x]
                        setattr(node, field, out)
                return super().generic_visit(node)
        Splice().visit(ffn)
        ast.fix_missing_locations(ffn)

    def is_call_name(self, name):
        return name in self.funcs or (name in self.rt and self.rt[name].kind in ("sub", "stmt", "inline"))

    def expand(self, node):
        """The inline functions' expressions put in place of their calls (repeatedly: they may call each other)."""
        comp = self

        class Sub(ast.NodeTransformer):
            def visit_Call(self, n):
                self.generic_visit(n)
                if isinstance(n.func, ast.Name) and n.func.id in comp.inline:
                    params, expr = comp.inline[n.func.id]
                    for a in n.args:
                        if any(isinstance(x, ast.Call) and isinstance(x.func, ast.Name) and comp.is_call_name(x.func.id) for x in ast.walk(a)):
                            raise CompileError(f"a call in the arguments of the inline {n.func.id} (line {n.lineno})")
                    m = dict(zip(params, n.args))

                    class Put(ast.NodeTransformer):
                        def visit_Name(self, x):
                            return copy.deepcopy(m[x.id]) if x.id in m else x
                    return self.visit(Put().visit(copy.deepcopy(expr)))
                return n
        return ast.fix_missing_locations(Sub().visit(node))

    def components(self):
        """name -> the set of functions in its strongly connected part of the call graph (with itself if it recurses)."""
        index, low, stack, on, out, n = {}, {}, [], set(), {}, [0]

        def visit(v):
            index[v] = low[v] = n[0]
            n[0] += 1
            stack.append(v)
            on.add(v)
            for w in self.calls[v]:
                if w not in index:
                    visit(w)
                    low[v] = min(low[v], low[w])
                elif w in on:
                    low[v] = min(low[v], index[w])
            if low[v] == index[v]:
                comp = set()
                while True:
                    w = stack.pop()
                    on.discard(w)
                    comp.add(w)
                    if w == v:
                        break
                for w in comp:
                    out[w] = comp if (len(comp) > 1 or w in self.calls[w]) else set()
        for v in self.funcs:
            if v not in index:
                visit(v)
        return out

    # --- cells ----------------------------------------------------------------------------------------------------
    def kind_of(self, qual):
        if qual in self.kinds:
            return self.kinds[qual]
        name = qual.rsplit(".", 1)[-1]
        if name.startswith("$c") and qual in self.lifted:
            return self.kinds.get(self.lifted[qual] + ".$ret", "s16")
        if name.startswith("$sv"):
            return "w24"
        return "s16"

    def cell(self, qual):
        """(memory, address, kind) of a variable."""
        if qual not in self.cells:
            k = self.kind_of(qual)
            if k == "w24" or qual.split(".")[0] in self.xcell_funcs and "." in qual:
                self.cells[qual] = ("X", self.x_next, k)
                self.x_next += 1
            else:
                self.cells[qual] = ("Y", self.y_next, k)
                self.y_next += 1
        return self.cells[qual]

    def qual(self, name):
        f = self.cur
        if f is None or name in self.locals[f][1] or name not in self.locals[f][0]:
            return name
        return f"{f}.{name}"

    def label(self, hint="L"):
        self.n_label += 1
        return f"{hint}_{self.n_label}"

    def take(self, want=None):
        if not self.free:
            raise CompileError(f"expression too deep for the scratch registers (line {self.line}, {self.cur})")
        if want is not None and want in self.free:
            r = want
        else:
            plain = [x for x in self.free if x not in self.content]
            r = plain[0] if plain else self.free[0]
        self.free.remove(r)
        self.content.pop(r, None)
        return r

    def give(self, r):
        if r in self.TEMPS and r not in self.free:
            self.free.insert(0, r)

    def load(self, qual, r):
        mem, addr, k = self.cell(qual)
        A = self.A
        if mem == "X":
            A.ppt(P_LD, addr)
            A.xl1(r, P_LD)
        else:
            A.aptr(A_LD, addr)
            self.yload(r, A_LD, k != "u16")

    def yload(self, r, areg, signed):
        if signed:
            self.A.yl1(r, areg)
        else:
            self.A.yl7(r, areg, signed=False)

    def store_reg(self, qual, r):
        """A variable takes r's value: its register or its cell."""
        R = self.regmap.get(qual)
        if R is not None:
            if R != r:
                self.A.mov(R, r)
            return
        self.store_cell(qual, r)

    def store_cell(self, qual, r):
        mem, addr, k = self.cell(qual)
        A = self.A
        for x in [x for x, q in self.content.items() if q == qual]:
            del self.content[x]
        if r in self.TEMPS:
            self.content[r] = qual
        if mem == "X":
            A.ppt(P_ST, addr)
            A.xst1(r, P_ST)
        else:
            A.aptr(A_ST, addr)
            A.sty1(r, A_ST)

    def dst(self, want, *srcs):
        """The register an operation writes: the one asked for, an operand's scratch register, or a new one."""
        if want is not None:
            return want
        for r in srcs:
            if r in self.TEMPS:
                return r
        return self.take()

    def fin(self, d, *srcs):
        for r in srcs:
            if r != d:
                self.give(r)
        return d

    def temps(self):
        return self.TEMPS

    def expr_t(self, node):
        """An expression in a scratch register the caller may change."""
        r = self.expr(node)
        if r not in self.TEMPS:
            t = self.take()
            self.A.mov(t, r)
            r = t
        return r

    def const(self, v, r):
        A = self.A
        if 0 <= v <= 0xFFFF:
            A.ldi(r, v)
        elif -0xFFFF <= v < 0:
            A.ldi(r, -v)
            A.neg(r, r)
        else:
            assert -(1 << 23) <= v < (1 << 24), v
            v &= 0xFFFFFF
            A.ldi(r, v >> 8)
            A.shl(r, r, 8)
            if v & 0xFF:
                t = self.take()
                A.ldi(t, v & 0xFF)
                A.or_(r, r, t)
                self.give(t)

    def value(self, node):
        if isinstance(node, ast.Constant) and isinstance(node.value, int):
            return int(node.value)
        if isinstance(node, ast.Name) and node.id in self.consts:
            return self.consts[node.id]
        if isinstance(node, ast.UnaryOp) and isinstance(node.op, ast.USub):
            v = self.value(node.operand)
            return None if v is None else -v
        if isinstance(node, ast.Call) and isinstance(node.func, ast.Name) and node.func.id == "s16" and "s16" in self.rt:
            v = self.value(node.args[0])
            return None if v is None else ((v + 0x8000) & 0xFFFF) - 0x8000
        if isinstance(node, ast.BinOp):
            a, b = self.value(node.left), self.value(node.right)
            if a is None or b is None:
                return None
            ops = {ast.Add: lambda: a + b, ast.Sub: lambda: a - b, ast.Mult: lambda: a * b, ast.LShift: lambda: a << b,
                   ast.RShift: lambda: a >> b, ast.BitAnd: lambda: a & b, ast.BitOr: lambda: a | b, ast.BitXor: lambda: a ^ b}
            return ops[type(node.op)]() if type(node.op) in ops else None
        return None

    def array_of(self, node):
        if not (isinstance(node, ast.Name) and node.id in self.arrays):
            raise CompileError(f"not an array (line {self.line})")
        return self.arrays[node.id]

    def x_element(self, arr, index, preg):
        """Sets pointer `preg` to the address of an element of an array in X (a computed one goes through a Y word:
        the pointers load from Y, not from a register)."""
        v = self.value(index)
        A = self.A
        if v is not None:
            assert 0 <= v < len(arr), ("index", v, self.line)
            A.ppt(preg, arr.at(v))
            return
        r = self.expr(index)
        t = self.take()
        if arr.reverse:
            self.const(arr.at(0), t)
            A.sub(t, t, r)
        else:
            self.const(arr.addr, t)
            A.add_(t, r, t)
        self.give(r)
        A.aptr(A_ST, self.cell("$xptr")[1])
        A.sty1(t, A_ST)
        A.pldy(preg, A_ST)
        self.give(t)

    def element_address(self, arr, index, areg):
        """Sets address register `areg` to the element's address."""
        v = self.value(index)
        A = self.A
        if v is not None:
            assert 0 <= v < len(arr), ("index", v, self.line)
            A.aptr(areg, arr.at(v))
            return
        r = self.expr(index)
        if arr.reverse:
            t = self.take()
            self.const(arr.at(0), t)
            A.sub(t, t, r)
            self.give(r)
            r = t
        elif arr.addr:
            t = self.take()
            self.const(arr.addr, t)
            A.add_(t, r, t)
            self.give(r)
            r = t
        A.ar(areg, r)
        self.give(r)

    # --- expressions ----------------------------------------------------------------------------------------------
    def expr(self, node, want=None):
        """The expression's value in a register, which is `want` where the last operation can write there (the
        caller moves it otherwise). A register that is not a scratch register is a variable's: not to be changed.
        `want` is a variable's register or a scratch register the caller holds."""
        A = self.A
        v = self.value(node)
        if v is not None:
            r = want if want is not None else self.take()
            self.const(v, r)
            return r
        if isinstance(node, ast.Name):
            if node.id in self.arrays:
                assert not self.arrays[node.id].reverse, node.id
                r = want if want is not None else self.take()
                self.const(self.arrays[node.id].addr, r)
                return r
            q = self.qual(node.id)
            if q in self.regmap:
                return self.regmap[q]
            hit = next((x for x, c in self.content.items() if c == q and x in self.free), None)
            if hit is not None:
                return self.take(hit)
            r = want if want is not None else self.take()
            self.load(q, r)
            return r
        if isinstance(node, ast.Subscript):
            arr = self.array_of(node.value)
            if getattr(arr, "mem", "Y") == "X":
                self.x_element(arr, node.slice, P_LD)
                r = want if want is not None else self.take()
                A.xl1(r, P_LD)
                return r
            self.element_address(arr, node.slice, A_LD)
            r = want if want is not None else self.take()
            self.yload(r, A_LD, arr.signed)
            return r
        if isinstance(node, ast.UnaryOp):
            if isinstance(node.op, ast.Not):
                return self.bool_value(node, want)
            r = self.expr(node.operand)
            d = self.dst(want, r)
            if isinstance(node.op, ast.USub):
                A.neg(d, r)
            elif isinstance(node.op, ast.Invert):
                A.alu(d, r, r, 0x1D, 0, 2, 0)
            else:
                raise CompileError(f"operator at line {self.line}")
            return self.fin(d, r)
        if isinstance(node, ast.BinOp):
            return self.binop(node, want)
        if isinstance(node, (ast.Compare, ast.BoolOp)):
            return self.bool_value(node, want)
        if isinstance(node, ast.IfExp):
            other, done = self.label("else"), self.label("fi")
            keep = list(self.free)
            self.cond(node.test, other, False)
            self.free = list(keep)
            a = self.expr(node.body, want)
            if want is not None and a != want:
                A.mov(want, a)
                self.give(a)
                a = want
            elif a not in self.TEMPS and want is None:
                t = self.take()
                A.mov(t, a)
                a = t
            A.jmp(done)
            A.label(other)
            self.free = list(keep)
            if a in self.free:
                self.free.remove(a)
            b = self.expr(node.orelse, a)
            if b != a:
                A.mov(a, b)
                self.give(b)
            A.label(done)
            return a
        if isinstance(node, ast.Call):
            name = node.func.id
            if name in ("min", "max"):
                a, b = self.operands(node.args[0], node.args[1])
                A.cmp(FLAG, a, b, 1 if name == "min" else 0)
                d = self.dst(want, a, b)
                A.aluf(d, a, b, 0x23, FLAG, func=1, b23=0)
                return self.fin(d, a, b)
            if name == "abs":
                a = self.expr(node.args[0])
                d = self.dst(want, a)
                A.alu(d, a, 0, 0x0C, 0, 3, 1)
                return self.fin(d, a)
            rt = self.rt.get(name)
            if rt is not None and rt.kind == "expr":
                return rt.gen(self, node.args)
            if rt is not None and rt.kind == "cond":
                return self.bool_value(node, want)
            raise CompileError(f"call of {name} inside an expression (line {self.line})")
        raise CompileError(f"expression {ast.dump(node)[:80]} at line {self.line}")

    def need(self, node):
        """Registers an expression needs (Sethi-Ullman), to evaluate the hungrier operand first."""
        if self.value(node) is not None or isinstance(node, ast.Name):
            return 1
        if isinstance(node, ast.Subscript):
            return 1 if self.value(node.slice) is not None else max(2, self.need(node.slice))
        if isinstance(node, ast.UnaryOp):
            return self.need(node.operand) + (1 if isinstance(node.op, ast.Not) else 0)
        if isinstance(node, ast.BinOp):
            c = self.value(node.right)
            if c is not None and type(node.op) in (ast.Add, ast.Sub, ast.LShift, ast.RShift, ast.Mult):
                return self.need(node.left)
            return self.pair(self.need(node.left), self.need(node.right))
        if isinstance(node, ast.Compare):
            return self.pair(self.need(node.left), self.need(node.comparators[0])) + 1
        if isinstance(node, ast.BoolOp):
            return max(self.need(v) for v in node.values) + 1
        if isinstance(node, ast.IfExp):
            return max(self.need(node.test), self.need(node.body), self.need(node.orelse))
        if isinstance(node, ast.Call):
            args = [self.need(a) for a in node.args]
            if node.func.id in ("min", "max") and len(args) == 2:
                return self.pair(*args)
            if node.func.id in ("mul_shr", "mul_rshr"):
                return self.pair(args[0], args[1]) + 2
            return max(args or [1]) + 1
        return 3

    @staticmethod
    def pair(a, b):
        return max(a, b) if a != b else a + 1

    def operands(self, left, right):
        """Both operands into registers, the hungrier first."""
        if self.need(right) > self.need(left):
            b = self.expr(right)
            a = self.expr(left)
        else:
            a = self.expr(left)
            b = self.expr(right)
        return a, b

    def binop(self, node, want=None):
        A, op = self.A, type(node.op)
        c = self.value(node.right)
        if c is not None and op in (ast.Add, ast.Sub) and -15 <= c <= 15:
            r = self.expr(node.left, want)
            if not c:
                return r
            d = self.dst(want, r)
            A.addi(d, r, c if op is ast.Add else -c)
            return self.fin(d, r)
        if c is not None and (op in (ast.LShift, ast.RShift) and 0 <= c <= 30 or op is ast.Mult and c > 0 and c & (c - 1) == 0):
            r = self.expr(node.left, want)
            n = c if op is not ast.Mult else c.bit_length() - 1
            if not n:
                return r
            d = self.dst(want, r)
            while n:
                k = min(n, 15)
                (A.sar if op is ast.RShift else A.shl)(d, r, k)
                r, n = d, n - k
            return d
        if c is None and self.value(node.left) is not None and op in (ast.Add, ast.Mult, ast.BitAnd, ast.BitOr, ast.BitXor):
            # a constant on the left of an operation that can be turned round
            return self.binop(ast.BinOp(left=node.right, op=node.op, right=node.left), want)
        if c is not None and c < 0 and op in (ast.Add, ast.Sub) and -0xFFFF <= c:
            # x + (-c) as x - c: the constant loads in one instruction
            node = ast.BinOp(left=node.left, op=ast.Sub() if op is ast.Add else ast.Add(), right=ast.Constant(-c))
            op = type(node.op)
        a, b = self.operands(node.left, node.right)
        d = self.dst(want, a, b)
        if op is ast.Add:
            A.add_(d, a, b)
        elif op is ast.Sub:
            A.sub(d, a, b)
        elif op is ast.Mult:
            A.mac(0, a, b, 0x54, lo=d)
        elif op is ast.BitAnd:
            A.and_(d, a, b)
        elif op is ast.BitOr:
            A.or_(d, a, b)
        elif op is ast.BitXor:
            A.alu(d, a, b, 0x1D, 0, 0, 0)
        elif op is ast.LShift:
            A.shift(d, a, b, "arith")
        elif op is ast.RShift:
            A.shiftr(d, a, b, "arith")
        else:
            raise CompileError(f"operator at line {self.line}")
        return self.fin(d, a, b)

    def bool_value(self, node, want=None):
        A = self.A
        f, done = self.label("f"), self.label("b")
        keep = list(self.free)
        self.cond(node, f, False)
        self.free = list(keep)
        r = want if want is not None else self.take()
        A.ldi(r, 1)
        A.jmp(done)
        A.label(f)
        A.ldi(r, 0)
        A.label(done)
        return r

    def cond(self, node, label, sense):
        A = self.A
        if isinstance(node, ast.UnaryOp) and isinstance(node.op, ast.Not):
            return self.cond(node.operand, label, not sense)
        if isinstance(node, ast.BoolOp):
            is_and = isinstance(node.op, ast.And)
            if is_and != sense:
                for v in node.values:
                    self.cond(v, label, sense)
            else:
                skip = self.label("sk")
                for v in node.values[:-1]:
                    self.cond(v, skip, not sense)
                self.cond(node.values[-1], label, sense)
                A.label(skip)
            return
        if isinstance(node, ast.Call) and isinstance(node.func, ast.Name) and node.func.id in self.rt and self.rt[node.func.id].kind == "cond":
            self.rt[node.func.id].gen(self, node.args, sense)
            A.brs(FLAG, label)
            return
        if isinstance(node, ast.Compare) and len(node.ops) == 1 and type(node.ops[0]) in (ast.Eq, ast.NotEq) and self.value(node.comparators[0]) == 0 \
                and isinstance(node.left, ast.Call) and isinstance(node.left.func, ast.Name) and self.rt.get(node.left.func.id) is not None \
                and self.rt[node.left.func.id].kind == "cond":
            return self.cond(node.left, label, sense == isinstance(node.ops[0], ast.NotEq))
        if isinstance(node, ast.Compare) and len(node.ops) == 1 and type(node.ops[0]) in CC:
            cc = CC[type(node.ops[0])][0 if sense else 1]
            if self.value(node.comparators[0]) == 0:
                a = self.expr(node.left)
                A.tst(FLAG, a, cc)
            else:
                a, b = self.operands(node.left, node.comparators[0])
                A.cmp(FLAG, a, b, cc)
                self.give(b)
                if b in self.TEMPS and isinstance(node.comparators[0], ast.Name) and node.comparators[0].id not in self.arrays and self.value(node.comparators[0]) is None:
                    self.content[b] = self.qual(node.comparators[0].id)
            self.give(a)
            if a in self.TEMPS and isinstance(node.left, ast.Name) and node.left.id not in self.arrays and self.value(node.left) is None:
                self.content[a] = self.qual(node.left.id)
            A.brs(FLAG, label)
            return
        v = self.value(node)
        if v is not None:
            if bool(v) == sense:
                A.jmp(label)
            return
        a = self.expr(node)
        A.tst(FLAG, a, 5 if sense else 4)
        self.give(a)
        A.brs(FLAG, label)

    # --- calls ----------------------------------------------------------------------------------------------------
    def place(self, regs):
        A = self.A
        want = list(range(1, len(regs) + 1))
        regs = list(regs)
        for i, w in enumerate(want):
            if regs[i] == w:
                continue
            if w in regs[i + 1:]:
                j = regs.index(w, i + 1)
                spare = next(t for t in self.TEMPS + [6] if t not in regs and t not in want)
                A.mov(spare, w)
                regs[j] = spare
            A.mov(w, regs[i])
            regs[i] = w

    def is_leaf(self, name):
        """Called with the call / return pair (a jump that leaves the return address, and the return): a function or routine that calls nothing (inline
        expansions aside) - a call inside would overwrite the return address."""
        if name not in self._leaf:
            if name in self.funcs:
                fn = self.funcs[name]
                self._leaf[name] = self.use_link and not any(
                    isinstance(n, ast.Call) and isinstance(n.func, ast.Name) and (n.func.id in self.funcs or (n.func.id in self.rt and self.rt[n.func.id].kind == "sub"))
                    for n in ast.walk(fn))
            else:
                self._leaf[name] = self.use_link and not any(getattr(it, "call", False) for it in self.rt[name].asm.items if not isinstance(it, tuple))
        return self._leaf[name]

    def set_site(self, name):
        sites = self.sites.setdefault(name, [])
        back = self.label(f"ret_{name}")
        sites.append(back)
        A = self.A
        at = len(A.items)
        A.ldi(self.SITE_REG, len(sites))
        self.store_cell(f"{name}.$site", self.SITE_REG)
        for it in A.items[at:]:
            it.site_of = name
        return back

    def call(self, node):
        """A call statement: results in r1, r2 afterwards."""
        A, name = self.A, node.func.id
        self.content.clear()
        if name in self.rt:
            rt = self.rt[name]
            if rt.kind == "stmt":
                rt.gen(self, node.args)
                self.free = list(self.TEMPS)
                return
            self.content.clear()
            regs = []
            for a in node.args:
                if isinstance(a, ast.Name) and a.id in self.arrays:
                    assert not self.arrays[a.id].reverse, a.id
                    r = self.take()
                    self.const(self.arrays[a.id].addr, r)
                    regs.append(r)
                else:
                    regs.append(self.expr(a))
            self.place(regs)
            if rt.kind == "inline":
                self.n_label += 1
                for item in rt.asm.items:
                    if isinstance(item, tuple):
                        A.items.append((item[0], f"{item[1]}_in{self.n_label}"))
                    else:
                        c = copy.copy(item)
                        c.hand = True
                        if getattr(c, "target", None) is not None:
                            c.target = f"{c.target}_in{self.n_label}"
                        A.items.append(c)
                self.free = list(self.TEMPS)
                self.content.clear()
                return
            self.free = [t for t in self.TEMPS if t > len(regs) and t != self.SITE_REG]
            if self.is_leaf(name):
                A.call(f"fn_{name}")
            else:
                back = self.set_site(name)
                A.jmp(f"fn_{name}")
                A.label(back)
            self.pending.add(name)
            self.free = list(self.TEMPS)
            self.content.clear()
            return
        fn = self.funcs[name]
        params = [a.arg for a in fn.args.args]
        if len(params) != len(node.args):
            raise CompileError(f"{name}: {len(node.args)} arguments for {len(params)} (line {self.line})")
        recursive = self.cur is not None and name in self.scc.get(self.cur, set())
        saved = []
        if recursive:
            live = self.live_after.get(id(self.cur_stmt))
            names = self.locals[self.cur][0]
            st = self.cur_stmt
            defined = {n.id for t in getattr(st, "targets", []) for n in ast.walk(t) if isinstance(n, ast.Name)}
            saved = ([v for v in names if v in live and v not in defined] if live is not None else list(names)) + ["$site"]
            for v in saved:
                q = f"{self.cur}.{v}"
                self.free = list(self.TEMPS)
                if q in self.regmap:
                    r = self.regmap[q]
                else:
                    r = self.take()
                    self.load(q, r)
                self.push(r)
                if self.kind_of(q) == "w24":         # a 24-bit value: its high half too
                    t = self.take()
                    A.sar(t, r, 8)
                    A.sar(t, t, 8)
                    self.push(t)
            # the arguments go straight to the callee's parameters, which are the caller's own: one that a later
            # argument still reads waits in a cell; one that is the parameter itself is there already
            used = [{n.id for n in ast.walk(a) if isinstance(n, ast.Name)} for a in node.args]
            same = [isinstance(a, ast.Name) and a.id == p for p, a in zip(params, node.args)]
            wait = [not same[i] and any(p in used[j] for j in range(i + 1, len(params))) for i, p in enumerate(params)]
            for i, (p, a) in enumerate(zip(params, node.args)):
                if same[i]:
                    continue
                self.free = list(self.TEMPS)
                q = f"{name}.{p}"
                if wait[i]:
                    self.store_cell(f"$arg{i}", self.expr(a))
                elif q in self.regmap:
                    r = self.expr(a, self.regmap[q])
                    if r != self.regmap[q]:
                        A.mov(self.regmap[q], r)
                else:
                    self.store_cell(q, self.expr(a))
            for i, p in enumerate(params):
                if wait[i]:
                    self.free = list(self.TEMPS)
                    q = f"{name}.{p}"
                    r = self.regmap.get(q) or self.take()
                    self.load(f"$arg{i}", r)
                    if q not in self.regmap:
                        self.store_cell(q, r)
        else:
            for p, a in zip(params, node.args):
                self.free = list(self.TEMPS)
                r = self.expr(a)
                self.store_cell(f"{name}.{p}", r)
        self.free = list(self.TEMPS)
        if not recursive and self.is_leaf(name):
            A.call(f"fn_{name}")
        else:
            back = self.set_site(name)
            A.jmp(f"fn_{name}$rec" if recursive else f"fn_{name}")
            A.label(back)
        self.pending.add(name)
        self.content.clear()
        if recursive:
            # (the results wait in r1, r2: the restores use r3, a 24-bit one r4 as well)
            for v in reversed(saved):
                q = f"{self.cur}.{v}"
                A.astep1(A_SP, -1)
                if self.kind_of(q) == "w24":         # the high half, then the low (r3, r4)
                    A.yl1(3, A_SP)
                    A.astep1(A_SP, -1)
                    A.yl7(4, A_SP, signed=False)
                    A.shl(3, 3, 8)
                    A.shl(3, 3, 8)
                    A.or_(self.regmap.get(q, 3), 3, 4)
                    if q not in self.regmap:
                        self.store_cell(q, 3)
                elif q in self.regmap:
                    self.yload(self.regmap[q], A_SP, self.kind_of(q) != "u16")
                else:
                    A.yl1(3, A_SP)
                    self.store_cell(q, 3)
            self.content.clear()
        self.free = list(self.TEMPS)

    def push(self, r):
        self.A.sty(r, A_SP)
        self.A.items[-1].impure = True

    # --- statements -----------------------------------------------------------------------------------------------
    def is16(self, node):
        """The expression is known to be a signed 16-bit number: a constant, a variable stored as one, an element
        of a signed table, or cut to one."""
        v = self.value(node)
        if v is not None:
            return -0x8000 <= v <= 0x7FFF
        if isinstance(node, ast.Name):
            return node.id not in self.arrays and self.kind_of(self.qual(node.id)) == "s16"
        if isinstance(node, ast.Subscript):
            return self.array_of(node.value).signed
        return isinstance(node, ast.Call) and isinstance(node.func, ast.Name) and node.func.id == "s16"

    def reg_of(self, target):
        """The register of a variable that is an assignment's target (None: a cell or an array element)."""
        return self.regmap.get(self.qual(target.id)) if isinstance(target, ast.Name) else None

    def store(self, target, r):
        A = self.A
        if isinstance(target, ast.Name):
            self.store_reg(self.qual(target.id), r)
        elif isinstance(target, ast.Subscript):
            arr = self.array_of(target.value)
            if arr.rom:
                raise CompileError(f"a table is written (line {self.line})")
            if getattr(arr, "mem", "Y") == "X":
                self.x_element(arr, target.slice, P_ST)
                A.xst1(r, P_ST)
                return
            self.element_address(arr, target.slice, A_ST)
            A.sty1(r, A_ST)
        else:
            raise CompileError(f"assignment target at line {self.line}")

    def stmt(self, s):
        A = self.A
        self.cur_stmt = s
        self.line = getattr(s, "lineno", self.line)
        self.free = list(self.TEMPS)
        if isinstance(s, (ast.Global, ast.Pass, ast.Assert)):
            return
        if isinstance(s, ast.Expr):
            if isinstance(s.value, ast.Constant):
                return
            if isinstance(s.value, ast.Call) and self.is_call_name(s.value.func.id):
                self.call(s.value)
                return
            raise CompileError(f"statement at line {self.line}")
        if isinstance(s, ast.Assign):
            t = s.targets[0]
            if isinstance(s.value, ast.Call) and self.is_call_name(s.value.func.id):
                self.call(s.value)
                names = t.elts if isinstance(t, ast.Tuple) else [t]
                for i, n in enumerate(names):
                    self.free = [x for x in self.TEMPS if x > len(names)]
                    self.store(n, i + 1)
                return
            if isinstance(t, ast.Tuple):
                raise CompileError(f"tuple assignment without a call (line {self.line})")
            # an array element target: the value first (in a register that the address computation leaves alone)
            r = self.expr(s.value, self.reg_of(t))
            self.store(t, r)
            return
        if isinstance(s, ast.AugAssign):
            tl = copy.deepcopy(s.target)
            tl.ctx = ast.Load()
            r = self.expr(ast.BinOp(left=tl, op=s.op, right=s.value), self.reg_of(s.target))
            self.store(s.target, r)
            return
        if isinstance(s, ast.If):
            other, done = self.label("else"), self.label("fi")
            self.cond(s.test, other, False)
            self.block(s.body)
            if s.orelse:
                A.jmp(done)
                A.label(other)
                self.block(s.orelse)
                A.label(done)
            else:
                A.label(other)
            return
        if isinstance(s, ast.While):
            top, done = self.label("wh"), self.label("od")
            A.label(top)
            self.cond(s.test, done, False)
            self.loops.append((top, done))
            self.block(s.body)
            self.loops.pop()
            A.jmp(top)
            A.label(done)
            return
        if isinstance(s, ast.For):
            it = s.iter
            assert isinstance(it, ast.Call) and it.func.id == "range" and isinstance(s.target, ast.Name), self.line
            args = it.args
            lo, hi = (ast.Constant(0), args[0]) if len(args) == 1 else (args[0], args[1])
            step = self.value(args[2]) if len(args) == 3 else 1
            assert step in (1, -1), self.line
            bound = self.qual(f"$for{s.lineno}")
            hv = self.value(hi)
            if hv is None:
                r = self.expr(hi, self.regmap.get(bound))
                self.store_reg(bound, r)
                self.free = list(self.TEMPS)
            r = self.expr(lo, self.reg_of(s.target))
            self.store(s.target, r)
            top, nxt, done = self.label("for"), self.label("nx"), self.label("rof")
            A.label(top)
            self.free = list(self.TEMPS)
            tl = ast.Name(id=s.target.id, ctx=ast.Load())
            a = self.expr(tl)
            if hv is not None:
                b = self.take()
                self.const(hv, b)
            elif bound in self.regmap:
                b = self.regmap[bound]
            else:
                b = self.take()
                self.load(bound, b)
            A.cmp(FLAG, a, b, 2 if step == 1 else 3)
            A.brs(FLAG, done)
            self.loops.append((nxt, done))
            self.block(s.body)
            self.loops.pop()
            A.label(nxt)
            self.free = list(self.TEMPS)
            r = self.expr(ast.BinOp(left=tl, op=ast.Add(), right=ast.Constant(step)), self.reg_of(s.target))
            self.store(s.target, r)
            A.jmp(top)
            A.label(done)
            return
        if isinstance(s, ast.Break):
            A.jmp(self.loops[-1][1])
            return
        if isinstance(s, ast.Continue):
            A.jmp(self.loops[-1][0])
            return
        if isinstance(s, ast.Return):
            if s.value is not None:
                if isinstance(s.value, ast.Call) and self.is_call_name(s.value.func.id):
                    self.call(s.value)
                else:
                    vals = s.value.elts if isinstance(s.value, ast.Tuple) else [s.value]
                    self.place([self.expr(v) for v in vals])
            A.jmp(f"out_{self.cur}")
            return
        raise CompileError(f"statement {type(s).__name__} at line {self.line}")

    def block(self, body):
        for s in body:
            self.stmt(s)

    # --- functions and the program --------------------------------------------------------------------------------
    def uses(self, node):
        return {n.id for n in ast.walk(node) if isinstance(n, ast.Name) and isinstance(n.ctx, ast.Load)} if node is not None else set()

    def liveness(self, stmts, out, loops):
        """Variables live before `stmts` given those live after; records live-after sets of call statements."""
        live = set(out)
        for s in reversed(stmts):
            if isinstance(s, ast.Return):
                live = self.uses(s.value)
            elif isinstance(s, ast.Break):
                live = set(loops[-1][1]) if loops else set()
            elif isinstance(s, ast.Continue):
                live = set(loops[-1][0]) if loops else set()
            elif isinstance(s, ast.Assign):
                self.live_after[id(s)] = set(live)
                defs = {n.id for t in s.targets for n in ast.walk(t) if isinstance(n, ast.Name) and isinstance(n.ctx, ast.Store)}
                arr = any(isinstance(t, ast.Subscript) for t in s.targets)
                live = (live - defs) | self.uses(s.value) | (set().union(*[self.uses(t) for t in s.targets]) if arr else set())
            elif isinstance(s, (ast.AugAssign, ast.Expr)):
                self.live_after[id(s)] = set(live)
                live = live | self.uses(s)
            elif isinstance(s, ast.If):
                live = self.liveness(s.body, live, loops) | self.liveness(s.orelse, live, loops) | self.uses(s.test)
            elif isinstance(s, (ast.While, ast.For)):
                head = set(live)
                for _ in range(3):
                    body = self.liveness(s.body, head, loops + [(head, live)])
                    # (a for loop's bound that is not a constant is a hidden variable, live as long as the loop runs)
                    extra = self.uses(s.test) if isinstance(s, ast.While) else self.uses(s.iter) | {s.target.id, f"$for{s.lineno}"}
                    new = live | body | extra
                    if new == head:
                        break
                    head = new
                live = head
        return live

    def function(self, name):
        A, fn = self.A, self.funcs[name]
        self.cur = name
        self.live_after = {}
        self.liveness(fn.body, set(), [])
        self.loops = []
        A.label(f"fn_{name}")
        for R in self.save.get(name, []):
            self.store_cell(f"{name}.$sv{R}", R)
        for p in [a.arg for a in fn.args.args]:
            if f"{name}.{p}" in self.regmap:
                self.load(f"{name}.{p}", self.regmap[f"{name}.{p}"])
        if name in self.scc.get(name, set()):
            A.label(f"fn_{name}$rec")            # a recursive call: registers saved, parameters in place already
        self.content.clear()
        self.block(fn.body)
        A.label(f"out_{name}")
        for R in self.save.get(name, []):
            self.load(f"{name}.$sv{R}", R)       # (r1, r2 hold the results)
        A.items.append(("chain", name))      # the return chain, made when every call site is known
        self.cur = None

    # --- variables in registers -------------------------------------------------------------------------------------
    def sub_touch(self, name):
        """The variable registers a hand-written routine reads or writes."""
        if name not in self._touch:
            regs = set()
            if getattr(self.rt[name], "keeps", False):
                self._touch[name] = regs
                return regs
            for it in self.rt[name].asm.items:
                if isinstance(it, tuple):
                    continue
                e = optimiser.effects(it)
                if e is None:
                    regs |= set(self.VREGS)
                else:
                    regs |= {x[1] for x in e[0] | e[1] if isinstance(x, tuple) and x[0] == "r" and x[1] in self.VREGS}
            self._touch[name] = regs
        return self._touch[name]

    def topo(self, entry):
        """The functions `entry` reaches, callers before callees."""
        seen, post = set(), []

        def visit(f):
            seen.add(f)
            for g in self.calls[f]:
                if g not in seen:
                    visit(g)
            post.append(f)
        visit(entry)
        return post[::-1]

    def allocate(self, entry):
        """Variables into registers, function by function from the entry down. A function saves at its entry (and
        restores at its exit) the registers it changes that a caller up the chain holds a live value in:
        `need[f]`, built from the liveness at each call. A register that one of the function's own hand-written
        routines uses is not given to its variables (and counts as live at all its calls: the range decoder
        carries a value in two of them from ec_decode to ec_update)."""
        self.regmap, self.save = {}, {f: [] for f in self.funcs}
        if not self.use_regs:
            return
        self.live_after = {}
        for fn in self.funcs.values():
            self.liveness(fn.body, set(), [])
        need = {f: set() for f in self.funcs}
        for f in self.topo(entry):
            fn = self.funcs[f]
            assert len(self.scc.get(f, set())) <= 1, f"mutual recursion: {f}"
            names = set(self.locals[f][0])
            cnt, wgt = collections.Counter(), collections.Counter()

            def count(node, depth):
                for n in ast.walk(node):
                    if isinstance(n, ast.Name) and n.id in names:
                        cnt[n.id] += 1
                        wgt[n.id] += 1 + 2 * depth

            def walk(stmts, depth):
                for st in stmts:
                    if isinstance(st, ast.For):
                        args = st.iter.args
                        hi = args[0] if len(args) == 1 else args[1]
                        count(st.iter, depth)
                        if self.value(hi) is None:
                            cnt[f"$for{st.lineno}"] += 2
                            wgt[f"$for{st.lineno}"] += 2 + 2 * (depth + 1)
                        cnt[st.target.id] += 3
                        wgt[st.target.id] += 3 * (1 + 2 * (depth + 1))
                        walk(st.body, depth + 1)
                    elif isinstance(st, ast.While):
                        count(st.test, depth + 1)
                        walk(st.body, depth + 1)
                    elif isinstance(st, ast.If):
                        count(st.test, depth)
                        walk(st.body, depth)
                        walk(st.orelse, depth)
                    else:
                        count(st, depth)
            walk(fn.body, 0)
            touched = set()
            for n in ast.walk(fn):
                if isinstance(n, ast.Call) and isinstance(n.func, ast.Name) and n.func.id in self.rt and self.rt[n.func.id].kind in ("sub", "inline") \
                        and n.func.id not in self.funcs:
                    touched |= self.sub_touch(n.func.id)
            # the calls of compiled functions (not the recursive ones: those save by the stack): what is live after
            # each, and whether a value a routine left in registers for another routine is waiting (`carry`)
            calls, across = [], set()
            waiting = [False]

            def sites(stmts):
                for st in stmts:
                    call = st.value.func.id if isinstance(st, (ast.Assign, ast.Expr, ast.Return)) and isinstance(st.value, ast.Call) \
                        and isinstance(st.value.func, ast.Name) else None
                    if call in self.funcs:
                        if call not in self.scc.get(f, set()):
                            live = set() if isinstance(st, ast.Return) else self.live_after.get(id(st), names)
                            # (an array element as the target: its index is read after the call)
                            targets = [n for t in getattr(st, "targets", []) for n in ast.walk(t) if isinstance(n, ast.Name)]
                            defined = {n.id for n in targets if isinstance(n.ctx, ast.Store)}
                            index = {n.id for n in targets if isinstance(n.ctx, ast.Load) and n.id not in self.arrays}
                            live = (live - defined) | index
                            calls.append((call, live, waiting[0]))
                            across.update(live)
                    elif call in self.carry_set:
                        waiting[0] = True
                    elif call in self.carry_use:
                        waiting[0] = False
                    if isinstance(st, (ast.For, ast.While)):
                        # (a loop: twice, so that its end's state reaches its start)
                        sites(st.body)
                        sites(st.body)
                    elif isinstance(st, ast.If):
                        w = waiting[0]
                        sites(st.body)
                        w1, waiting[0] = waiting[0], w
                        sites(st.orelse)
                        waiting[0] = waiting[0] or w1
            sites(fn.body)
            params = {a.arg for a in fn.args.args}
            free = {R: R not in touched for R in self.VREGS}
            own = set()
            for v in sorted(cnt, key=lambda v: (-wgt[v], v)):
                gain = 2 * cnt[v] - (2 if v in params else 0)
                if gain <= 0 or v == "$site":
                    continue
                # a variable live over a call goes to a register the callee keeps (self.CALLEE_REGS); the others first
                # to the registers no function keeps, so that they cost nothing to anyone
                order = [R for R in self.VREGS if R in self.CALLEE_REGS] if v in across else [R for R in self.VREGS if R not in self.CALLEE_REGS] + [R for R in self.VREGS if R in self.CALLEE_REGS]
                pick = next((R for R in order if free[R] and R not in need[f]), None)
                if pick is None and gain > self.save_cost:
                    pick = next((R for R in order if free[R]), None)
                if pick is None:
                    continue
                free[pick] = False
                self.regmap[f"{f}.{v}"] = pick
                own.add(pick)
            self.save[f] = sorted((own | touched) & need[f])
            down = need[f] - set(self.save[f])
            for g, live, wait in calls:
                need[g] |= down | {self.regmap[f"{f}.{v}"] for v in live if f"{f}.{v}" in self.regmap} | (self.carry_regs if wait else set())
        self.need_regs = need

    def ret_chain(self, name):
        A = self.A
        if self.is_leaf(name):
            A.ret()
            return
        sites = self.sites.get(name, [])
        if len(sites) == 1:
            A.jmp(sites[0])
            return
        self.free = []
        self.load(f"{name}.$site", self.SITE_REG)
        # a binary search over the site numbers
        def tree(lo, hi):                      # sites lo .. hi (1-based)
            if lo == hi:
                A.jmp(sites[lo - 1])
                return
            mid = (lo + hi) // 2
            right = self.label("rs")
            A.ldi(5 if self.SITE_REG != 5 else 4, mid)
            A.cmp(FLAG, self.SITE_REG, 5 if self.SITE_REG != 5 else 4, 0)
            A.brs(FLAG, right)
            tree(lo, mid)
            A.label(right)
            tree(mid + 1, hi)
        tree(1, len(sites))

    def sub(self, name):
        A = self.A
        A.label(f"fn_{name}")
        for item in self.rt[name].asm.items:
            if isinstance(item, tuple):
                A.items.append((item[0], f"{name}.{item[1]}"))
            else:
                c = copy.copy(item)
                c.hand = True
                if getattr(c, "target", None) is not None:
                    c.target = f"{name}.{c.target}"
                A.items.append(c)
        A.items.append(("chain", name))

    def compile(self, entry):
        """A call of `entry` (its parameters filled beforehand: cells `entry.param`), then every function and routine
        it reaches. Returns self."""
        A = self.A
        self.pending, self.cur, self.loops = set(), None, []
        self.allocate(entry)
        self.free = list(self.TEMPS)
        if self.stack_base is not None:
            A.aptr(A_SP, self.stack_base)
        if self.is_leaf(entry):
            A.call(f"fn_{entry}")             # (it returns by the link, as every leaf does)
        else:
            back = self.set_site(entry)
            A.jmp(f"fn_{entry}")
            A.label(back)
        self.pending.add(entry)
        A.jmp("$end")
        done = set()
        while self.pending - done:
            name = sorted(self.pending - done)[0]
            done.add(name)
            if name in self.funcs:
                self.function(name)
            else:
                self.sub(name)
        # the return chains, now that every call site is known
        items, A.items = A.items, []
        for it in items:
            if isinstance(it, tuple) and it[0] == "chain":
                self.ret_chain(it[1])
            elif not (len(self.sites.get(getattr(it, "site_of", None), [])) == 1):
                A.items.append(it)       # (not the site number of a function with one call)
        A.label("$end")
        if self.optimise:
            dead = {("r", t) for t in self.TEMPS + [0, 6]} | {("a", A_LD), ("a", A_ST), ("c", FLAG), ("p", 1), ("p", P_LD), ("p", P_ST)}
            self.opt = optimiser.optimise(A, dead)
            self.opt["front"] = optimiser.optimise_all(A)
        return self

    def image(self):
        """Initial values: ({Y address: value}, {X address: value})."""
        y, x = {}, {}
        for name, arr in self.arrays.items():
            if getattr(arr, "external", False):
                continue
            for i, v in enumerate(arr):
                if getattr(arr, "mem", "Y") == "X":
                    x[arr.at(i)] = v & 0xFFFFFF
                else:
                    y[arr.at(i)] = v & 0xFFFF
        for name, v in self.globals_init.items():
            if name in self.cells:
                mem, addr, k = self.cells[name]
                (x if mem == "X" else y)[addr] = v & (0xFFFFFF if mem == "X" else 0xFFFF)
        return y, x
