/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * CFW_EXTRA entry stub on 1.3, src/bt/extra_entry.S's counterpart.
 *
 * Offset 0 of the body (the v1 header's entry_offset is 0): a branch over
 * one word, the address the body ends at, then the Classic stub's work:
 * zero the BSS
 * (it lies past the loaded bytes) and call cfw_extra_main, keeping the
 * AAPCS callee-saved registers. 1.3's file read reports no end of file
 * (it returns whole pieces past it), so the loader (src/pp/loader.c) reads
 * the first piece, then up to that end.
 */

.syntax unified
.arm
.section .text.entry, "ax", %progbits
.balign 4

.global cfw_extra_entry
.type cfw_extra_entry,%function
cfw_extra_entry:
    b 1f
    .word __extra_load_end
1:  push {r4, lr}
    ldr r0, =__extra_zero_start
    ldr r1, =__extra_zero_end
    mov r2, #0
0:  cmp r0, r1
    strlo r2, [r0], #4
    blo 0b
    bl cfw_extra_main
    pop {r4, pc}

.ltorg
