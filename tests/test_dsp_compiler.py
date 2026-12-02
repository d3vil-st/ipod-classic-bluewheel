# SPDX-License-Identifier: GPL-3.0-or-later
"""The compiler of the DSP programs' restricted Python (toolkit/sm1/programs/opus/compiler.py): small programs,
compiled and run in the assembler's simulator, must leave what they leave as Python.

The cases here are those the two decoders' sources do not have (their own check is the device's, by the images'
hashes in test_dsp_programs.py): what a call may not disturb in its caller's registers.
No toolchain and no Apple inputs needed.
"""

import importlib.util
import tempfile
import unittest
from pathlib import Path

from toolkit.sm1.asm import Asm, State
from toolkit.sm1.programs.opus import compiler

CALLS = '''
from toolkit.sm1.programs.opus.compiler import Arr

ARR = Arr(4)
OUT = Arr(4)
TAB = Arr(4, init=[3, 1, 4, 1], rom=True)


def weigh(x, k):
    s = 0
    for i in range(x + 1):
        s += TAB[i] + k
    return s


def main(n):
    # the loop's bound and the stores' index must outlive the calls (which use registers of their own)
    for c in range(n):
        ARR[c] = weigh(c, 2)
        OUT[c] = weigh(c, 1)
    return ARR[0] + ARR[n - 1]
'''


# inlined calls: a parameter its callee assigns (copied), the caller's own variable and a constant (used as they are),
# the call's target the same variable as its argument, an early return; an array stored last element first
INLINED = '''
from toolkit.sm1.programs.opus.compiler import Arr

OUT = Arr(4)
REV = Arr(4)


def scaled(v, k):
    if v > 9:
        return v - k
    v = v * k
    return v + 1


def offset(v, k):
    w = v * k
    return w + v


def main(n):
    a = n + 2
    a = scaled(a, 3)
    b = n
    OUT[0] = a
    OUT[1] = offset(b, 2)
    OUT[2] = b
    for i in range(4):
        REV[i] = a + i
    return REV[3] - REV[0] + a
'''


# a 24-bit variable live over a recursive call: saved on the stack as two words
RECURSE = '''
from toolkit.sm1.programs.opus.compiler import Arr

OUT = Arr(4)


def deep(n, small):
    if n == 0:
        return 1
    keep = small * 1000 + 70000
    r = deep(n - 1, small + 1)
    OUT[n] = keep - 70000
    return r + (keep >> 16)


def main(n):
    r = deep(n, 5)
    return r
'''


class DspCompiler(unittest.TestCase):
    def run_both(self, source, entry, arguments, inline=(), reverse=(), kinds=None):
        """({array name: contents}, result) of the program in the simulator, and of its Python. inline: functions
        compiled into their callers; reverse: arrays stored last element first."""
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / "case.py"
            path.write_text(source)
            spec = importlib.util.spec_from_file_location("dsp_compiler_case", path)
            module = importlib.util.module_from_spec(spec)
            spec.loader.exec_module(module)
            arrays = {k: v for k, v in vars(module).items() if isinstance(v, compiler.Arr)}
            at = 0x100
            for name in sorted(arrays):
                arrays[name].mem, arrays[name].addr, at = "Y", at, at + len(arrays[name])
                arrays[name].reverse = name in reverse
            program = Asm()
            made = compiler.Compiler(program, module, at, 0x1a00, kinds or {}, {}, None, 0x400, inline_calls=inline)
            made.compile(entry)
            program.label("$stop")
            program.stop()
            machine = State()
            y, x = made.image()
            machine.y.update(y)
            machine.x.update(x)
            for name, value in arguments.items():
                memory, address, _ = made.cell(f"{entry}.{name}")
                (machine.x if memory == "X" else machine.y)[address] = value
            program.run(machine, limit=1_000_000)
            simulated = ({k: [machine.y.get(v.at(i), 0) for i in range(len(v))] for k, v in arrays.items()}, machine.r[1])
            result = getattr(module, entry)(**arguments)
            return simulated, ({k: list(v) for k, v in arrays.items()}, result)

    def test_a_call_keeps_its_callers_index_and_loop_bound(self):
        simulated, python = self.run_both(CALLS, "main", {"n": 3})
        self.assertEqual(simulated, python)
        self.assertEqual(python[0]["ARR"], [5, 8, 14, 0])

    def test_a_24_bit_variable_over_a_recursive_call(self):
        simulated, python = self.run_both(RECURSE, "main", {"n": 3}, kinds={"deep.keep": "w24"})
        self.assertEqual(simulated, python)
        self.assertEqual(python, ({"OUT": [0, 7000, 6000, 5000]}, 4))

    def test_inlined_calls_and_a_reversed_array(self):
        for n, out in ((4, [19, 12, 4, 0]), (8, [7, 24, 8, 0])):
            simulated, python = self.run_both(INLINED, "main", {"n": n}, inline=("scaled", "offset"), reverse=("REV",))
            self.assertEqual(simulated, python)
            self.assertEqual(python[0]["OUT"], out)


if __name__ == "__main__":
    unittest.main()
