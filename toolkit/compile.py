# SPDX-License-Identifier: GPL-3.0-only
"""Cross-compile and link freestanding ARM blobs (the payload and CFW_EXTRA)."""

import hashlib
import os
import shlex
import shutil
import struct
import subprocess
import tempfile
from concurrent.futures import ThreadPoolExecutor
from dataclasses import dataclass
from pathlib import Path

CFLAGS = [
    "-mthumb-interwork", "-Os", "-ffreestanding", "-fno-builtin",
    "-fno-common", "-fno-unwind-tables", "-fno-asynchronous-unwind-tables",
    "-Wall", "-Wextra", "-Werror", "-pipe",
]
CLASSIC_CPU = "arm926ej-s"  # S5L8702; the iPod Video's PP502x is an arm7tdmi (firmware.json)

# Object cache: an object is reused when the compiler, the code-generation
# flags and the preprocessed source (gcc -E -P: every header, every -D as
# used) are the same, as for most objects across sets, release steps and the
# payload's relink. -P drops the line markers, so the per-set include paths
# don't miss; nothing here is built with -g, and an object holds only its
# source's basename (part of the key). BLUEWHEEL_OBJCACHE=0 turns it off, or
# names another directory.
CACHE = os.environ.get("BLUEWHEEL_OBJCACHE",
                       str(Path(__file__).resolve().parent.parent / ".work" / "objcache"))
_compilers = {}


def _compiler_id(gcc):
    if gcc not in _compilers:
        _compilers[gcc] = run([gcc, "--version"]) + run([gcc, "-dumpmachine"])
    return _compilers[gcc]


def compile_cached(command):
    """Run one `gcc ... -c source -o obj` through the object cache."""
    if CACHE == "0":
        return run(command)
    out = command.index("-o")
    obj, source = Path(command[out + 1]), Path(command[out - 1])
    flags = command[1:out - 2]  # between gcc and "-c source"
    pre = subprocess.run([str(c) for c in [command[0], *flags, "-E", "-P", source]],
                         stdout=subprocess.PIPE, stderr=subprocess.PIPE)
    if pre.returncode:
        return run(command)  # let the real compile report it
    key = hashlib.sha256()
    for part in (_compiler_id(str(command[0])), source.name,
                 *(str(f) for f in flags if not str(f).startswith(("-I", "-D")))):
        key.update(part.encode() + b"\0")
    key.update(pre.stdout)
    entry = Path(CACHE) / key.hexdigest()[:2] / (key.hexdigest() + ".o")
    if entry.is_file():
        shutil.copyfile(entry, obj)
        return ""
    result = run(command)
    try:
        entry.parent.mkdir(parents=True, exist_ok=True)
        fd, tmp = tempfile.mkstemp(dir=entry.parent, suffix=".tmp")
        with os.fdopen(fd, "wb") as f:
            f.write(obj.read_bytes())
        os.replace(tmp, entry)  # concurrent builds may race; either copy is the same
    except OSError:
        pass  # a full disk only costs the cache
    return result


def run(command, cwd=None, stdin=None):
    """What a tool says, its messages included; if it fails, the build ends with that."""
    words = [str(word) for word in command]
    with subprocess.Popen(words, cwd=cwd, stdin=None if stdin is None else subprocess.PIPE,
                          stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True) as tool:
        said, _ = tool.communicate(stdin)
    if tool.returncode != 0:
        raise SystemExit(f"{shlex.join(words)}\nexited with {tool.returncode}:\n{said}")
    return said


def find_toolchain(prefix):
    """Absolute tool prefix, located through binutils (a ccache gcc wrapper
    directory has no objcopy)."""
    objcopy = shutil.which(prefix + "objcopy")
    if not objcopy or not shutil.which(prefix + "gcc"):
        raise SystemExit(f"{prefix}gcc / objcopy not found; pass --cross-prefix")
    return objcopy[: -len("objcopy")]


@dataclass
class Blob:
    code: bytes
    symbols: dict
    objects: list
    high: bytes = b""  # the .high section (payload.lds.S), linked at __high_start


def build(prefix, sources, linker_script, defines, includes, work, name, high=(),
          cpu=CLASSIC_CPU, thumb=True, link_symbols=None):
    """`sources` as one flat binary, laid out by `linker_script` (which goes
    through the preprocessor), and its symbols; they link in their order. C is
    Thumb, or ARM with thumb=False; .S is ARM.

    high: the sources that go into the high section whole: their objects'
    sections become .high.* (payload.lds.S). link_symbols: an ELF whose
    symbols the link may use (CFW_EXTRA calling the payload, on 1.3)."""
    gcc, objcopy = prefix + "gcc", prefix + "objcopy"
    settings = [*defines, *(f"-I{directory}" for directory in includes)]
    c_only = ["-std=c99"] if not thumb else ["-mthumb", "-std=c99"]
    objects = {}  # object -> the command that makes it
    for source in map(Path, sources):
        target = work / f"{source.name}.o"
        if target in objects:
            raise SystemExit(f"two sources named {source.name}")
        objects[target] = [gcc, f"-mcpu={cpu}", *CFLAGS, *settings,
                           *(c_only if source.suffix == ".c" else ()), "-c", source, "-o", target]
    work.mkdir(parents=True, exist_ok=True)
    with ThreadPoolExecutor() as compilers:
        for _ in compilers.map(compile_cached, objects.values()):
            pass
    for target in (work / f"{Path(source).name}.o" for source in high):
        if ".cfw.hook" in run([prefix + "objdump", "-h", target]):
            raise SystemExit(f"{target.stem}: hooks can't be declared in a high source")
        run([objcopy, "--prefix-alloc-sections=.high", target])

    script, elf = work / f"{name}.lds", work / f"{name}.elf"
    script.write_text(run([gcc, "-x", "c", "-P", "-E", *settings, linker_script]))
    linker = ["-T", script, "-Map", work / f"{name}.map"]
    if link_symbols:
        linker.append(f"--just-symbols={link_symbols}")
    run([gcc, "-nostdlib", f"-mcpu={cpu}", "-mthumb-interwork",
         *(part for word in linker for part in ("-Xlinker", word)),
         *objects, "-lgcc", "-o", elf])
    missing = run([prefix + "nm", "-u", elf]).strip()
    if missing:
        raise SystemExit(f"undefined symbols in {name}:\n{missing}")

    def flat(suffix, *sections):
        out = work / (name + suffix)
        run([objcopy, *sections, "-O", "binary", elf, out])
        return out.read_bytes()

    # Apart: .high is megabytes above the rest, and one file would have the gap.
    return Blob(code=flat(".bin", "--remove-section=.high"), symbols=symbols(prefix, elf),
                objects=list(objects), high=flat(".high.bin", "--only-section=.high"))


def symbols(prefix, elf):
    """Linked symbol values; Thumb functions keep bit 0, which nm drops."""
    table = {}
    listing = run([prefix + "readelf", "--wide", "--symbols", elf])
    # Num: Value Size Type Bind Vis Ndx Name
    for number, value, *_, index, name in filter(lambda row: len(row) == 8, map(str.split, listing.splitlines())):
        if number != "Num:" and index != "UND":
            table[name] = int(value, 16)
    return table


# --- hook records (src/core/patch.h) ------------------------------------------

RECORD = struct.Struct("<5I44s")
WORD, POINTER, CALL, JUMP, BRANCH, SETTINGS_ITEM = 1, 2, 3, 4, 5, 6
SYMBOLIC = (POINTER, CALL, JUMP, BRANCH)  # kinds that name a payload symbol
KINDS = (*SYMBOLIC, WORD, SETTINGS_ITEM)


@dataclass
class Hook:
    kind: int
    address: int
    before: bytes  # the stock bytes the site must hold
    value: int
    symbol: str


def _hook(record):
    """A record as a Hook; None if it is no such thing."""
    kind, address, first, second, value, name = record
    symbol = name.rstrip(b"\0").decode("ascii")
    if kind not in KINDS or bool(symbol) != (kind in SYMBOLIC):
        return None
    # Two words of a jump's site; a settings item (src/pp/pp.h) keeps its
    # template and after keys there.
    stock = (first, second) if kind in (JUMP, SETTINGS_ITEM) else (first,)
    return Hook(kind, address, struct.pack(f"<{len(stock)}I", *stock), value, symbol)


def hooks(prefix, objects, work):
    """The hooks the C objects declare, in link order (the linker drops their records)."""
    found = []
    for path in (path for path in objects if path.name.endswith(".c.o")):
        section = work / f"{path.name}.hooks"
        run([prefix + "objcopy", "--only-section=.cfw.hook", "-O", "binary", path, section])
        records = section.read_bytes()
        if len(records) % RECORD.size == 0:
            found += map(_hook, RECORD.iter_unpack(records))
        else:
            found.append(None)
        if None in found:
            raise SystemExit(f"{path.name}: what .cfw.hook holds is not patch.h's")
    return found
