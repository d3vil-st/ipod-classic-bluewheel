/* SPDX-License-Identifier: GPL-3.0-or-later */
/* A track's waveform learnt from its own playback: see wavelearn.h. No OSOS in here (tests/host/test_wavelearn.c). */
#include "wavelearn.h"

#define FLOOR_Q8   (-40 * 256)
#define WINDOW_Q8  (14 * 256)

/* log2 of v (not 0), 16 fraction bits. */
static int32_t log2_q16(uint64_t v)
{
    int top = 63;
    while (!(v >> top))
        top--;
    /* the mantissa in [1, 2) with 31 fraction bits, then a bit of the fraction per squaring */
    uint64_t m = top >= 31 ? v >> (top - 31) : v << (31 - top);
    uint32_t fraction = 0;
    for (int i = 0; i < 16; i++) {
        m = (m * m) >> 31;
        fraction <<= 1;
        if (m >> 32) {
            fraction |= 1;
            m >>= 1;
        }
    }
    return (int32_t)(((uint32_t)top << 16) | fraction);
}

int32_t cfw_learn_level(uint64_t squares, uint32_t frames)
{
    if (!squares || !frames)
        return FLOOR_Q8;
    /* log2(mean square / 2^30) * 10 log10(2) - 0.691 */
    int64_t log2 = (int64_t)log2_q16(squares) - log2_q16(frames) - (30 << 16);
    int32_t level = (int32_t)((log2 * 197283) >> 24) - 177;   /* 3.0103 and 0.691, 8 fraction bits */
    return level < FLOOR_Q8 ? FLOOR_Q8 : level;
}

void cfw_learn_reset(struct cfw_learn *learn, uint32_t duration_ms)
{
    learn->duration_ms = duration_ms;
    learn->steps = duration_ms / CFW_LEARN_STEP_MS;
    learn->window = 0;
    learn->last_step = 0;
    learn->run = CFW_LEARN_SETTLE;   /* a track's start plays on: settled */
    learn->covered = 0;
    for (unsigned b = 0; b < CFW_LEARN_BARS; b++) {
        learn->level[b] = 0;
        learn->count[b] = 0;
    }
}

/* The bar step `step` of `steps` belongs to, as the tools pool them: bar b has steps [b * steps / bars,
 * (b + 1) * steps / bars). */
static unsigned bar_of(uint32_t step, uint32_t steps)
{
    uint32_t bar = (uint32_t)((uint64_t)step * CFW_LEARN_BARS / steps);
    if (bar + 1 < CFW_LEARN_BARS && (uint64_t)(bar + 1) * steps / CFW_LEARN_BARS <= step)
        bar++;
    return bar < CFW_LEARN_BARS ? bar : CFW_LEARN_BARS - 1;
}

void cfw_learn_step(struct cfw_learn *learn, uint32_t position_ms, uint64_t squares, uint32_t frames)
{
    if (!learn->steps || !frames)
        return;
    uint32_t middle = CFW_LEARN_STEP_MS / 2;   /* of the step that ends here */
    uint32_t step = position_ms >= middle ? (position_ms - middle) / CFW_LEARN_STEP_MS : 0;
    if (step >= learn->steps)
        step = learn->steps - 1;
    if (learn->covered && step != learn->last_step + 1 && step != learn->last_step) {
        /* a seek, or fast-forward or rewind (whose bits of audio stand for seconds each): not the track as it
           plays. Nothing heard; the trailing window starts again where playing goes on. */
        learn->window = 0;
        learn->last_step = step;
        learn->run = 0;
        return;
    }
    if (step != learn->last_step && learn->run < CFW_LEARN_SETTLE)
        learn->run++;
    learn->last_step = step;
    for (unsigned i = 3; i > 0; i--) {
        learn->squares[i] = learn->squares[i - 1];
        learn->frames[i] = learn->frames[i - 1];
    }
    learn->squares[0] = squares;
    learn->frames[0] = frames;
    if (learn->window < 4)
        learn->window++;
    uint64_t sum = 0;
    uint32_t count = 0;
    for (unsigned i = 0; i < learn->window; i++) {
        sum += learn->squares[i];
        count += learn->frames[i];
    }
    if (learn->run < CFW_LEARN_SETTLE)
        return;   /* not yet played on long enough after a jump: maybe fast-forward's next bit */
    unsigned bar = bar_of(step, learn->steps);
    if (learn->count[bar] == 0xffff)
        return;
    if (!learn->count[bar])
        learn->covered++;
    learn->level[bar] += cfw_learn_level(sum, count);
    learn->count[bar]++;
}

/* The bars' values from their pooled levels; a bar with no step takes `missing`'s way out: 0 (the growing bar), or
 * its nearest heard neighbour's level (the record). 0 when no bar was heard. */
static int values(const struct cfw_learn *learn, int fill, uint8_t *bars)
{
    if (!learn->covered)
        return 0;
    int32_t pooled[CFW_LEARN_BARS];
    int32_t top = FLOOR_Q8 * 2;
    for (unsigned b = 0; b < CFW_LEARN_BARS; b++) {
        if (!learn->count[b])
            continue;
        pooled[b] = learn->level[b] / (int32_t)learn->count[b];
        if (pooled[b] > top)
            top = pooled[b];
    }
    /* bars never heard: the nearest heard one's level, the earlier one of two as near */
    uint8_t heard[CFW_LEARN_BARS];
    for (unsigned b = 0; b < CFW_LEARN_BARS; b++)
        heard[b] = learn->count[b] != 0;
    if (fill) {
        for (unsigned b = 0; b < CFW_LEARN_BARS; b++) {
            if (learn->count[b])
                continue;
            for (unsigned away = 1; away < CFW_LEARN_BARS; away++) {
                if (b >= away && learn->count[b - away]) {
                    pooled[b] = learn->level[b - away] / (int32_t)learn->count[b - away];
                    break;
                }
                if (b + away < CFW_LEARN_BARS && learn->count[b + away]) {
                    pooled[b] = learn->level[b + away] / (int32_t)learn->count[b + away];
                    break;
                }
            }
            heard[b] = 1;
        }
    }
    /* the loudest bar's window below it to 0..1 (12 fraction bits) */
    int32_t bottom = top - WINDOW_Q8;
    int32_t norm[CFW_LEARN_BARS];
    for (unsigned b = 0; b < CFW_LEARN_BARS; b++) {
        int32_t n = heard[b] ? (pooled[b] - bottom) * 4096 / WINDOW_Q8 : 0;
        norm[b] = n < 0 ? 0 : n > 4096 ? 4096 : n;
    }
    /* [1/4 1/2 1/4], a missing neighbour counting as the bar itself; then 1..half, a half rounding to even */
    for (unsigned b = 0; b < CFW_LEARN_BARS; b++) {
        if (!heard[b]) {
            bars[b] = 0;
            continue;
        }
        int32_t before = b > 0 && heard[b - 1] ? norm[b - 1] : norm[b];
        int32_t after = b + 1 < CFW_LEARN_BARS && heard[b + 1] ? norm[b + 1] : norm[b];
        uint32_t scaled = (uint32_t)(before + 2 * norm[b] + after) * (CFW_LEARN_HALF - 1);   /* 14 fraction bits */
        uint32_t whole = scaled >> 14, part = scaled & 0x3fff;
        if (part > 0x2000 || (part == 0x2000 && (whole & 1)))
            whole++;
        bars[b] = (uint8_t)(1 + whole);
    }
    return 1;
}

void cfw_learn_heights(const struct cfw_learn *learn, uint8_t *bars)
{
    if (!values(learn, 0, bars))
        for (unsigned b = 0; b < CFW_LEARN_BARS; b++)
            bars[b] = 0;
}

int cfw_learn_record(const struct cfw_learn *learn, uint8_t *record)
{
    if (!values(learn, 1, record + 12))
        return -1;
    record[0] = 'N', record[1] = 'T', record[2] = 'W', record[3] = 'V';
    record[4] = 1;
    record[5] = (uint8_t)(CFW_LEARN_BARS & 0xff), record[6] = (uint8_t)(CFW_LEARN_BARS >> 8);
    record[7] = (uint8_t)CFW_LEARN_HALF;
    for (unsigned i = 0; i < 4; i++)
        record[8 + i] = (uint8_t)(learn->duration_ms >> (8 * i));
    return 0;
}
