/* SPDX-License-Identifier: GPL-3.0-or-later */
/* A reserve in front of a track's first sound.
 *
 * What a track decodes to goes into a ring, from which OSOS's mixer takes 1,024 sample pairs at a time; where there
 * are fewer it plays those and fills up with silence. It starts with the first block, whatever its size. Apple's
 * formats have blocks of 1,024 pairs or more, but an Opus track's first is 648 once its pre-skip is off (gapless.h)
 * and a Vorbis block can have 128: the track began with 13.5 ms of sound, 8 ms of silence and then the rest (recorded
 * from the 1.1.2 iPod's headphone output; the second block came 15 ms after the first).
 *
 * So a block of ours that finds the ring empty gets RESERVE_PAIRS of silence in front of it (formats.c). A track that
 * follows another without a gap never finds it empty. */
#ifndef CFW_FORMATS_RESERVE_H
#define CFW_FORMATS_RESERVE_H

#include <stdint.h>

#define RESERVE_PAIRS 2048u           /* 43 ms at 48 kHz; the ring has 8,192 pairs at the lowest rates */
#define RESERVE_BLOCK 256u

/* OSOS's ring, as far as it is needed here: empty when both places are the same. */
struct audio_ring {
    uint32_t start, end, read, write;
};

/* Its write: sample pairs at `pcm`, with the track's time and flags (1: its first block, 2: its last). */
typedef uint32_t (*audio_ring_write)(volatile struct audio_ring *ring, uint32_t unused, const void *pcm,
                                     uint32_t pairs, uint32_t unused2, uint32_t ms, uint32_t flags, uint32_t track);

/* Whether a block of `pairs` needs the reserve in front of it. */
static inline int reserve_wanted(const volatile struct audio_ring *ring, uint32_t pairs)
{
    return pairs != 0 && ring->read == ring->write;
}

#endif
