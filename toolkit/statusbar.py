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

# Word indices into an `imag` block (after its size and kind).
OFFSET, ANCHOR, ANCHOR_EDGE, SELF, SOURCE = 9, 10, 11, 12, 0x1D
LEFT_EDGE = 2
GAP = -5  # Apple's spacing between status-bar icons


def _word(block, index):
    return block.word(index * 4)


def _put(block, index, value):
    block.put(index * 4, value & 0xFFFFFFFF)


def _source(menus, sorc):
    data = menus.bank.get("SORC", sorc)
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


def slots(menus):
    """The slot in our own copies of the templates (the USB DAC screen's grey
    bar, menus.py splash). By itself, for a plugin that has such copies and
    is not the Bluetooth plugin: the stock templates and the sprites are that
    plugin's, and its hook answers the slot's property wherever the slot is;
    while it is not loaded the slot is empty, as it is with Bluetooth off.
    Returns the slot's view ID and its sources by bar."""
    sources = {}
    for bar, prop in PROPERTIES.items():
        sources[bar] = menus.allocate()
        menus.add("SORC", sources[bar], join_blocks([(SORC, struct.pack("<III", POWER, prop, 1))]))
    view = menus.allocate()
    for copy, name in menus.statusbar_copies.items():
        add_slot(menus, copy, view, sources[TEMPLATES[name]])
    return view, sources


def generate(menus, icons, out):
    """Bitmaps, the sources and the template overrides; writes statusbar_ui.h
    with the bitmap IDs. `icons` maps each of ICONS, and "dark-" + each, to a
    PNG."""
    ids = {}
    for name in ICONS + tuple("dark-" + icon for icon in ICONS):
        width, height, rgba = bitmap.read_png(icons[name])
        rid = menus.allocate()
        menus.add("IMAG", rid, u32(rid))  # stock IMAGs hold their own ID
        menus.add("BMap", rid, bitmap.bmap_bgra(width, height, rgba))
        ids[name] = rid
    view, sources = slots(menus)
    for name, bar in TEMPLATES.items():
        add_slot(menus, menus.native(name), view, sources[bar])
    lines = ["#ifndef STATUSBAR_UI_GENERATED_H", "#define STATUSBAR_UI_GENERATED_H", ""]
    lines += [f"#define CFW_STATUSBAR_{name.upper().replace('-', '_')}_BMAP {rid:#x}u"
              for name, rid in ids.items()]
    (out / "statusbar_ui.h").write_text("\n".join(lines + ["", "#endif", ""]))
