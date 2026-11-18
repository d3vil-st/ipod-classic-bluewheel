/* SPDX-License-Identifier: GPL-3.0-or-later */
/* CFW_EXTRA.BIN: one image for a fixed place in RAM (extra.h), read there
 * from the rsrc volume at boot (settings.S; on 1.3 src/pp/loader.c). Its first
 * instruction is the entry stub's (extra_entry.S), so the file header's
 * entry offset is 0. The file ends at __extra_load_end; the stub zeroes from
 * __extra_zero_start on, which nothing reads from the file. */

#include "extra.h"

MEMORY { window : ORIGIN = CFW_EXTRA_LOAD_ADDR, LENGTH = CFW_EXTRA_LIMIT - CFW_EXTRA_LOAD_ADDR }

__extra_start = ORIGIN(window);

ENTRY(cfw_extra_entry)
SECTIONS {
    .text : { *(.text.entry) *(.text .text.*) *(.rodata .rodata.*) } > window
    .data : { *(.data .data.*) } > window
    __extra_load_end = .;
    .bss (NOLOAD) : ALIGN(4) {
        __extra_zero_start = .;
        *(.bss .bss.* COMMON)
        . = ALIGN(4);
        __extra_zero_end = .;
    } > window
    /DISCARD/ : { *(.cfw.hook .comment .ARM.*) }
}
