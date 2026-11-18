/* SPDX-License-Identifier: GPL-3.0-or-later */
/* The FLAC wrapper's (flac_media.c) media-file slots it does not implement:
 * slot N calls Apple's file (the wrapper's word +4) at its own slot N with
 * every argument as given, so whatever a slot takes passes through. */

.text
.arm
.align 2

.macro forward slot
.global cfw_flac_forward_\slot
.type cfw_flac_forward_\slot,%function
cfw_flac_forward_\slot:
    ldr r0, [r0, #4]
    ldr ip, [r0]
    ldr ip, [ip, #(\slot * 4)]
    bx ip
.size cfw_flac_forward_\slot, . - cfw_flac_forward_\slot
.endm

forward 1
forward 3
forward 5
forward 6
forward 8
forward 10
forward 11
forward 13
forward 15
forward 16
forward 17
forward 18
forward 19
forward 20
forward 21
forward 22
forward 23
