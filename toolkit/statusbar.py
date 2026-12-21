# SPDX-License-Identifier: GPL-3.0-or-later
"""A Bluetooth slot in the status bar.

Each status-bar template is a View whose `imag` children draw a bitmap from a
SORC {model domain, property, 1}. The new slot is a copy of the Play slot
(the one reading the playback model, domain 0x7f00) with its own view ID,
anchored to Play's left edge and reading (Power model 0x8c00, 0x8c03), which
src/core/statusbar.c answers; on the near-black bar it reads 0x8c04 instead,
for flat sprites, as Apple's padlock reads 0x8c02 there and 0x8c01 on the white bars. It goes right after Play: stock blocks only
anchor to earlier ones. The icon that sat left of Play (the Hold padlock:
anchored to Play in the menu bar, to Battery past Play's column in the white
Now Playing bar) moves to the new slot's left edge:

    [ Title ...... ][Lock][BT][Play][Battery]

That is the old builds' (generate). With plugins the templates are the
statusbar plugin's (shared), which has a slot for each plugin with an icon,
SLOTS from Play leftwards, and each of those plugins has its bitmaps (icons):

    [ Title ...... ][Lock][Screen][BT][Play][Battery]
"""

import struct

from . import bitmap
from .menus import SORC, Blob, join_blocks, split_blocks, u32

# Template -> the bar it is: "white" (glossy sprites) or "dark" (flat ones).
TEMPLATES = {"StatusBarWhite_Template": "white", "NowPlaying_StatusBarWhite_Template": "white",
             "NowPlaying_StatusBar_Template": "dark"}
IMAG = int.from_bytes(b"imag", "big")
PLAYBACK = 0x7F00
POWER = 0x8C00
PROPERTIES = {"white": 0x8C03, "dark": 0x8C04}  # CFW_STATUSBAR_{,DARK_}PROPERTY, extra.h
ICONS = ("on", "connected", "missing")  # CFW_STATUSBAR_* icons, from 1
SLOTS = 2  # src/core/plugin_interfaces.h CFW_STATUS_SLOTS; slot n reads PROPERTIES + 2 n

# Word indices into an `imag` block (after its size and kind).
OFFSET, ANCHOR, ANCHOR_EDGE, SELF, SOURCE = 9, 10, 11, 12, 0x1D
LEFT_EDGE = 2
GAP = -5  # Apple's spacing between status-bar icons


def _word(block, index):
    return block.word(index * 4)


def _put(block, index, value):
    block.put(index * 4, value & 0xFFFFFFFF)


def _source(menus, sorc):
    data = menus.current("SORC", sorc)
    return data.word(12), data.word(16)


def add_slot(menus, template, view, source):
    """Insert the Bluetooth slot into one stock template (View) as an override."""
    blocks = split_blocks(menus.current("View", template))
    plays = [i for i, (kind, block) in enumerate(blocks)
             if kind == IMAG and _source(menus, _word(block, SOURCE))[0] == PLAYBACK]
    if len(plays) != 1:
        raise ValueError(f"status-bar template {template:#x} has no single Play slot")
    play = blocks[plays[0]][1]
    play_view = _word(play, SELF)

    def signed(value):
        return value - (1 << 32) if value & 0x80000000 else value

    def left_of_play(block):
        if _word(block, ANCHOR_EDGE) != LEFT_EDGE or block is play:
            return False
        if _word(block, ANCHOR) == play_view:
            return True
        return (_word(block, ANCHOR) == _word(play, ANCHOR) and
                signed(_word(block, OFFSET)) < signed(_word(play, OFFSET)))

    for kind, block in blocks:
        if kind == IMAG and left_of_play(block):
            _put(block, ANCHOR, view)
            _put(block, OFFSET, GAP)
    slot = Blob(play)
    _put(slot, OFFSET, GAP)
    _put(slot, ANCHOR, play_view)
    _put(slot, ANCHOR_EDGE, LEFT_EDGE)
    _put(slot, SELF, view)
    _put(slot, SOURCE, source)
    blocks.insert(plays[0] + 1, (IMAG, slot))
    menus.replace("View", template, join_blocks(blocks))


def bar_sources(menus, slot=0):
    """A slot's sources by bar: what it reads on the white ones and the dark one."""
    sources = {}
    for bar, prop in PROPERTIES.items():
        sources[bar] = menus.allocate()
        menus.add("SORC", sources[bar],
                  join_blocks([(SORC, struct.pack("<III", POWER, prop + 2 * slot, 1))]))
    return sources


def shared(menus):
    """The statusbar plugin's templates: the stock ones with every slot. The
    outer ones first, as each goes right next to Play and moves what was there."""
    for slot in reversed(range(SLOTS)):
        sources = bar_sources(menus, slot)
        view = menus.allocate()
        for name, bar in TEMPLATES.items():
            add_slot(menus, menus.native(name), view, sources[bar])


def icons(menus, files, out):
    """A plugin's status-bar bitmaps: `files` maps each icon's name to a PNG;
    writes statusbar_ui.h with their IDs, CFW_STATUSBAR_<NAME>_BMAP."""
    ids = {}
    for name, path in files.items():
        width, height, rgba = bitmap.read_png(path)
        rid = menus.allocate()
        menus.add("IMAG", rid, u32(rid))  # stock IMAGs hold their own ID
        menus.add("BMap", rid, bitmap.bmap_bgra(width, height, rgba))
        ids[name] = rid
    lines = ["#ifndef STATUSBAR_UI_GENERATED_H", "#define STATUSBAR_UI_GENERATED_H", ""]
    lines += [f"#define CFW_STATUSBAR_{name.upper().replace('-', '_')}_BMAP {rid:#x}u"
              for name, rid in ids.items()]
    (out / "statusbar_ui.h").write_text("\n".join(lines + ["", "#endif", ""]))


def slots(menus):
    """The slot in our own copies of the templates (the USB DAC screen's grey
    bar, menus.py splash). By itself, for a plugin that has such copies and
    is not the statusbar plugin: the stock templates are that plugin's, and
    its hook answers the slot's property wherever the slot is; while Bluetooth
    is not loaded the slot is empty, as it is with Bluetooth off.
    Returns the slot's view ID and its sources by bar."""
    sources = bar_sources(menus)
    view = menus.allocate()
    for copy, name in menus.statusbar_copies.items():
        add_slot(menus, copy, view, sources[TEMPLATES[name]])
    return view, sources


def generate(menus, files, out):
    """An old build's: the bitmaps, the sources and the template overrides.
    `files` maps each of ICONS, and "dark-" + each, to a PNG."""
    icons(menus, {name: files[name] for name in ICONS + tuple("dark-" + i for i in ICONS)}, out)
    view, sources = slots(menus)
    for name, bar in TEMPLATES.items():
        add_slot(menus, menus.native(name), view, sources[bar])
