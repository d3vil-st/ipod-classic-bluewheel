# SPDX-License-Identifier: GPL-3.0-or-later
"""Plugins: a feature as one relocatable file the core loads from the rsrc
volume at boot (src/core/plugin.h has the format, src/core/plugins.c the
loader).

A plugin's sources are compiled like the payload's and linked on their own at
address 0. The words that hold an address inside the plugin are the link's
R_ARM_ABS32 relocations (ld --emit-relocs); calls into OSOS are through
fixed addresses in literal pools and need none. A second link at another base
proves the list: the first image with its relocations applied must be the
second, byte for byte, so anything the list misses (a branch to a fixed
address, a veneer holding one) fails the build instead of the iPod.

The PATCH_* records of the sources (src/core/patch.h) go into the file: the
loader installs them at run time, where the payload's are written into the
image by the build.
"""

import struct
import zlib
from dataclasses import dataclass
from pathlib import Path

from . import compile

ROOT = Path(__file__).resolve().parent.parent
MAGIC = 0x4C505742  # 'BWPL'
FORMAT = 1
API = 1
NONE = 0xFFFFFFFF
IDS = 32
HEADER = struct.Struct("<IHH13I")
SIDECAR = 1  # header flag: a feature's debug sidecar, `parent` its feature file's crc32
SIDECAR_SUFFIX = "-debug.bwp"  # plugins/<feature>-debug.bwp
ALWAYS, DEBUG = 1, 2  # name-table flags (src/core/plugin.h CFW_PLUGIN_ALWAYS, _DEBUG)
HOOK = struct.Struct("<5I")
SUFFIX = ".bwp"
DIRECTORY = "plugins"  # on the rsrc volume
# A file of this name on the iPod's data volume (the bootloader's disk mode
# shows it) and the loader loads nothing: the way out by hand of a plugin
# that stops OSOS from starting.
SAFE_FILE = "iPod_Control/Device/NoPlugins"
# The store (src/core/plugin.h struct cfw_store): which plugins on the volume
# are switched off, and the loader's watchdog flag, in a block of the firmware
# partition Apple's bundles leave zero. All zero is "none switched off".
STORE = struct.Struct("<IHH3I")
STORE_MAGIC = 0x54535742  # 'BWST'
STORE_VERSION = 1
STORE_OFFSET, STORE_BYTES = 0x2000, 0x1000
MOVED = 0x00A00000  # the second link's base
LINK_FLAGS = ["-Wl,--emit-relocs", "-Wl,--pic-veneer"]

# ELF32 ARM relocation types.
R_NONE, R_PC24, R_ABS32, R_REL32, R_THM_CALL = 0, 1, 2, 3, 10
R_CALL, R_JUMP24, R_THM_JUMP24, R_TARGET1, R_V4BX, R_PREL31 = 28, 29, 30, 38, 40, 42
R_THM_JUMP11, R_THM_JUMP8 = 102, 103
ABSOLUTE = (R_ABS32, R_TARGET1)
RELATIVE = (R_PC24, R_REL32, R_THM_CALL, R_CALL, R_JUMP24, R_THM_JUMP24, R_PREL31,
            R_THM_JUMP11, R_THM_JUMP8)
SHN_ABS, SHT_REL, SHT_RELA, SHF_ALLOC = 0xFFF1, 9, 4, 2


@dataclass
class Plugin:
    name: str
    data: bytes        # the file
    crc: int           # the header's crc32: what a sidecar names as its parent
    image: bytes
    bss_size: int
    relocs: list       # image offsets
    hooks: list        # compile.Hook, value an image offset for the symbolic kinds
    symbols: dict      # as linked at 0
    sidecar: "Plugin" = None  # its debug sidecar, when the build made one


def relocations(elf, base, image_size):
    """The image offsets of the words a load elsewhere must move: every
    R_ARM_ABS32 of the linked ELF (ld --emit-relocs) against a symbol of the
    plugin itself. A fixed address (an absolute symbol: a #define of
    bindings.h) stays as it is; reaching one with a branch can't work from
    another base and is an error."""
    if elf[:6] != b"\x7fELF\x01\x01":
        raise SystemExit("not a little-endian ELF32 file")
    shoff, = struct.unpack_from("<I", elf, 0x20)
    shentsize, shnum = struct.unpack_from("<HH", elf, 0x2E)
    sections = [struct.unpack_from("<10I", elf, shoff + i * shentsize) for i in range(shnum)]
    found = set()
    for _, kind, _, _, offset, size, link, target, _, _ in sections:
        if kind not in (SHT_REL, SHT_RELA) or not sections[target][2] & SHF_ALLOC:
            continue  # not relocations, or those of debug information
        if kind == SHT_RELA:
            raise SystemExit("plugin: RELA relocations are not expected on ARM")
        symtab = sections[link]
        for at in range(offset, offset + size, 8):
            address, info = struct.unpack_from("<II", elf, at)
            kind, index = info & 0xFF, info >> 8
            shndx, = struct.unpack_from("<H", elf, symtab[4] + index * 16 + 14)
            where = address - base
            if kind in (R_NONE, R_V4BX):
                continue
            if index == 0:  # no symbol: a bare number (b 0x08001000)
                shndx = SHN_ABS
            elif shndx == 0:
                raise SystemExit(f"plugin: relocation at {where:#x} against an undefined symbol")
            if kind in RELATIVE:
                if shndx == SHN_ABS:
                    raise SystemExit(
                        f"plugin: a branch at {where:#x} to a fixed address; load the address "
                        "(ldr pc, =address) so the plugin runs wherever it is loaded")
                continue
            if kind not in ABSOLUTE:
                raise SystemExit(f"plugin: relocation type {kind} at {where:#x} is not handled")
            if shndx == SHN_ABS:
                continue
            if where % 4 or not 0 <= where < image_size:
                raise SystemExit(f"plugin: relocation at {where:#x} is outside the image "
                                 "or unaligned")
            found.add(where)
    return sorted(found)


def relocate(image, relocs, base):
    """`image` (linked at 0) as the loader makes it at `base`."""
    moved = bytearray(image)
    for where in relocs:
        value, = struct.unpack_from("<I", moved, where)
        struct.pack_into("<I", moved, where, (value + base) & 0xFFFFFFFF)
    return bytes(moved)


def file_hooks(hooks, symbols, image_size, name):
    """The sources' hook records as the file holds them: a symbolic one's
    value is its target's offset in the image, which must be ARM code."""
    out = []
    for hook in hooks:
        value = hook.value
        if hook.kind == compile.SETTINGS_ITEM:
            raise SystemExit(f"{name}: a settings item is not a plugin hook")
        if hook.kind in compile.SYMBOLIC:
            value = symbols.get(hook.symbol)
            if value is None:
                raise SystemExit(f"{name}: hook target {hook.symbol} is not linked")
            if value % 4 or not 0 <= value < image_size:
                raise SystemExit(f"{name}: hook target {hook.symbol} must be ARM code "
                                 "(PATCH_ARM) in the plugin")
        if hook.address % 4:
            raise SystemExit(f"{name}: unaligned hook at {hook.address:#x}")
        out.append(compile.Hook(hook.kind, hook.address, hook.before, value, hook.symbol))
    spans = sorted((h.address, h.address + len(h.before)) for h in out)
    for (_, end), (start, _) in zip(spans, spans[1:]):
        if start < end:
            raise SystemExit(f"{name}: two hooks at {start:#x}")
    return out


def pack(plugin_id, firmware, image, bss_size, relocs, hooks, symbols, parent=None):
    """The file (src/core/plugin.h). `parent`: for a feature's sidecar, the
    crc32 of the feature file it was built with."""
    if not 0 <= plugin_id < IDS:
        raise SystemExit(f"plugin id {plugin_id} is not 0..{IDS - 1}")
    if len(image) % 4 or bss_size % 4:
        raise SystemExit("plugin: image and BSS must be whole words")
    body = image + b"".join(struct.pack("<I", r) for r in relocs)
    for hook in hooks:
        before = hook.before + bytes(8 - len(hook.before))
        body += HOOK.pack(hook.kind, hook.address, *struct.unpack("<II", before), hook.value)
    entries = [symbols.get(name, NONE) for name in ("cfw_plugin_init", "cfw_plugin_ready")]
    for entry in entries:
        if entry != NONE and not entry & ~1 < len(image):
            raise SystemExit("plugin: cfw_plugin_init / cfw_plugin_ready outside the image")
    resources = symbols.get("cfw_plugin_resources", NONE)
    if resources != NONE and (resources % 4 or not resources < len(image)):
        raise SystemExit("plugin: cfw_plugin_resources outside the image or unaligned")
    header = HEADER.pack(MAGIC, FORMAT, HEADER.size, firmware, API, plugin_id, len(image),
                         bss_size, *entries, resources, len(relocs), len(hooks),
                         zlib.crc32(body), 0 if parent is None else SIDECAR, parent or 0)
    return header + body


def pack_store(disabled, flags=0):
    """The store's record with these plugins (a bitmask of their ids)
    switched off."""
    body = STORE.pack(STORE_MAGIC, STORE_VERSION, STORE.size, disabled, flags, 0)[:-4]
    return body + struct.pack("<I", zlib.crc32(body))


def seed_store(bundle, disabled):
    """Write the store into a firmware bundle (in place): what the iPod starts
    with after the flash. Nothing is written for no plugin switched off, which
    the bundle's zeros already say."""
    span = bytes(bundle[STORE_OFFSET : STORE_OFFSET + STORE_BYTES])
    if any(span):
        raise SystemExit(f"the bundle is not empty at {STORE_OFFSET:#x}, where the plugins' "
                         "store goes")
    if bundle[0x100:0x104] != b"]ih[" or struct.unpack_from("<I", bundle, 0x104)[0] < (
            STORE_OFFSET + STORE_BYTES):
        raise SystemExit("the bundle's header is not the one the plugins' store was placed by")
    if disabled:
        record = pack_store(disabled)
        bundle[STORE_OFFSET : STORE_OFFSET + len(record)] = record


def unpack(data):
    """A file's parts, for tests and tools: (header fields, image, relocs,
    hooks as (kind, address, before, before2, value))."""
    names = ("magic", "format", "header_size", "firmware", "api", "id", "image_size",
             "bss_size", "init", "ready", "resources", "reloc_count", "hook_count", "crc32",
             "flags", "parent")
    header = dict(zip(names, HEADER.unpack_from(data)))
    at = HEADER.size
    image = data[at : at + header["image_size"]]
    at += header["image_size"]
    relocs = list(struct.unpack_from(f"<{header['reloc_count']}I", data, at))
    at += 4 * header["reloc_count"]
    hooks = [HOOK.unpack_from(data, at + i * HOOK.size) for i in range(header["hook_count"])]
    if at + HOOK.size * header["hook_count"] != len(data):
        raise SystemExit("plugin: the file's length differs from its header")
    return header, image, relocs, hooks


def build(prefix, name, plugin_id, firmware, sources, defines, includes, work, parent=None):
    """Compile and link `sources` as the plugin `name`, or with `parent` (the
    feature's Plugin) as that feature's sidecar; returns a Plugin."""
    script = ROOT / "src/core/plugin.lds.S"

    def link(base, label):
        blob = compile.build(prefix, sources, script, [*defines, "-DCFW_PLUGIN=1",
                                                       f"-DCFW_PLUGIN_BASE={base:#x}"],
                             includes, work, label, link_flags=LINK_FLAGS)
        symbols = blob.symbols
        size = symbols["__plugin_load_end"] - symbols["__plugin_start"]
        if symbols["__plugin_start"] != base or len(blob.code) > size or size % 4:
            raise SystemExit(f"{name}: the image is not where its symbols say")
        return blob, blob.code + bytes(size - len(blob.code)), symbols

    blob, image, symbols = link(0, "plugin")
    relocs = relocations((work / "plugin.elf").read_bytes(), 0, len(image))
    _, moved, _ = link(MOVED, "plugin-moved")
    expected = relocate(image, relocs, MOVED)
    if expected != moved:
        at = next((i for i in range(0, min(len(moved), len(expected)), 4)
                   if expected[i : i + 4] != moved[i : i + 4]), min(len(moved), len(expected)))
        raise SystemExit(f"{name}: not relocatable: linked {MOVED:#x} higher, the word at "
                         f"{at:#x} is not what its relocations give (plugin.map)")
    bss_size = symbols["__plugin_end"] - symbols["__plugin_load_end"]
    hooks = file_hooks(compile.hooks(prefix, blob.objects, work), symbols, len(image), name)
    data = pack(plugin_id, firmware, image, bss_size, relocs, hooks, symbols,
                parent.crc if parent else None)
    return Plugin(name, data, HEADER.unpack_from(data)[13], image, bss_size, relocs, hooks,
                  symbols)


def check_sites(plugin, osos, load_offset, runtime_base):
    """Every hook's site holds in the stock osos.bin what the record expects:
    the loader's own check, made at build time."""
    for hook in plugin.hooks:
        offset = hook.address - runtime_base + load_offset
        if offset < load_offset or offset + len(hook.before) > len(osos):
            raise SystemExit(f"{plugin.name}: hook at {hook.address:#x} is outside the image")
        found = bytes(osos[offset : offset + len(hook.before)])
        if found != hook.before:
            raise SystemExit(f"{plugin.name}: hook at {hook.address:#x}: expected "
                             f"{hook.before.hex()}, image has {found.hex()}")


def check_overlaps(parts):
    """No two of `parts` ((name, hooks) pairs: the base's and each plugin's)
    patch the same word: the loader would refuse the second."""
    spans = sorted((h.address, h.address + len(h.before), name)
                   for name, hooks in parts for h in hooks)
    for (_, end, first), (start, _, second) in zip(spans, spans[1:]):
        if start < end:
            raise SystemExit(f"{first} and {second} both hook {start:#x}")
