# SPDX-License-Identifier: GPL-3.0-or-later
"""1.1.2 add-on: 2.0.4's PATA LBA48 path, for disks above 128 GiB.

1.1.2's PATA driver keeps IDENTIFY words 60-61 as the capacity and sends
every DMA transfer as 28-bit READ/WRITE DMA. 2.0.4 falls back to words
100-101 and uses READ/WRITE DMA EXT on LBA48 drives. The fix copies 2.0.4's
read and write bodies (from the user's own plaintext 2.0.4 osos.bin) over
the larger 1.1.2 ones, relinks their calls, and hooks the IDENTIFY load with
a small capacity thunk. The repository holds no firmware bytes, only
addresses.
"""

import hashlib
import struct

from .image import arm_bl

DONOR_LOAD = 0x07FF4928  # 2.0.4 runtime address = osos.bin offset + DONOR_LOAD

# (2.0.4 body, bytes incl. literal pool, 1.1.2 slot). Both 1.1.2 slots are
# larger; intra-body branches and literal loads keep their offsets, so only
# the calls need relinking.
BODIES = (
    (0x08361610, 0x1E0, 0x08326360),  # PATA read, vtable 0x08911c78
    (0x08361FE0, 0x1E4, 0x08326D48),  # PATA write, vtable 0x08911c7c
)

# Calls in the 2.0.4 bodies: (2.0.4 address, condition, 1.1.2 target).
CALLS = {
    0x08361658: (0xE, 0x0808D400), 0x083616C4: (0xE, 0x080B2D5C),
    0x08361704: (0xE, 0x0806D780), 0x08361720: (0xE, 0x083265F4),
    0x08361740: (0xE, 0x0806D750), 0x08361760: (0xE, 0x08326558),
    0x08361790: (0xE, 0x0806E878), 0x083617AC: (0xE, 0x0805A6F4),
    0x083617C0: (0xE, 0x0809FBF0), 0x08362028: (0xE, 0x0808D400),
    0x08362094: (0xE, 0x080B2D5C), 0x083620D4: (0xE, 0x0806D780),
    0x083620F0: (0xE, 0x083265F4), 0x08362110: (0xE, 0x0806D750),
    0x08362130: (0xE, 0x08326558), 0x08362164: (0xE, 0x0806E878),
    0x08362180: (0xE, 0x0805A6F4), 0x08362194: (0xE, 0x083262F0),
}

IDENTIFY_LOAD = 0x08325FD4  # 1.1.2 ldr r2, [r1, #0x78]: IDENTIFY words 60-61
DONOR_FALLBACK = 0x0836127C  # 2.0.4 cmn r2, #0xf0000001 ; ldreq r2, [r1, #0xc8]
THUNK = 0x08326540  # first word past the copied read body
BX_LR = 0xE12FFF1E


def describe(donor, donor_pin):
    """The patch as data for wheelhouse's recipe (toolkit/recipe.py): the
    addresses above and the sha256 of each 2.0.4 slice it copies, so the
    applier can check the slices it decrypts itself. No firmware bytes."""

    def piece(address, size):
        data = donor[address - DONOR_LOAD : address - DONOR_LOAD + size]
        return {"source": address, "size": size, "sha256": hashlib.sha256(data).hexdigest()}

    return {
        "donor": {"firmware": "2.0.4", "osos_sha256": donor_pin["sha256"], "load": DONOR_LOAD},
        "bodies": [dict(piece(source, size), slot=slot) for source, size, slot in BODIES],
        "calls": [{"site": site, "condition": condition, "target": target}
                  for site, (condition, target) in sorted(CALLS.items())],
        "identify_load": IDENTIFY_LOAD,
        "fallback": piece(DONOR_FALLBACK, 8),
        "thunk": THUNK,
        "bx_lr": BX_LR,
    }


def apply(image, donor):
    """Write the patch into `image` (a 1.1.2 Image) from the 2.0.4 osos.bin bytes."""

    def take(address, size):
        return donor[address - DONOR_LOAD : address - DONOR_LOAD + size]

    def word(value):
        return struct.pack("<I", value)

    for source, size, slot in BODIES:
        body = bytearray(take(source, size))
        for site, (condition, target) in CALLS.items():
            if source <= site < source + size:
                at = site - source
                body[at : at + 4] = word(arm_bl(slot + at, target, condition))
        image.write(image.offset(slot), bytes(body))
    # Thunk: words 60-61; if 0x0FFFFFFF, words 100-101. The hooked load's lr
    # is overwritten by `ldrh lr, [r1, #2]` three instructions later and the
    # flags are reset by `tst r2, #4` before any conditional instruction.
    load = image.original[image.offset(IDENTIFY_LOAD) : image.offset(IDENTIFY_LOAD) + 4]
    image.write(image.offset(THUNK), load + take(DONOR_FALLBACK, 8) + word(BX_LR))
    image.write(image.offset(IDENTIFY_LOAD), word(arm_bl(IDENTIFY_LOAD, THUNK)))
