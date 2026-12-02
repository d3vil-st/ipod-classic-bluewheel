# SPDX-License-Identifier: GPL-3.0-or-later
"""What the generators share: loop shapes, the one-word ALU's shift codes, memory images."""

# one-word ALU codes on one operand (the shift count in the instruction)
SHL_SAT, SAR, SAR_RND = 0x01, 0x03, 0x04
STATUS = 0xFD94                               # OSOS's status word, where its memory map shows it to the DSP


def loop(A, name, body, slots, counter=1, flag=4):
    """body ; counter - 1 ; back while > 0, the two `slots` instructions in the branch's delay slots."""
    A.label(name)
    body()
    A.cnt(counter, flag)
    A.brc(flag, name, slots=False)
    n = len(A.items)
    slots()
    assert len(A.items) - n == 2, name


def quads(A, name, first, one, one_slots, four, four_slots):
    """A loop over the count in the list's next word, four elements a pass: `one` / `one_slots` is the pass for one
    element (the count's remainder comes first), `four` / `four_slots` the pass for four. Uses r1, r4, r5, a1, c4."""
    A.by(1, 3, sel=5)
    A.ldi(5, 3)
    A.and_(5, 1, 5)
    A.tst(4, 5, 4)
    A.brs(4, name + "_q", slots=False)
    A.lsr(4, 1, 2)
    A.ar(1, 5)
    first()
    loop(A, name + "_r", one, one_slots)
    A.label(name + "_q")
    first()
    A.tst(4, 4, 4)
    A.brs(4, name + "_e", slots=False)
    A.ar(1, 4)
    A.nop()
    loop(A, name, four, four_slots)
    A.label(name + "_e")


def flat(tables):
    """{address: [words]} as {address: word}."""
    return {a + i: v for a, vals in (tables or {}).items() for i, v in enumerate(vals)}


def runs(memory, mask=0xFFFF):
    """{address: word} as the data blocks of a listing: [(address, [words])], one per run of addresses."""
    out, addrs, i = [], sorted(memory), 0
    while i < len(addrs):
        j = i
        while j + 1 < len(addrs) and addrs[j + 1] == addrs[j] + 1:
            j += 1
        out.append((addrs[i], [memory[a] & mask for a in addrs[i:j + 1]]))
        i = j + 1
    return out
