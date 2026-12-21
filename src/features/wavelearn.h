/* SPDX-License-Identifier: GPL-3.0-or-later */
/* A track's waveform learnt from its own playback (wavelearn.c): the loudness of what goes out, pooled into the bars of
 * an NTWV record the way the tools that fill the iPod make one from the file: the momentary loudness (the mean square
 * of a trailing 400 ms, in dB) of each 100 ms step, a bar the mean of its steps, the loudest bar's 14 dB below it
 * scaled to 1..half, lightly smoothed. Not K-weighted, as the tools' is: bass counts a little more here. */
#ifndef CFW_WAVELEARN_H
#define CFW_WAVELEARN_H
#include <stdint.h>

#define CFW_LEARN_BARS      204u
#define CFW_LEARN_HALF      12u
#define CFW_LEARN_STEP_MS   100u
#define CFW_LEARN_RECORD    (12u + CFW_LEARN_BARS)   /* an NTWV record's bytes */
/* Steps of playing on after a jump before one counts: fast-forward and rewind play bits of the track at its own
 * speed between their jumps, each well under this. */
#define CFW_LEARN_SETTLE    8u

struct cfw_learn {
    uint32_t duration_ms, steps;        /* the track; its 100 ms steps */
    /* the trailing 400 ms: the last four steps' sums of squares and frames, and the step they end at */
    uint64_t squares[4];
    uint32_t frames[4];
    uint32_t window, last_step;
    uint32_t run;                       /* steps played on since the last jump (from the start: settled) */
    /* per bar: the sum of its steps' levels (dB, 8 fraction bits) and their number */
    int32_t level[CFW_LEARN_BARS];
    uint16_t count[CFW_LEARN_BARS];
    uint16_t covered;                   /* bars with a step */
};

/* Start a track of `duration_ms`. */
void cfw_learn_reset(struct cfw_learn *learn, uint32_t duration_ms);

/* One step of about 100 ms that ends at `position_ms` of the track: the sum of the squares of its 16-bit samples (all
 * channels) and its frames. Steps come in playing order; a step that is not the last one or the next (a seek, or
 * fast-forward or rewind) counts for nothing and starts the trailing window again, and so do the steps after it until
 * CFW_LEARN_SETTLE have played on without another jump. */
void cfw_learn_step(struct cfw_learn *learn, uint32_t position_ms, uint64_t squares, uint32_t frames);

/* A level in dB with 8 fraction bits from a sum of squares of 16-bit samples over `frames` frames: the tools'
 * -0.691 + 10 log10(mean square), full scale = 1, not below -40 dB. */
int32_t cfw_learn_level(uint64_t squares, uint32_t frames);

/* The bars so far, for the bar that grows while the track plays: 1..CFW_LEARN_HALF, 0 where nothing was heard yet. */
void cfw_learn_heights(const struct cfw_learn *learn, uint8_t *bars);

/* The finished NTWV record into `record` (CFW_LEARN_RECORD bytes), bars never heard taken from their nearest heard
 * neighbour: 0, or -1 when nothing was heard. */
int cfw_learn_record(const struct cfw_learn *learn, uint8_t *record);

#endif
