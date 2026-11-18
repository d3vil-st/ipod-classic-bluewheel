/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * CFW_EXTRA entry stub.
 *
 * The CFW_EXTRA.BIN v1 header's entry_offset points here. The main
 * loader (src/core/settings.S:cfw_boot_test) BLXs CFW_EXTRA_LOAD_ADDR +
 * entry_offset after reading the body, flushing caches, and stamping
 * a pre-call OK sentinel. We must preserve the AAPCS
 * callee-saved register set and return via lr.
 *
 * Convention: entry is at offset 0 of the loaded body, so the linker
 * script places `.text.entry` first and the extra header's
 * entry_offset = 0.
 */

#include "osos.h"

.syntax unified
.arm
.section .text.entry, "ax", %progbits
.balign 4

.global cfw_extra_entry
.type cfw_extra_entry,%function
cfw_extra_entry:
    push {r4, r5, lr}

    /* Zero BSS. The main loader copies only the file body into RAM;
     * .bss (NOLOAD) lives past the loaded tail and arrives with
     * whatever random bytes were there. Without this the first word
     * of bt (bt.initialized) is often non-zero, so cfw_bt_load() takes
     * the "already initialised" early return and bt.power_state /
     * bt.requests stay as garbage -- Power taps hit a branch that
     * never matches POWER_OFF/ON/STARTING and nothing happens.
     * __extra_zero_start / _end are extra.lds.S's. */
    ldr r0, =__extra_zero_start
    ldr r1, =__extra_zero_end
    mov r2, #0
0:  cmp r0, r1
    strlo r2, [r0], #4
    blo 0b

    /* Hand off to the C body. */
    bl cfw_extra_main

    pop {r4, r5, pc}

.ltorg
