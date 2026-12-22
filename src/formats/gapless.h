/* SPDX-License-Identifier: GPL-3.0-or-later */
/* A track's own samples and nothing else: Opus starts with its pre-skip (the decoder's warm-up, never meant to be
 * heard), the Vorbis program with a moment of silence, and both end inside their last packet, which was filled up.
 *
 * OSOS leaves such samples out of its own formats itself: for every packet it takes from the DSP it compares, in the
 * player's context, the sample pairs so far with a count to skip and with the track's length, and drops what is
 * outside to the pair (all of a packet, if need be). It has the numbers from the iTunes database or the file and has
 * the comparison off for a track without them, such as ours. Our hook runs for every packet before that comparison
 * (formats.c) and puts in the numbers the source gives. Host-tested against a model of OSOS's code
 * (tests/host/test_opus_source.c). The context is set up anew for every track, so no other gets ours. */
#ifndef CFW_FORMATS_GAPLESS_H
#define CFW_FORMATS_GAPLESS_H

#include <stdint.h>
#include "source_ogg.h"

/* The player's context (OSOS_SM1_CONTEXT; 2.0.4's packet function 0x22006180, the same code in 2.0.5 and 1.1.2). */
#define GAPLESS_POSITION 0x08u   /* pairs from the DSP before this packet, as OSOS counts them */
#define GAPLESS_ON       0x28u   /* byte: compare */
#define GAPLESS_LENGTH   0x38u   /* the track's pairs */
#define GAPLESS_START    0x7cu   /* the position of the first pair to be heard */
#define GAPLESS_PLAYED   0x84u   /* pairs heard before this packet */
#define GAPLESS_RESYNC   0x88u   /* the packet at which OSOS counts again from the track's end (MP3); 0: none */
#define GAPLESS_NO_END   0x8cu   /* byte: no end until then */

static inline uint32_t gapless_word(const uint8_t *p)
{
    return p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

/* `packet`: one of the Ogg source's, with its prefix. */
static inline void gapless_packet(uint8_t *context, const uint8_t *packet)
{
    volatile uint32_t *position = (volatile uint32_t *)(void *)(context + GAPLESS_POSITION);
    uint32_t total = gapless_word(packet + SM1OPUS_TOTAL);
    if (!total)
        return;
    if (packet[4] & SM1OPUS_FRESH)
        *(volatile uint32_t *)(void *)(context + GAPLESS_START) = *position + gapless_word(packet + SM1OPUS_SKIP);
    *(volatile uint32_t *)(void *)(context + GAPLESS_LENGTH) = total;
    *(volatile uint32_t *)(void *)(context + GAPLESS_PLAYED) = gapless_word(packet + SM1OPUS_PLAYED);
    *(volatile uint32_t *)(void *)(context + GAPLESS_RESYNC) = 0;
    context[GAPLESS_NO_END] = 0;
    context[GAPLESS_ON] = 1;
}

#endif
