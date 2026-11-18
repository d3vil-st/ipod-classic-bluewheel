/* SPDX-License-Identifier: GPL-3.0-or-later */

#ifndef CFW_RESAMPLER_LOCK_H
#define CFW_RESAMPLER_LOCK_H

#include <stdint.h>

/* PATCH_JUMP target that replaces Apple's 0x0818c530
 * (the music channel's track-bind "set source rate" setter).
 * Delegates to 0x0818c1c8 forcing output_rate = 44100 so
 * the resampler is engaged for every non-44.1 kHz track.
 * Signature matches the native function:
 *   int(void *ctx, uint32_t fs, uint32_t bits, uint32_t ch, uint32_t flag)
 * returns 1 on success, 0 on validation failure. */
int cfw_resampler_lock_hook(void *ctx, uint32_t fs, uint32_t bits,
                            uint32_t ch, uint32_t flag);

#endif
