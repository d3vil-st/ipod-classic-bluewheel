/* SPDX-License-Identifier: GPL-3.0-or-later */
/* void cfw_cache_flush(void): what was written as data runs as code (a
 * plugin's image, a patched site): write the data cache out and drop the
 * instruction cache, as the CFW_EXTRA loader does (settings.S). */

.syntax unified
.cpu arm926ej-s
.arm
.text
.balign 4

.global cfw_cache_flush
.type cfw_cache_flush,%function
cfw_cache_flush:
0:  mrc p15, 0, r15, c7, c14, 3      @ test, clean and invalidate the data cache
    bne 0b
    mov r0, #0
    mcr p15, 0, r0, c7, c10, 4       @ drain the write buffer
    mcr p15, 0, r0, c7, c5, 0        @ invalidate the instruction cache
    bx lr
