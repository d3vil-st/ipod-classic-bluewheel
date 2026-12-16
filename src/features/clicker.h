/* SPDX-License-Identifier: GPL-3.0-or-later */

#ifndef CFW_CLICKER_H
#define CFW_CLICKER_H

#include <stdint.h>

/* What the clicker plugin publishes (plugin.h publish, under its id): the
 * taps on the Clicker row so far, and the last one's state before and the
 * state it asked for (0 Both, 1 Off, 2 Speaker, 3 Headphones). */
struct cfw_clicker_state {
    uint32_t taps, from, to;
};

/* One-shot CFW boot setup. Walks the native SettingsMenu_Items ITEM
 * table to find the Clicker row, rewrites that row's SORC so its
 * destination-10 (inline value label) binding points at a CFW-owned
 * Str, and primes the Str with the label matching the stored
 * preference value. Safe to call before the resource bank is
 * installed -- in that case it short-circuits and the hook will
 * retry on the next tap. */
void cfw_clicker_init(void);

/* PATCH_JUMP target that replaces Apple's 0x081e21e4 at
 * OSOS_CLICKER_TOGGLE_ENTRY. Cycles the Clicker preference
 * 0 -> 1 -> 3 -> 0 (Off / Clicker / Both). */
void cfw_clicker_toggle_hook(void *controller);

#endif
