/* SPDX-License-Identifier: GPL-3.0-or-later */
/* src/features/wavelearn.c against the tools' way of making a waveform from the levels (doubles here), fed the same
 * steps: tests/test_wavelearn_host.py builds and runs this. */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "wavelearn.h"

static int failures;
#define CHECK(cond)                                                                                \
    do {                                                                                           \
        if (!(cond)) {                                                                             \
            printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);                                 \
            failures++;                                                                            \
        }                                                                                          \
    } while (0)

#define BARS 204
#define HALF 12

/* The tools' bars from the levels (dB, one per 100 ms step). */
static void reference(const double *levels, size_t n, unsigned char *out)
{
    double pooled[BARS];
    for (unsigned b = 0; b < BARS; b++) {
        if (n >= BARS) {
            size_t from = (size_t)b * n / BARS, to = (size_t)(b + 1) * n / BARS;
            double sum = 0;
            for (size_t i = from; i < to; i++)
                sum += levels[i];
            pooled[b] = sum / (double)(to - from);
        } else {
            size_t i = (size_t)((b + 0.5) * n / BARS);
            pooled[b] = levels[i < n ? i : n - 1];
        }
    }
    double top = pooled[0];
    for (unsigned b = 1; b < BARS; b++)
        top = fmax(top, pooled[b]);
    double norm[BARS + 2];
    for (unsigned b = 0; b < BARS; b++)
        norm[b + 1] = fmin(1.0, fmax(0.0, (pooled[b] - (top - 14.0)) / 14.0));
    norm[0] = norm[1];
    norm[BARS + 1] = norm[BARS];
    for (unsigned b = 0; b < BARS; b++) {
        double smooth = 0.25 * norm[b] + 0.5 * norm[b + 1] + 0.25 * norm[b + 2];
        out[b] = (unsigned char)(1 + (int)nearbyint(smooth * (HALF - 1)));
    }
}

static double random_unit(unsigned *state)
{
    *state = *state * 1664525u + 1013904223u;
    return (double)(*state >> 8) / 16777216.0;
}

/* A track of `steps` steps of random loudness with a slow swell: fed to both, the bars compared. */
static void compare(unsigned steps, unsigned seed, unsigned *worst, unsigned *differ)
{
    const unsigned frames = 4410;
    double *mean_square = malloc(steps * sizeof *mean_square), *levels = malloc(steps * sizeof *levels);
    struct cfw_learn learn;
    cfw_learn_reset(&learn, steps * 100);
    unsigned state = seed;
    for (unsigned i = 0; i < steps; i++) {
        double db = -30.0 + 18.0 * sin(i * 6.283 / (steps / 3.0 + 1)) + 9.0 * random_unit(&state);
        unsigned long long squares = (unsigned long long)(pow(10.0, db / 10.0) * frames * 1073741824.0);
        mean_square[i] = (double)squares / frames / 1073741824.0;
        cfw_learn_step(&learn, (i + 1) * 100, squares, frames);
        double sum = 0;
        unsigned w = 0;
        for (unsigned k = 0; k < 4 && k <= i; k++, w++)
            sum += mean_square[i - k];
        double level = sum > 0 ? -0.691 + 10.0 * log10(sum / w) : -40.0;
        levels[i] = level > -40.0 ? level : -40.0;
    }
    unsigned char want[BARS];
    uint8_t record[CFW_LEARN_RECORD];
    reference(levels, steps, want);
    CHECK(cfw_learn_record(&learn, record) == 0);
    for (unsigned b = 0; b < BARS; b++) {
        unsigned d = (unsigned)abs((int)record[12 + b] - (int)want[b]);
        if (d > *worst)
            *worst = d;
        *differ += d != 0;
    }
    free(mean_square);
    free(levels);
}

int main(void)
{
    /* levels: full scale in both channels is -0.691 dB; a sixteenth of the amplitude 24.08 dB below; silence -40 */
    CHECK(abs(cfw_learn_level(2ull * 32767 * 32767 * 1000, 1000) - (int)lround((-0.691 + 10 * log10(2.0)) * 256)) <= 2);
    CHECK(abs(cfw_learn_level(1073741824ull * 1000, 1000) - (int)lround(-0.691 * 256)) <= 1);
    CHECK(abs(cfw_learn_level(1073741824ull / 256 * 1000, 1000) - (int)lround((-0.691 - 24.0824) * 256)) <= 1);
    CHECK(cfw_learn_level(0, 1000) == -40 * 256);
    CHECK(cfw_learn_level(5, 100000) == -40 * 256);
    CHECK(cfw_learn_level(1000, 0) == -40 * 256);

    /* tracks of 25 s to 20 min against the tools' formula: a bar off by one at most (a rounding edge), and few */
    unsigned worst = 0, differ = 0, bars = 0;
    static const unsigned lengths[] = { 250, 1000, 1838, 2400, 3601, 12000 };
    for (unsigned i = 0; i < sizeof lengths / sizeof *lengths; i++)
        for (unsigned seed = 1; seed <= 5; seed++, bars += BARS)
            compare(lengths[i], seed * 7919u + i, &worst, &differ);
    printf("bars %u, differ %u, worst %u\n", bars, differ, worst);
    CHECK(worst <= 1);
    CHECK(differ * 50 <= bars);

    /* the record's header */
    struct cfw_learn learn;
    uint8_t record[CFW_LEARN_RECORD], heights[BARS];
    cfw_learn_reset(&learn, 183840);
    CHECK(cfw_learn_record(&learn, record) == -1);   /* nothing heard */
    cfw_learn_heights(&learn, heights);
    CHECK(heights[0] == 0 && heights[BARS - 1] == 0);
    for (unsigned i = 0; i < 1838; i++)
        cfw_learn_step(&learn, (i + 1) * 100, 1073741824ull / 100 * 4410, 4410);
    CHECK(learn.covered == BARS);
    CHECK(cfw_learn_record(&learn, record) == 0);
    CHECK(memcmp(record, "NTWV\x01\xcc\x00\x0c\x20\xce\x02\x00", 12) == 0);
    for (unsigned b = 0; b < BARS; b++)
        CHECK(record[12 + b] == 12);   /* one loudness all through: every bar the loudest */

    /* growing: the first half heard, the rest 0; the record fills the rest from the last heard bar */
    cfw_learn_reset(&learn, 183840);
    for (unsigned i = 0; i < 919; i++)
        cfw_learn_step(&learn, (i + 1) * 100, (i < 400 ? 1073741824ull / 100 : 1073741824ull / 1000) * 4410, 4410);
    cfw_learn_heights(&learn, heights);
    CHECK(heights[0] == 12 && heights[100] >= 1 && heights[100] < 12 && heights[110] == 0 && heights[BARS - 1] == 0);
    CHECK(learn.covered > 95 && learn.covered < 110);
    CHECK(cfw_learn_record(&learn, record) == 0);
    CHECK(record[12 + BARS - 1] == record[12 + 100] && record[12] == 12);

    /* a seek: the trailing window starts again (no loud tail carried over the jump) */
    cfw_learn_reset(&learn, 183840);
    for (unsigned i = 0; i < 50; i++)
        cfw_learn_step(&learn, (i + 1) * 100, 1073741824ull * 4410, 4410);
    CHECK(learn.window == 4);
    unsigned covered = learn.covered;
    cfw_learn_step(&learn, 90000, 1073741824ull / 1000 * 4410, 4410);
    CHECK(learn.window == 0 && learn.covered == covered);   /* the jump itself is not heard */
    for (unsigned i = 1; i < CFW_LEARN_SETTLE; i++)
        cfw_learn_step(&learn, 90000 + i * 100, 1073741824ull / 1000 * 4410, 4410);
    CHECK(learn.window == 4 && learn.covered == covered);   /* playing on, not yet settled */
    cfw_learn_step(&learn, 90000 + CFW_LEARN_SETTLE * 100, 1073741824ull / 1000 * 4410, 4410);
    CHECK(learn.covered == covered + 1);                      /* settled: heard again */

    /* fast-forward as the iPod plays it: three steps of the track at its own speed, then a jump of 3 s, over and over;
       none of it is heard, nor rewinding the same way */
    cfw_learn_reset(&learn, 183840);
    cfw_learn_step(&learn, 100, 1073741824ull / 100 * 4410, 4410);
    for (unsigned at = 3100; at < 150000; at += 3300)
        for (unsigned i = 0; i < 3; i++)
            cfw_learn_step(&learn, at + i * 100, 1073741824ull * 4410, 4410);
    for (unsigned at = 150000; at > 20000; at -= 3300)
        for (unsigned i = 0; i < 3; i++)
            cfw_learn_step(&learn, at + i * 100, 1073741824ull * 4410, 4410);
    CHECK(learn.covered == 1);

    /* a short track (fewer steps than bars): every heard bar valid, the record complete */
    cfw_learn_reset(&learn, 5000);
    for (unsigned i = 0; i < 50; i++)
        cfw_learn_step(&learn, (i + 1) * 100, 1073741824ull / (10 + i) * 4410, 4410);
    CHECK(learn.covered == 50);
    CHECK(cfw_learn_record(&learn, record) == 0);
    for (unsigned b = 0; b < BARS; b++)
        CHECK(record[12 + b] >= 1 && record[12 + b] <= 12);

    /* no duration: nothing learnt */
    cfw_learn_reset(&learn, 0);
    cfw_learn_step(&learn, 100, 1000, 4410);
    CHECK(learn.covered == 0);

    if (failures)
        return 1;
    puts("ok");
    return 0;
}
