# SPDX-License-Identifier: GPL-3.0-or-later
"""A DSP program as text, and back.

    ; a comment
    .image SM1V                 the kind of image the firmware takes (its magic)
    .base 0                     the program word address the absolute jumps count from
    label:
        alu 4, 2, 2, 0, 0, 0, 0     ; what it does
        aldy.1 1, 3             the second instruction of an operation that makes two
        .word 0x40000005        an instruction given as its words
    .y 0x10c0                   data for the Y memory (halfwords) from an address, values on the lines after
        0x0001 0x0002 ...
    .x 0x1eb8                   the same for the X memory (24-bit words)

An instruction line is an operation of asm.Asm - the method's name and its arguments as Python writes them - and
gives exactly one instruction. The text after ';' is not read.
"""
import ast
import struct

from .asm import Asm, Ins

MAGIC = {"SM1D": 0x44314D53, "SM1V": 0x56314D53, "SM1Q": 0x51314D53}


def _literal(value):
    if isinstance(value, bool) or value is None or isinstance(value, str):
        return repr(value)
    if isinstance(value, int):
        return str(value) if -256 < value < 256 else hex(value)
    if isinstance(value, (tuple, list)):
        inner = ", ".join(_literal(v) for v in value)
        return f"({inner}{',' if len(value) == 1 else ''})"
    raise ValueError(f"an argument that cannot be written: {value!r}")


def write(asm, image, base=0, y=(), x=(), title=""):
    """The text of a program: `asm` an Asm whose instructions carry their operation (asm.py records it), `y` / `x`
    the data blocks [(address, [values])] in the image's order."""
    out = [f"; {line}".rstrip() for line in title.splitlines()]
    out += [f".image {image}", f".base {base}"]
    for item in asm.items:
        if isinstance(item, tuple):
            out.append(f"{item[1]}:")
            continue
        op = getattr(item, "op", None)
        if op is None:
            text = "    .word " + " ".join(f"{w:#010x}" for w in item.words)
        else:
            name, args, kwargs, k = op
            if name == "nop":
                name, args, kwargs, k = "nop", (), {}, 0
            if getattr(item, "target", None) is not None:
                # a branch: the label it goes to now (a program put together from parts renames them)
                args = tuple(item.target if isinstance(a, str) else a for a in args)
            parts = [_literal(a) for a in args] + [f"{key}={_literal(v)}" for key, v in kwargs.items()]
            text = f"    {name}{'.' + str(k) if k else ''} {', '.join(parts)}".rstrip()
        if item.text:
            text = f"{text:<44}; {item.text}"
        out.append(text)
    for kind, blocks, width in ((".y", y, 4), (".x", x, 6)):
        for address, values in blocks:
            out.append(f"{kind} {address:#06x}")
            for i in range(0, len(values), 12):
                out.append("    " + " ".join(f"{v:#0{width + 2}x}" for v in values[i:i + 12]))
    return "\n".join(out) + "\n"


def _call(text):
    """'name.k arg, arg, key=value' -> (name, k, args, kwargs)."""
    head, _, rest = text.partition(" ")
    name, _, k = head.partition(".")
    node = ast.parse(f"f({rest})", mode="eval").body
    args = tuple(ast.literal_eval(a) for a in node.args)
    kwargs = {kw.arg: ast.literal_eval(kw.value) for kw in node.keywords}
    return name, int(k or 0), args, kwargs


def read(text):
    """(Asm, {"image", "base", "y": [(address, [values])], "x": ...}) of a listing."""
    asm, info, data = Asm(), {"image": None, "base": 0, "y": [], "x": []}, None
    for number, raw in enumerate(text.splitlines(), 1):
        line = raw.split(";", 1)[0].strip()
        if not line:
            continue
        try:
            if line.startswith(".image "):
                info["image"] = line.split()[1]
            elif line.startswith(".base "):
                info["base"] = int(line.split()[1], 0)
            elif line.startswith((".y ", ".x ")):
                data = (int(line.split()[1], 0), [])
                info[line[1]].append(data)
            elif line.startswith(".word "):
                data = None
                item = Ins([int(w, 0) for w in line.split()[1:]], None, "")
                asm.items.append(item)
            elif line.endswith(":") and " " not in line:
                data = None
                asm.label(line[:-1])
            elif data is not None and line[0].isdigit():
                data[1].extend(int(v, 0) for v in line.split())
            else:
                data = None
                name, k, args, kwargs = _call(line)
                scratch = Asm()
                getattr(scratch, name)(*args, **kwargs)
                made = [it for it in scratch.items if not isinstance(it, tuple) and it.op[0] == name and it.op[3] == k]
                if len(made) != 1:
                    raise ValueError(f"{name}.{k} gives {len(made)} instructions")
                asm.items.append(made[0])
        except Exception as error:
            raise SyntaxError(f"line {number}: {raw.strip()!r}: {error}") from error
    return asm, info


def units(blocks):
    """Data blocks as the images hold them: address, count, values ... and a zero count at the end."""
    out = []
    for address, values in blocks:
        out += [address, len(values), *values]
    return out + [0, 0]


def image(text):
    """The bytes of the image a listing describes (what the firmware's loader takes), padded to 512 bytes."""
    asm, info = read(text)
    words = asm.assemble(base=info["base"])
    kind = info["image"]
    if kind == "SM1D":
        data = struct.pack(f"<{2 + len(words)}I", MAGIC[kind], len(words), *words)
    else:
        y = units(info["y"])
        y += [0] * (len(y) % 2)
        x = units(info["x"]) if kind == "SM1Q" else []
        data = struct.pack("<4I", MAGIC[kind], len(words), len(y), len(x))
        data += struct.pack(f"<{len(words)}I", *words) + struct.pack(f"<{len(y)}H", *y) + struct.pack(f"<{len(x)}I", *x)
    return data + bytes(-len(data) % 512)


def blocks_of(units_, mask):
    """The reverse of units(): [(address, [values])]."""
    out, at = [], 0
    while at + 2 <= len(units_) and units_[at + 1]:
        address, count = units_[at], units_[at + 1]
        out.append((address, [v & mask for v in units_[at + 2:at + 2 + count]]))
        at += 2 + count
    return out
