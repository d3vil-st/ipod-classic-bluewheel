/* SPDX-License-Identifier: GPL-3.0-or-later */
/* A float model of the DSP's Vorbis program for the host tests: a fake of the DSP's memory (x_memory,
 * y_memory) and run_list(), which carries out the operation list the decoder wrote at SM1V_Y_LIST - the channel
 * coupling and the floor in the program's own integers, then in floats the inverse MDCT with the Vorbis window and
 * overlap, 16-bit output, the moves. */
#ifndef TEST_VORBIS_MODEL_H
#define TEST_VORBIS_MODEL_H
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#define SM1V_ORDER_TABLES
#define SM1V_LEVEL_TABLE
#include "vorbis_layout.h"

static unsigned x_memory[0x2000];
static unsigned short y_memory[0x4000];
static double area[0x2000];                  /* the float program's X: the areas (addresses as the DSP's) */

static void model_fail(const char *what, long a, long b)
{
    fprintf(stderr, "FAIL: %s (%ld, %ld)\n", what, a, b);
    exit(1);
}

static double slope(int i, int n)             /* the Vorbis window's rising half over n samples */
{
    double s = sin(M_PI * (i + 0.5) / (2.0 * n));
    return sin(M_PI / 2 * s * s);
}

static double coefficient(unsigned data, const unsigned short *order, int count, int k)
{
    /* the words 2 i and 2 i + 1 hold the coefficients 2 order[i] and count - 1 - 2 order[i] */
    static int where[2][1024], have[2];
    int set = count == 1024;
    if (!have[set]) {
        for (int i = 0; i < count / 2; i++) {
            where[set][2 * order[i]] = 2 * i;
            where[set][count - 1 - 2 * order[i]] = 2 * i + 1;
        }
        have[set] = 1;
    }
    int32_t v = (int32_t)(x_memory[data + where[set][k]] << 8) >> 8;
    return (double)v;
}

/* IMDCT descriptor, data, out, 1, N, N: y[i] = sum X[k] cos(pi / N (i + 1/2 + N / 2)(k + 1/2)); the first `overlap`
 * words at out are the overlap with what the block before left there (its samples up to its three-quarter point,
 * which mirror those after it); the block's own samples follow up to its three-quarter point. */
static void op_imdct(unsigned descriptor, unsigned data, unsigned out)
{
    int count = descriptor == SM1V_DESC_SHORT ? 128 : 1024;
    int overlap = descriptor == SM1V_DESC_LONG ? 1024 : 128;
    const unsigned short *order = count == 1024 ? sm1v_order_1024 : sm1v_order_128;
    static double tables[2][8 * 1024], spectrum[1024], y[2048];
    static int made[2];
    double *cosine = tables[count == 1024];
    if (!made[count == 1024]) {
        for (int i = 0; i < 8 * count; i++)
            cosine[i] = cos(M_PI * i / (4.0 * count));
        made[count == 1024] = 1;
    }
    for (int k = 0; k < count; k++)
        spectrum[k] = coefficient(data, order, count, k);
    for (int i = 0; i < 2 * count; i++) {
        double s = 0;
        for (int k = 0; k < count; k++)
            s += spectrum[k] * cosine[(unsigned)((2 * i + 1 + count) * (2 * k + 1)) % (unsigned)(8 * count)];
        y[i] = s;
    }
    int from = (count - overlap) / 2;         /* the block's sample at out[0] */
    for (int i = 0; i < overlap / 2; i++) {
        double before = area[out + i];        /* the last block's sample here, and (mirrored) at overlap - 1 - i */
        int j = overlap - 1 - i;
        area[out + i] = before * slope(j, overlap) + y[from + i] * slope(i, overlap);
        area[out + j] = before * slope(i, overlap) + y[from + j] * slope(j, overlap);
    }
    for (int i = overlap; i < overlap / 2 + count; i++)
        area[out + i] = y[from + i];
}

static int32_t word24(unsigned v)
{
    return (int32_t)(v << 8) >> 8;
}

/* COUPLE magnitude, angle, n: Vorbis's inverse coupling of two residue arrays, in place. */
static void op_couple(unsigned magnitude, unsigned angle, unsigned n)
{
    for (unsigned i = 0; i < n; i++) {
        int32_t m = word24(x_memory[magnitude + i]), a = word24(x_memory[angle + i]), new_m, new_a;
        if (m > 0) {
            if (a > 0) { new_m = m; new_a = m - a; } else { new_a = m; new_m = m + a; }
        } else {
            if (a > 0) { new_m = m; new_a = m + a; } else { new_a = m; new_m = m - a; }
        }
        x_memory[magnitude + i] = (unsigned)new_m & 0xffffffu;
        x_memory[angle + i] = (unsigned)new_a & 0xffffffu;
    }
}

/* FLOOR residue, scatter table, segments, then per segment n, level address, base, ady, -adx, sy: per coefficient
 * residue * level >> 10 (rounded) to where the table says; then the line's step. Returns the list words it took. */
static unsigned op_floor(const unsigned short *w)
{
    unsigned residue = w[0], table = w[1], count = w[2], taken = 3, at = 0;
    /* the scatter tables are the program's data: the same order tables give them here */
    int block = table == SM1V_Y_SCATTER_LONG ? 1024 : 128;
    const unsigned short *order = block == 1024 ? sm1v_order_1024 : sm1v_order_128;
    static unsigned short where[1024];
    if (table != SM1V_Y_SCATTER_LONG && table != SM1V_Y_SCATTER_SHORT)
        model_fail("FLOOR's table", table, 0);
    for (int i = 0; i < block / 2; i++) {
        where[2 * order[i]] = (unsigned short)(2 * i);
        where[block - 1 - 2 * order[i]] = (unsigned short)(2 * i + 1);
    }
    for (unsigned k = 0; k < count; k++, taken += 6) {
        const unsigned short *s = w + taken;
        int level = s[1], base = (short)s[2], ady = s[3], minus_adx = (short)s[4], sy = (short)s[5], err = minus_adx;
        for (unsigned i = 0; i < s[0]; i++) {
            if (level < SM1V_X_LEVELS || level >= SM1V_X_LEVELS + 256)
                model_fail("a floor level outside the table", level, (long)k);
            int64_t product = (int64_t)word24(x_memory[residue++]) * (int64_t)sm1v_levels[level - SM1V_X_LEVELS];
            if (at >= (unsigned)block)
                model_fail("a floor longer than its block", (long)at, block);
            x_memory[SM1V_X_D + where[at++]] = (unsigned)((product + 512) >> 10) & 0xffffffu;
            level += base;
            err += ady;
            if (err >= 0) {
                err += minus_adx;
                level += sy;
            }
        }
    }
    if (at != (unsigned)block)
        model_fail("a floor shorter than its block", (long)at, block);
    return taken;
}

static long clip16(double v)
{
    long r = lrint(v / 64.0);
    return r > 32767 ? 32767 : r < -32768 ? -32768 : r;
}

/* The list at SM1V_Y_LIST, carried out. Returns its length. */
static int run_list(void)
{
    const unsigned short *w = y_memory + SM1V_Y_LIST;
    for (;;) {
        if (w - (y_memory + SM1V_Y_LIST) > SM1V_LIST_MAX)
            model_fail("the list has no end", 0, 0);
        switch (*w++) {
        case SM1V_OP_END:
            return (int)(w - (y_memory + SM1V_Y_LIST));
        case SM1V_OP_IMDCT:
            if (w[3] != 1 || w[4] != w[5])
                model_fail("IMDCT arguments", w[3], w[4]);
            op_imdct(w[0], w[1], w[2]);
            w += 6;
            break;
        case SM1V_OP_OUTPUT:
            for (unsigned i = 0; i < w[0]; i++) {
                y_memory[w[3] + 2 * i] = (unsigned short)clip16(area[w[1] + i]);
                y_memory[w[3] + 2 * i + 1] = (unsigned short)clip16(area[w[2] + i]);
            }
            w += 4;
            break;
        case SM1V_OP_COPY:
            for (unsigned i = 0; i < w[2]; i++)
                area[w[0] + i] = area[w[1] + i];
            w += 3;
            break;
        case SM1V_OP_YSET:
            y_memory[w[0]] = w[1];
            w += 2;
            break;
        case SM1V_OP_ZERO:
            for (unsigned i = 0; i < w[1]; i++) {
                area[w[0] + i] = 0;
                x_memory[w[0] + i] = 0;
            }
            w += 2;
            break;
        case SM1V_OP_COUPLE:
            op_couple(w[0], w[1], w[2]);
            w += 3;
            break;
        case SM1V_OP_FLOOR:
            w += op_floor(w);
            break;
        default:
            model_fail("an operation the program has not", w[-1], 0);
        }
    }
}
#endif
