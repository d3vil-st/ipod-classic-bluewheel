/* SPDX-License-Identifier: GPL-3.0-or-later */
/* src/features/waveform.c's OSOS-free part on the host: NTWV parsing, bars onto screen columns, the cache's path key. */
#include <stdio.h>
#include <string.h>

#include "waveform.h"

static int failures;

#define CHECK(cond)                                                                                \
    do {                                                                                           \
        if (!(cond)) {                                                                             \
            printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);                                 \
            failures++;                                                                            \
        }                                                                                          \
    } while (0)

/* An NTWV v1 file of `bars` values (value i = values[i % count]) with half height `half`. */
static size_t make(uint8_t *out, unsigned bars, unsigned half, const uint8_t *values, unsigned count)
{
    memcpy(out, "NTWV", 4);
    out[4] = 1;
    out[5] = (uint8_t)bars;
    out[6] = (uint8_t)(bars >> 8);
    out[7] = (uint8_t)half;
    out[8] = 0x10, out[9] = 0x27, out[10] = 0, out[11] = 0; /* 10000 ms */
    for (unsigned i = 0; i < bars; i++)
        out[12 + i] = values[i % count];
    return 12 + bars;
}

static void parsing(void)
{
    uint8_t file[12 + 600];
    const uint8_t ramp[] = { 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12 };
    size_t size = make(file, 204, 12, ramp, 12);
    struct cfw_wave wave;
    CHECK(size == 216);
    CHECK(cfw_wave_parse(file, size, &wave) == 0);
    CHECK(wave.bars == 204 && wave.half == 12 && wave.values == file + 12);

    CHECK(cfw_wave_parse(file, size - 1, &wave) != 0);   /* size != 12 + bars */
    CHECK(cfw_wave_parse(file, size + 1, &wave) != 0);
    CHECK(cfw_wave_parse(file, 11, &wave) != 0);         /* shorter than the header */
    file[0] = 'X';
    CHECK(cfw_wave_parse(file, size, &wave) != 0);       /* magic */
    file[0] = 'N';
    file[4] = 2;
    CHECK(cfw_wave_parse(file, size, &wave) != 0);       /* version */
    file[4] = 1;
    file[7] = 0;
    CHECK(cfw_wave_parse(file, size, &wave) != 0);       /* half 0 */
    file[7] = 12;
    CHECK(cfw_wave_parse(file, size, &wave) == 0);

    CHECK(cfw_wave_parse(file, make(file, 0, 12, ramp, 12), &wave) != 0);          /* no bars */
    CHECK(cfw_wave_parse(file, make(file, CFW_WAVE_MAX_BARS, 12, ramp, 12), &wave) == 0);
    CHECK(cfw_wave_parse(file, make(file, CFW_WAVE_MAX_BARS + 1, 12, ramp, 12), &wave) != 0);
}

static unsigned column(const uint8_t *file, size_t size, unsigned x, unsigned width)
{
    struct cfw_wave wave;
    if (cfw_wave_parse(file, size, &wave) != 0)
        return 0;
    return cfw_wave_column(&wave, x, width, 12);
}

static void columns(void)
{
    uint8_t file[12 + 600];
    const uint8_t ramp[] = { 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12 };

    /* the default size draws each bar as it is */
    size_t size = make(file, 204, 12, ramp, 12);
    int same = 1;
    for (unsigned x = 0; x < 204; x++)
        same &= column(file, size, x, 204) == file[12 + x];
    CHECK(same);

    /* shrinking keeps the highest bar a column covers: 408 bars of 1,12,1,12... onto 204 columns are all 12 */
    const uint8_t spikes[] = { 1, 12 };
    size = make(file, 408, 12, spikes, 2);
    int high = 1;
    for (unsigned x = 0; x < 204; x++)
        high &= column(file, size, x, 204) == 12;
    CHECK(high);

    /* stretching takes the nearest bar: 102 bars onto 204 columns, each bar twice */
    size = make(file, 102, 12, ramp, 12);
    int twice = 1;
    for (unsigned x = 0; x < 204; x++)
        twice &= column(file, size, x, 204) == file[12 + x / 2];
    CHECK(twice);

    /* another half height scales to 12, rounded, at least 1 */
    const uint8_t tall[] = { 1, 2, 3, 12, 23, 24 };
    size = make(file, 204, 24, tall, 6);
    CHECK(column(file, size, 0, 204) == 1);   /* 0.5 rounds up */
    CHECK(column(file, size, 1, 204) == 1);
    CHECK(column(file, size, 2, 204) == 2);   /* 1.5 */
    CHECK(column(file, size, 3, 204) == 6);
    CHECK(column(file, size, 4, 204) == 12);  /* 11.5 */
    CHECK(column(file, size, 5, 204) == 12);
    const uint8_t small[] = { 1, 3, 6 };
    size = make(file, 204, 6, small, 3);
    CHECK(column(file, size, 0, 204) == 2 && column(file, size, 1, 204) == 6 &&
          column(file, size, 2, 204) == 12);

    /* values outside 1..half are clamped */
    const uint8_t wild[] = { 0, 13, 255 };
    size = make(file, 204, 12, wild, 3);
    CHECK(column(file, size, 0, 204) == 1);
    CHECK(column(file, size, 1, 204) == 12);
    CHECK(column(file, size, 2, 204) == 12);

    /* one bar fills every column */
    const uint8_t one[] = { 7 };
    size = make(file, 1, 12, one, 1);
    CHECK(column(file, size, 0, 204) == 7 && column(file, size, 203, 204) == 7);
}

static void keys(void)
{
    /* the database's path and the audio source's agree: separators and case folded, the last two parts only */
    uint32_t key = cfw_wave_path_key("iPod_Control\\Music\\F12\\libgpod325022.m4a");
    CHECK(key == cfw_wave_path_key("/iPod_Control/Music/F12/libgpod325022.m4a"));
    CHECK(key == cfw_wave_path_key(":iPod_Control:Music:f12:LIBGPOD325022.M4A"));
    CHECK(key == cfw_wave_path_key("F12/libgpod325022.m4a"));
    CHECK(key != cfw_wave_path_key("/iPod_Control/Music/F13/libgpod325022.m4a"));
    CHECK(key != cfw_wave_path_key("/iPod_Control/Music/F12/libgpod325023.m4a"));
    CHECK(cfw_wave_path_key("") != 0);
}

int main(void)
{
    parsing();
    columns();
    keys();
    if (failures)
        return 1;
    printf("ok\n");
    return 0;
}
