/* SPDX-License-Identifier: GPL-3.0-or-later */
/* The stock resource lookup behind cfw_lookup: hooks.c put `b cfw_lookup`
 * over its first instruction, so run that instruction here and go on at the
 * second one. */

#include "bindings.h"

.syntax unified
.cpu arm7tdmi
.arm
.text
.balign 4

.global cfw_lookup_stock
.type cfw_lookup_stock,%function
cfw_lookup_stock:
    push {r3, r4, r5, r6, r7, lr}
    ldr pc, [pc, #-4]
    .word OSOS_RESOURCE_LOOKUP + 4
