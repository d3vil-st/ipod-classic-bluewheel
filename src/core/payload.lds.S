/* SPDX-License-Identifier: GPL-3.0-or-later */
/* The payload runs where it sits in the file: OSOS's start-up relocator
 * copies the body flat to 0x08000000, so a zero gap inside Apple's image
 * (layout.h) is RAM nothing else uses. toolkit/image.py checks the gap is
 * zero in stock.
 *
 * With CFW_HIGH_BASE (build.py), the menu resources go to a second "high"
 * section above Apple's BSS instead. toolkit/image.py appends it to the file
 * and lengthens the relocator's last copy so it lands there before any OSOS
 * code runs. Whole objects
 * can go there too: build.py renames their sections .high.* (a profile's
 * high_sources). Their .bss lands in .high.bss after it, which the relocator
 * does not copy and nothing zeroes: its users initialise it themselves. */

#include "layout.h"
#include "bindings.h"

MEMORY {
    gap  : ORIGIN = CFW_PAYLOAD_BASE, LENGTH = CFW_PAYLOAD_BYTES
#ifdef CFW_HIGH_BASE
    high : ORIGIN = CFW_HIGH_BASE, LENGTH = 16M /* build.py makes the room it takes */
#endif
}

/* For toolkit/image.py and toolkit/recipe.py: the gap, and how addresses and
 * osos.bin offsets go together. */
__payload_start = ORIGIN(gap);
__payload_limit = ORIGIN(gap) + LENGTH(gap);
__payload_file_offset = CFW_PAYLOAD_FILE_OFFSET;
__osos_load_offset = OSOS_LOAD_OFFSET;

ENTRY(__payload_start)
SECTIONS {
    .text : {
        *(.text .text.*)
#ifdef CFW_HIGH_BASE
        *(EXCLUDE_FILE(*ui_resources.c.o) .rodata EXCLUDE_FILE(*ui_resources.c.o) .rodata.*)
#else
        *(.rodata .rodata.*)
#endif
    } > gap
    .data : { *(.data .data.*) } > gap
    /* Zero in the file already, as the gap is. */
    .bss (NOLOAD) : ALIGN(4) { *(.bss .bss.* COMMON) . = ALIGN(4); } > gap
    __payload_end = .;
#ifdef CFW_HIGH_BASE
    .high : {
        __high_start = .;
        *ui_resources.c.o(.rodata .rodata.*)
        *(.high.text* .high.rodata* .high.data*)
        . = ALIGN(4);
        __high_end = .;
    } > high
    .high.bss (NOLOAD) : { *(.high.bss*) . = ALIGN(4); __high_bss_end = .; } > high
#endif
    /DISCARD/ : { *(.cfw.hook .comment .ARM.*) }
}
