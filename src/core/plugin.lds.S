/* SPDX-License-Identifier: GPL-3.0-or-later */
/* A plugin (plugin.h): one flat image linked at CFW_PLUGIN_BASE, 0 for the
 * file. toolkit/plugin.py links it a second time elsewhere to check that the
 * relocations it found are all the image needs. */

SECTIONS {
    . = CFW_PLUGIN_BASE;
    __plugin_start = .;
    .text : { *(.text*) *(.rodata*) }
    .data : { *(.data*) }
    . = ALIGN(4);
    __plugin_load_end = .;
    .bss (NOLOAD) : {
        *(.bss*) *(COMMON)
        . = ALIGN(4);
    }
    __plugin_end = .;
    /DISCARD/ : { *(.cfw.hook .comment .ARM.*) }
}
