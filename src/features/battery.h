/* SPDX-License-Identifier: GPL-3.0-or-later */
/* The battery percent plugin's OSOS-free half (battery.c): the percent from
 * the battery's voltage, how it may move, and the picture. Host-tested:
 * tests/host/test_battery.c. */
#ifndef CFW_BATTERY_H
#define CFW_BATTERY_H

#include <stdint.h>

/* --- the percent ------------------------------------------------------------
 * The iPod has no gauge, only its battery's voltage: a 10-bit reading, which
 * OSOS compares with 15 thresholds for a level of 0..15 (16 steps). Between
 * two thresholds we interpolate: threshold k is half a step under OSOS's
 * level k + 1. */
#define BATTERY_THRESHOLDS 15
#define BATTERY_RAW_EMPTY  588u /* 3.4 V, under which OSOS does not start */
#define BATTERY_RAW_FULL   972u /* 4.15 V */

static inline uint32_t battery_between(uint32_t raw, uint32_t low, uint32_t high, uint32_t from,
                                       uint32_t to)
{
    if (raw <= low || high <= low)
        return from;
    return raw >= high ? to : from + (to - from) * (raw - low) / (high - low);
}

/* 0..100 from a reading in 1/16 (battery_state.average). */
static inline uint32_t battery_percent(uint32_t raw16, const uint16_t *threshold)
{
    /* in 1/30 of 100 %: threshold k is 2 k + 1 of them */
    uint32_t last = BATTERY_THRESHOLDS - 1, k = 0, units;
    while (k <= last && raw16 >= threshold[k] * 16u)
        k++;
    if (k == 0)
        units = battery_between(raw16, BATTERY_RAW_EMPTY * 16u, threshold[0] * 16u, 0, 256);
    else if (k > last)
        units = battery_between(raw16, threshold[last] * 16u, BATTERY_RAW_FULL * 16u,
                                (2 * last + 1) * 256, 30 * 256);
    else
        units = battery_between(raw16, threshold[k - 1] * 16u, threshold[k] * 16u,
                                (2 * k - 1) * 256, (2 * k + 1) * 256);
    return (units * 100 + 15 * 256) / (30 * 256);
}

/* --- how it moves -----------------------------------------------------------
 * The voltage sags while the disk or the amplifier draws current and is too
 * high on the charger, so the reading is averaged, and what is shown only
 * falls on battery and only rises on external power, a step at a time. For
 * the first minute after a start, and after the cable came out (the
 * charger's voltage goes first), it follows the average. */
#define BATTERY_READ_MS   2000u  /* between two readings */
#define BATTERY_SETTLE_MS 60000u
#define BATTERY_FALL_MS   20000u /* a percent down, at the fastest */
#define BATTERY_RISE_MS   60000u /* a percent up */

struct battery_state {
    uint32_t average;          /* of the readings, in 1/16 */
    uint32_t read_ms, step_ms; /* the last reading, the last step */
    uint32_t settle_ms;        /* since when it follows the average */
    uint8_t valid, external, settling, percent;
};

/* Whether a reading is due (each is a conversion of the power chip's). */
static inline int battery_due(const struct battery_state *s, int external, uint32_t now)
{
    return !s->valid || s->external != (external != 0) || now - s->read_ms >= BATTERY_READ_MS;
}

static inline void battery_reading(struct battery_state *s, uint32_t raw, int external, int charged,
                                   uint32_t now, const uint16_t *threshold)
{
    external = external != 0;
    int first = !s->valid, unplugged = s->valid && s->external && !external;
    if (first || unplugged) {
        s->average = raw * 16;
        s->settling = 1;
        s->settle_ms = s->step_ms = now;
    } else {
        s->average = s->average - s->average / 4 + raw * 4;
        if (external && !s->external)
            s->settling = 0, s->step_ms = now;
    }
    s->read_ms = now;
    s->external = (uint8_t)external;
    uint32_t target = battery_percent(s->average, threshold);
    if (external && target > 99)
        target = 99; /* 100 is the charger's word */
    if (first) {
        s->percent = (uint8_t)target;
        s->valid = 1;
    } else if (s->settling) {
        /* after the cable: down to the battery's own voltage, not up */
        if (target < s->percent || now - s->settle_ms < BATTERY_SETTLE_MS / 2)
            s->percent = (uint8_t)(unplugged && target > s->percent ? s->percent : target);
        s->step_ms = now;
        if (now - s->settle_ms >= BATTERY_SETTLE_MS)
            s->settling = 0;
    } else {
        uint32_t step = external ? BATTERY_RISE_MS : BATTERY_FALL_MS;
        uint32_t steps = (now - s->step_ms) / step;
        int32_t away = external ? (int32_t)target - s->percent : (int32_t)s->percent - (int32_t)target;
        if (away <= 0) {
            s->step_ms = now;
        } else if (steps) {
            if (steps > (uint32_t)away)
                steps = (uint32_t)away;
            s->percent = (uint8_t)(external ? s->percent + steps : s->percent - steps);
            s->step_ms = now;
        }
    }
    if (external && charged)
        s->percent = 100;
}

/* --- the picture ------------------------------------------------------------
 * The stock one's 26 x 13 and its colours, in a rounder shape: a body 23 x 12
 * filled up to the percent, the tip, and the number in the middle, with a bolt
 * on external power, dark on the fill's gloss and white beside it. Pixels are
 * 0xAARRGGBB, not multiplied by alpha; 0 where there is none.
 *
 * On the near-black bar (disk mode, video, the USB DAC's screen) everything is
 * flat and white, Apple's battery on the charger too: so is this one there,
 * the empty part open to the bar, and only a low one red. */
#define BATTERY_WIDTH  26
#define BATTERY_HEIGHT 13
#define BATTERY_BODY   23
#define BATTERY_ROWS   12 /* the body's; under it the white line of the bar's emboss */

/* The fill's rows 1..10, by the stock picture's 22 steps: red, orange, amber, yellow, green from the fifth on; and
 * what is beside it. */
static const uint32_t battery_fill[5][10] = {
    {0xcc6469, 0xe7a0a7, 0xe2878f, 0xe2525b, 0xe05056, 0xb52025, 0xa00400, 0xa80f0d, 0xb11615, 0xa50c08},
    {0xd47f6a, 0xf2b5a9, 0xed9e8f, 0xec7157, 0xea7255, 0xbb4121, 0xa52c00, 0xae360d, 0xb74117, 0xaa3309},
    {0xeeae4e, 0xffd49a, 0xffc679, 0xffb03d, 0xffb339, 0xe08500, 0xb16f00, 0xc17c00, 0xd38a00, 0xbb7800},
    {0xcad089, 0xf6f8c7, 0xeaedaf, 0xd9e07d, 0xd6de7b, 0xa2ab45, 0x87932a, 0x8d9b33, 0x97a53c, 0x8b982f},
    {0xa4d08a, 0xdcf8c8, 0xc9edb0, 0xa5e07f, 0xa1de7d, 0x6cab47, 0x4f932c, 0x569b35, 0x5fa53e, 0x539831}};
static const uint32_t battery_empty[10] = {0x54585b, 0x58595f, 0x606168, 0x64676d, 0x717479,
                                           0x84878c, 0x8a8c93, 0x909198, 0x9ea0a5, 0xa0a4a6};

static inline void battery_picture(uint32_t out[BATTERY_HEIGHT][BATTERY_WIDTH], uint32_t percent,
                                   int external, int dark)
{
    /* 0..9 and the bolt, 7 rows of 4 (the 1: 2) columns, the left one in bit 3 */
    static const uint8_t glyph[11][7] = {
        {6, 9, 9, 9, 9, 9, 6},   {4, 12, 4, 4, 4, 4, 4},  {6, 9, 1, 2, 4, 8, 15},
        {14, 1, 1, 6, 1, 1, 14}, {2, 6, 10, 10, 15, 2, 2}, {15, 8, 14, 1, 1, 9, 6},
        {6, 8, 8, 14, 9, 9, 6},  {15, 1, 2, 2, 4, 4, 4},  {6, 9, 9, 6, 9, 9, 6},
        {6, 9, 9, 7, 1, 1, 6},   {2, 4, 12, 14, 6, 4, 8}};
    if (percent > 100)
        percent = 100;
    uint32_t step = (percent * 22 + 50) / 100;
    if (external || step > 5)
        step = 5;
    if (step < 1)
        step = 1;
    uint32_t line = dark ? 0xffffff : 0x636364, flat = step > 2 ? 0xffffff : 0xe0452a;
    int inside = (int)(percent * (BATTERY_BODY - 2) + 50) / 100, filled = 1 + (inside ? inside : 1);
    for (int y = 0; y < BATTERY_HEIGHT; y++) {
        int outer = y == 0 || y == BATTERY_ROWS - 1, next = y == 1 || y == BATTERY_ROWS - 2;
        for (int x = 0; x < BATTERY_WIDTH; x++) {
            int side = x == 0 || x == BATTERY_BODY - 1, inner = x == 1 || x == BATTERY_BODY - 2;
            uint32_t alpha = 255, rgb = line;
            if (y == BATTERY_ROWS) {
                alpha = dark || side || x >= BATTERY_BODY ? 0 : 150;
                rgb = 0xffffff;
            } else if (x >= BATTERY_BODY) {
                alpha = x != BATTERY_BODY + 1 || y < 4 || y > 7 ? 0 : y == 4 || y == 7 ? 190 : 255;
            } else if (side && outer) {
                alpha = 0;
            } else if ((side && next) || (inner && outer)) {
                alpha = 150;
            } else if (!side && !outer && !(inner && next)) {
                rgb = x >= filled ? battery_empty[y - 1] : battery_fill[step - 1][y - 1];
                if (dark) {
                    rgb = flat;
                    alpha = x >= filled ? 0 : 255;
                }
            }
            if (dark)
                alpha = alpha * 0xcc / 255; /* as strong as Apple's there */
            out[y][x] = alpha ? alpha << 24 | rgb : 0;
        }
    }
    uint8_t text[4];
    int count = 0, width = -1;
    if (percent == 100)
        text[count++] = 1;
    if (percent >= 10)
        text[count++] = (uint8_t)(percent / 10 % 10);
    text[count++] = (uint8_t)(percent % 10);
    if (external)
        text[count++] = 10;
    for (int i = 0; i < count; i++)
        width += text[i] == 1 ? 3 : 5;
    int left = (BATTERY_BODY - width) / 2;
    uint32_t on_fill = dark ? 0xff101010 : 0xff16300a;
    for (int i = 0; i < count; i++) {
        int columns = text[i] == 1 ? 2 : 4;
        for (int y = 0; y < 7; y++)
            for (int x = 0; x < columns; x++)
                if (glyph[text[i]][y] >> (3 - x) & 1)
                    out[2 + y][left + x] = left + x < filled ? on_fill : 0xffffffff;
        left += columns + 1;
    }
}

#endif
