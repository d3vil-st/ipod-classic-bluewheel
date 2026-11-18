/* SPDX-License-Identifier: GPL-3.0-or-later */
/* The parts of Rockbox's codeclib.h / platform.h / system.h / config.h that
 * libffmpegFLAC uses, for a freestanding build (payload and host tests).
 * On the iPod (S5L8702, an ARM926EJ-S: ARMv5TE) the decoder takes Rockbox's
 * ARM paths, arm.S included, as Rockbox's own ipod6g build does; the host
 * tests build the portable C, and tests/test_flac_arm.py runs the ARM build
 * against it. No USE_IRAM: everything runs from SDRAM. */
#ifndef CFW_FLAC_CODECLIB_H
#define CFW_FLAC_CODECLIB_H

#include "config.h"

#include <stddef.h>
#include <stdint.h>

#define ICODE_ATTR
#define ICONST_ATTR
#define IBSS_ATTR
#define UNUSED_ATTR __attribute__((unused))
#define NO_INLINE __attribute__((noinline))

static inline uint16_t swap16(uint16_t value)
{
    return (uint16_t)((value >> 8) | (value << 8));
}

static inline uint32_t swap32(uint32_t value)
{
    return ((uint32_t)swap16(value) << 16) | swap16(value >> 16);
}

/* Index of the highest set bit; av_log2(0) == 0 as in Rockbox. */
static inline int av_log2(uint32_t value)
{
    return 31 - __builtin_clz(value | 1);
}

#endif
