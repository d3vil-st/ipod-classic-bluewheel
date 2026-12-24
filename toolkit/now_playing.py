# SPDX-License-Identifier: GPL-3.0-or-later
"""The format badge's place on Now Playing (src/features/badge.c).

The song's column is one View: title, artist, album, stars and "1 of 13",
each an element at x 159 with its own y and a SORC {playback model 0x7f00,
property}. The badge is one more, a copy of the image element that shows
shuffle, at the column's left under "1 of 13", which reads a property OSOS
does not have and the plugin answers with a bitmap it paints."""

from .resource import join_blocks, patched, split_blocks

TEMPLATE = "NowPlaying_Song_Template"
PLAYBACK = 0x7F00
PROPERTY = 0x7F60  # Apple's end at 0x7f28
SHUFFLE, COUNT = 0x7F16, 0x7F11  # shuffle's image, "1 of 13"
IMAG, TEXT = int.from_bytes(b"imag", "big"), int.from_bytes(b"text", "big")
TOP = 166
# Word indices into an element (after its size and kind).
LEFT, SIDE, Y, ANCHOR, SELF, SOURCE, TEXT_SOURCE = 0, 2, 3, 10, 12, 0x1D, 0x19


def _reads(menus, kind, block, prop):
    """Whether an image or a text reads this property of the playback model."""
    index = {IMAG: SOURCE, TEXT: TEXT_SOURCE}.get(kind)
    source = block.word(index * 4) if index is not None else 0
    if not source:
        return False
    data = menus.current("SORC", source)
    return (data.word(12), data.word(16)) == (PLAYBACK, prop)


def badge(menus, out):
    """The element in the stock template and its source, and
    now_playing_ui.h with the property."""
    template = menus.native(TEMPLATE)
    blocks = split_blocks(menus.current("View", template))
    if not any(_reads(menus, kind, block, COUNT) for kind, block in blocks):
        raise ValueError(f"{TEMPLATE} {template:#x} is not the song's column")
    shuffle = [block for kind, block in blocks if _reads(menus, kind, block, SHUFFLE)]
    if len(shuffle) != 1:
        raise ValueError(f"{TEMPLATE} {template:#x} has no single shuffle image")
    source, view = menus.bind(PLAYBACK, PROPERTY), menus.allocate()
    element = patched(shuffle[0], {LEFT * 4: 159, SIDE * 4: 0, Y * 4: TOP, ANCHOR * 4: 0,
                                   SELF * 4: view, SOURCE * 4: source})
    menus.replace("View", template, join_blocks([*blocks, (IMAG, element)]))
    (out / "now_playing_ui.h").write_text("\n".join([
        "#ifndef NOW_PLAYING_UI_GENERATED_H", "#define NOW_PLAYING_UI_GENERATED_H", "",
        f"#define CFW_BADGE_PROPERTY {PROPERTY:#x}u", "", "#endif", ""]))
