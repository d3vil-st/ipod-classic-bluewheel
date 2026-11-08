/* SPDX-License-Identifier: GPL-3.0-only */
/* The parts of Rockbox's codeclib.h / platform.h / system.h that
 * libffmpegFLAC uses, for a freestanding build (payload and host tests).
 * Undefined CPU_* / CONFIG_CPU keep the decoder on its portable C paths. */
#ifndef CFW_FLAC_CODECLIB_H
#define CFW_FLAC_CODECLIB_H

#include <stddef.h>
#include <stdint.h>

#define ICODE_ATTR
#define ICONST_ATTR
#define IBSS_ATTR
#define UNUSED_ATTR __attribute__((unused))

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
