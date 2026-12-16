# SPDX-License-Identifier: GPL-3.0-or-later
"""Cross-compile and link freestanding ARM blobs (the payload and CFW_EXTRA)."""

import hashlib
import json
import os
import shlex
import shutil
import struct
import subprocess
from . import cache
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
# source's basename (part of the key). The cache is the user's, shared by
# every checkout (toolkit/cache.py: $BLUEWHEEL_CACHE/objcache);
# BLUEWHEEL_OBJCACHE=0 turns it off, or names another directory.
#
# Direct lookups skip even the preprocessor on a hit (ccache's direct mode):
# a manifest keyed by the compiler, the flags but -D (-I too), the source's
# bytes and the headers in each include directory holds results, each with
# the files the preprocessor read (gcc -MD) and their sha256, the -D macros
# the source used (gcc -dU) and their values, and the object. All of them as
# now: that object. A set's other -D (its other features, its layout) don't
# miss an object that doesn't use them. A set's own work directory (.work/<fw>/<name>,
# its generated headers) is written as "<set>" in both, and the checkout's
# own files as "<root>", so sets and checkouts (a worktree, an installer's
# submodule) share manifests; every dependency's sha256 is still checked.
# Listing the include directories' headers in the key keeps a header that
# would shadow a recorded one from being missed.
ROOT = Path(__file__).resolve().parent.parent
ROOT_PREFIX = str(ROOT) + os.sep

_cache_root = cache.root()
CACHE = os.environ.get("BLUEWHEEL_OBJCACHE",
                       str(_cache_root / "objcache") if _cache_root else "0")
WORK = str(cache.work_dir()) + os.sep
_compilers = {}
_file_hashes = {}


def _compiler_id(gcc):
    if gcc not in _compilers:
        _compilers[gcc] = run([gcc, "--version"]) + run([gcc, "-dumpmachine"])
    return _compilers[gcc]


def _set_dir(obj):
    """.work/<fw>/<name> of the set `obj` is built for, or None."""
    path = str(Path(obj).resolve())
    if not path.startswith(WORK):
        return None
    parts = path[len(WORK):].split(os.sep)
    return WORK + os.sep.join(parts[:2]) if len(parts) > 2 else None


def _portable(path, set_dir):
    path = str(path)
    if set_dir and path.startswith(set_dir + os.sep):
        return "<set>" + path[len(set_dir):]
    if path.startswith(ROOT_PREFIX):
        return "<root>" + os.sep + path[len(ROOT_PREFIX):]
    return path


def _local(path, set_dir):
    if path.startswith("<set>"):
        return set_dir + path[len("<set>"):]
    if path.startswith("<root>"):
        return str(ROOT) + path[len("<root>"):]
    return path


def _file_sha256(path):
    try:
        stat = os.stat(path)
    except OSError:
        return None
    key = (path, stat.st_size, stat.st_mtime_ns)
    if key not in _file_hashes:
        with open(path, "rb") as f:
            _file_hashes[key] = hashlib.sha256(f.read()).hexdigest()
    return _file_hashes[key]


_store = cache.store


# A direct-mode manifest keeps this many results (newest first): one per
# combination of the used macros' values and the headers' contents seen.
DIRECT_ENTRIES = 32


def _defines(flags):
    """The command line's -D macros: name -> value ("1" for -DNAME)."""
    out = {}
    for flag in map(str, flags):
        if flag.startswith("-D"):
            name, _, value = flag[2:].partition("=")
            out[name] = value if _ else "1"
    return out


def _direct_key(gcc, flags, source, set_dir):
    """The direct-mode key: compiler, source, include directories (with the
    headers in each) and the flags but -D. The -D macros a source uses are
    matched per manifest entry (compile_cached), so a set's other feature
    macros don't make every object miss."""
    key = hashlib.sha256(b"direct-v2\0")
    parts = [_compiler_id(gcc), _portable(source, set_dir), _file_sha256(str(source)) or ""]
    for flag in flags:
        flag = str(flag)
        if flag.startswith("-I"):
            directory = flag[2:]
            headers = sorted(n for n in os.listdir(directory) if n.endswith(".h")) \
                if os.path.isdir(directory) else []
            parts += ["-I" + _portable(directory, set_dir), *headers]
        elif not flag.startswith("-D"):
            parts.append(flag)
    for part in parts:
        key.update(part.encode() + b"\0")
    return key.hexdigest()


def _used_macros(preprocessed):
    """The macros a source expanded or tested (gcc -dU's #define / #undef
    lines in the preprocessed output)."""
    used = set()
    for line in preprocessed.splitlines():
        if line.startswith((b"#define ", b"#undef ")):
            name = line.split(None, 2)[1].split(b"(", 1)[0]
            used.add(name.decode())
    return used


def compile_cached(command):
    """Run one `gcc ... -c source -o obj` through the object cache."""
    if CACHE == "0":
        return run(command)
    out = command.index("-o")
    obj, source = Path(command[out + 1]), Path(command[out - 1]).resolve()
    flags = command[1:out - 2]  # between gcc and "-c source"
    gcc = str(command[0])
    set_dir = _set_dir(obj)
    defines = _defines(flags)
    direct = Path(CACHE) / "direct" / (_direct_key(gcc, flags, source, set_dir) + ".json")
    try:
        entries = json.loads(direct.read_text())["entries"]
    except (OSError, ValueError, KeyError, TypeError):
        entries = []
    for found in entries:
        try:
            entry = Path(CACHE) / found["object"][:2] / (found["object"] + ".o")
            if (all(defines.get(n) == v for n, v in found["macros"].items())
                    and all(_file_sha256(_local(p, set_dir)) == h for p, h in found["deps"])
                    and entry.is_file()):
                shutil.copyfile(entry, obj)
                return ""
        except (OSError, KeyError, TypeError, AttributeError):
            continue

    depfile = obj.with_name(obj.name + ".d")
    pre = subprocess.run([str(c) for c in [gcc, *flags, "-E", "-P", "-dU", "-MD", "-MF", depfile,
                                           "-MT", "x", source]],
                         stdout=subprocess.PIPE, stderr=subprocess.PIPE)
    if pre.returncode:
        return run(command)  # let the real compile report it
    key = hashlib.sha256()
    for part in (_compiler_id(gcc), source.name,
                 *(str(f) for f in flags if not str(f).startswith(("-I", "-D")))):
        key.update(part.encode() + b"\0")
    key.update(pre.stdout)  # the used macros' values included (-dU)
    name = key.hexdigest()
    entry = Path(CACHE) / name[:2] / (name + ".o")
    if entry.is_file():
        shutil.copyfile(entry, obj)
        result = ""
    else:
        result = run(command)
        _store(entry, obj.read_bytes())
    try:
        deps = depfile.read_text().replace("\\\n", " ").split(":", 1)[1].split()
        listed = [str(Path(d).resolve()) for d in deps]
        hashes = [_file_sha256(d) for d in listed]
        if all(hashes):
            # The used macros as the command line had them (None: not on it,
            # so a later -D of it misses); the rest of the -D are irrelevant.
            macros = {n: defines.get(n) for n in sorted(_used_macros(pre.stdout))}
            new = {"object": name, "macros": macros,
                   "deps": [[_portable(d, set_dir), h] for d, h in zip(listed, hashes)]}
            kept = [e for e in entries if e != new][: DIRECT_ENTRIES - 1]
            _store(direct, json.dumps({"entries": [new, *kept]}).encode())
    except (OSError, IndexError):
        pass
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
          cpu=CLASSIC_CPU, thumb=True, link_symbols=None, link_flags=()):
    """`sources` as one flat binary, laid out by `linker_script` (which goes
    through the preprocessor), and its symbols; they link in their order. C is
    Thumb, or ARM with thumb=False; .S is ARM.

    high: the sources that go into the high section whole: their objects'
    sections become .high.* (payload.lds.S). link_symbols: an ELF whose
    symbols the link may use (CFW_EXTRA calling the payload, on 1.3).
    link_flags: more for the link (a plugin's, toolkit/plugin.py)."""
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
    # build.py's batch workers (build_every_set) each compile a set at a time:
    # they set $BLUEWHEEL_COMPILE_THREADS to their share of the CPUs, or a
    # batch would run as many compilers as workers times CPUs.
    limit = int(os.environ.get("BLUEWHEEL_COMPILE_THREADS") or 0)
    with ThreadPoolExecutor(limit or None) as compilers:
        for _ in compilers.map(compile_cached, objects.values()):
            pass
    for target in (work / f"{Path(source).name}.o" for source in high):
        if ".cfw.hook" in _elf_sections(target.read_bytes()):
            raise SystemExit(f"{target.stem}: hooks can't be declared in a high source")
        _prefix_high(prefix, target)

    script, elf = work / f"{name}.lds", work / f"{name}.elf"
    script.write_text(run([gcc, "-x", "c", "-P", "-E", *settings, linker_script]))
    linker = ["-T", script, "-Map", work / f"{name}.map"]
    if link_symbols:
        linker.append(f"--just-symbols={link_symbols}")
    run([gcc, "-nostdlib", f"-mcpu={cpu}", "-mthumb-interwork",
         *(part for word in linker for part in ("-Xlinker", word)), *link_flags,
         *objects, "-lgcc", "-o", elf])
    if _elf_undefined(elf.read_bytes()):
        raise SystemExit(f"undefined symbols in {name}:\n" + run([prefix + "nm", "-u", elf]).strip())

    def flat(suffix, *sections):
        out = work / (name + suffix)
        run([objcopy, *sections, "-O", "binary", elf, out])
        return out.read_bytes()

    # Apart: .high is megabytes above the rest, and one file would have the gap.
    return Blob(code=flat(".bin", "--remove-section=.high"), symbols=symbols(prefix, elf),
                objects=list(objects), high=flat(".high.bin", "--only-section=.high"))


def symbols(prefix, elf):
    """Linked symbol values; Thumb functions keep bit 0 (readelf -sW's named,
    defined symbols, in table order, read here without a process)."""
    table = {}
    for name, value, shndx in _elf_symbols(Path(elf).read_bytes()):
        if name and shndx != 0:
            table[name] = value
    return table


# --- ELF32 (little-endian) reading, in place of a binutils process each ------

def _elf_sections(data):
    """name -> (offset, size, type) of a little-endian ELF32 file's sections."""
    if data[:6] != b"\x7fELF\x01\x01":
        raise SystemExit("not a little-endian ELF32 file")
    shoff, = struct.unpack_from("<I", data, 0x20)
    shentsize, shnum, shstrndx = struct.unpack_from("<HHH", data, 0x2E)
    headers = [struct.unpack_from("<10I", data, shoff + i * shentsize) for i in range(shnum)]
    strtab = headers[shstrndx]
    names = data[strtab[4] : strtab[4] + strtab[5]]
    out = {}
    for h in headers:
        name = names[h[0] : names.index(b"\0", h[0])].decode()
        out.setdefault(name, (h[4], h[5], h[1]))
    return out


def _elf_symbols(data):
    """(name, value, section index) of each .symtab entry, in order."""
    sections = _elf_sections(data)
    if ".symtab" not in sections:
        return []
    offset, size, _ = sections[".symtab"]
    stroff, strsize, _ = sections[".strtab"]
    strtab = data[stroff : stroff + strsize]
    out = []
    for at in range(offset, offset + size, 16):
        name, value, _, _, _, shndx = struct.unpack_from("<IIIBBH", data, at)
        out.append((strtab[name : strtab.index(b"\0", name)].decode(), value, shndx))
    return out


def _elf_undefined(data):
    """Whether a linked ELF has undefined symbols (as nm -u lists them)."""
    return any(name and shndx == 0 for name, _, shndx in _elf_symbols(data))


def _elf_section_bytes(data, name):
    """A section's bytes as objcopy -O binary -j <name> writes them: empty
    when absent or without contents (NOBITS)."""
    offset, size, kind = _elf_sections(data).get(name, (0, 0, 8))
    return b"" if kind == 8 else data[offset : offset + size]


def _prefix_high(prefix, obj):
    """objcopy --prefix-alloc-sections=.high on obj, through the object cache:
    a cached object's prefixed copy is the same every time."""
    data = obj.read_bytes()
    if CACHE == "0":
        run([prefix + "objcopy", "--prefix-alloc-sections=.high", obj])
        return
    key = hashlib.sha256(b"prefix-high\0" + _compiler_id(prefix + "gcc").encode() + b"\0" + data)
    entry = Path(CACHE) / "high" / (key.hexdigest() + ".o")
    if entry.is_file():
        shutil.copyfile(entry, obj)
        return
    run([prefix + "objcopy", "--prefix-alloc-sections=.high", obj])
    _store(entry, obj.read_bytes())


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
        records = _elf_section_bytes(path.read_bytes(), ".cfw.hook")
        if len(records) % RECORD.size == 0:
            found += map(_hook, RECORD.iter_unpack(records))
        else:
            found.append(None)
        if None in found:
            raise SystemExit(f"{path.name}: what .cfw.hook holds is not patch.h's")
    return found
