/* SPDX-License-Identifier: GPL-3.0-or-later */
/* src/features/waveform.c's OSOS-free part on the host: NTWV parsing, bars onto screen columns, WaveformDB v2
 * parsing (the spec's example) and the music-only media types. */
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

static void put32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)v, p[1] = (uint8_t)(v >> 8), p[2] = (uint8_t)(v >> 16), p[3] = (uint8_t)(v >> 24);
}

/* The spec's example (WaveformDB v2 §6): two 216-byte records, 496 bytes. */
static size_t example_db(uint8_t *out)
{
    static const uint8_t head[64] = {
        0x6d, 0x68, 0x77, 0x64, 0x20, 0, 0, 0, 0xf0, 0x01, 0, 0, 2, 0, 0, 0,
        2, 0, 0, 0, 0x10, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0,
        0xef, 0xcd, 0xab, 0x89, 0x67, 0x45, 0x23, 0x01, 0x40, 0, 0, 0, 0xd8, 0, 0, 0,
        0x21, 0x43, 0x65, 0x87, 0xa9, 0xcb, 0xed, 0x0f, 0x18, 0x01, 0, 0, 0xd8, 0, 0, 0,
    };
    const uint8_t three[] = { 3 }, seven[] = { 7 };
    memcpy(out, head, sizeof head);
    make(out + 0x40, 204, 12, three, 1);
    make(out + 0x118, 204, 12, seven, 1);
    put32(out + 0x40 + 8, 183840), put32(out + 0x118 + 8, 183840);
    return 496;
}

static void database(void)
{
    uint8_t db[496];
    size_t size = example_db(db);
    struct cfw_wavedb_head head;
    struct cfw_wavedb_entry entries[4];
    CHECK(cfw_wavedb_head(db, size, &head) == 0);
    CHECK(head.header == 32 && head.total == 496 && head.entries == 2 && head.entry_size == 16 &&
          head.generation == 1);
    CHECK(cfw_wavedb_index(&head, db + head.header, entries, 0, head.entries) == 0);
    CHECK(entries[0].dbid == 0x0123456789abcdefull && entries[0].offset == 0x40 && entries[0].size == 216);
    CHECK(entries[1].dbid == 0x0fedcba987654321ull && entries[1].offset == 0x118 && entries[1].size == 216);
    struct cfw_wave wave;
    CHECK(cfw_wave_parse(db + entries[1].offset, entries[1].size, &wave) == 0 && wave.values[0] == 7);

    /* an empty database: the header alone */
    uint8_t empty[32];
    memcpy(empty, db, 32);
    put32(empty + 8, 32), put32(empty + 16, 0);
    CHECK(cfw_wavedb_head(empty, sizeof empty, &head) == 0 && head.entries == 0);
    CHECK(cfw_wavedb_index(&head, empty + 32, entries, 0, head.entries) == 0);

    /* refused: another version (v1), another tag, entries that don't fit before the end, a short entry size */
    example_db(db);
    db[12] = 1;
    CHECK(cfw_wavedb_head(db, size, &head) != 0);
    example_db(db);
    db[0] = 'x';
    CHECK(cfw_wavedb_head(db, size, &head) != 0);
    example_db(db);
    put32(db + 8, 40);
    CHECK(cfw_wavedb_head(db, size, &head) != 0);
    example_db(db);
    put32(db + 20, 12);
    CHECK(cfw_wavedb_head(db, size, &head) != 0);

    /* refused: a record inside the index, past the end, or of no NTWV size */
    example_db(db);
    cfw_wavedb_head(db, size, &head);
    put32(db + 0x28, 0x30);
    CHECK(cfw_wavedb_index(&head, db + head.header, entries, 0, head.entries) != 0);
    example_db(db);
    put32(db + 0x38, 0x1f0);
    CHECK(cfw_wavedb_index(&head, db + head.header, entries, 0, head.entries) != 0);
    example_db(db);
    db[0x2c] = 12;
    CHECK(cfw_wavedb_index(&head, db + head.header, entries, 0, head.entries) != 0);

    /* piece by piece: the same entries, and the order is checked across pieces */
    example_db(db);
    cfw_wavedb_head(db, size, &head);
    memset(entries, 0, sizeof entries);
    CHECK(cfw_wavedb_index(&head, db + head.header, entries, 0, 1) == 0);
    CHECK(cfw_wavedb_index(&head, db + head.header + 16, entries, 1, 1) == 0);
    CHECK(entries[0].dbid == 0x0123456789abcdefull && entries[1].dbid == 0x0fedcba987654321ull &&
          entries[1].offset == 0x118);
    memcpy(db + 0x30, db + 0x20, 8);
    CHECK(cfw_wavedb_index(&head, db + head.header + 16, entries, 1, 1) != 0);

    /* refused: an index out of dbid order, or with one dbid twice (the firmware's lookup is a binary search) */
    example_db(db);
    memcpy(db + 0x30, db + 0x20, 8);   /* the second entry's dbid = the first's */
    CHECK(cfw_wavedb_index(&head, db + head.header, entries, 0, head.entries) != 0);
    example_db(db);
    db[0x37] = 0x00;                   /* the second dbid, 0x00edcba987654321, below the first */
    CHECK(cfw_wavedb_index(&head, db + head.header, entries, 0, head.entries) != 0);

    /* a larger entry size (a later version's extra fields) is stepped over */
    uint8_t wide[32 + 2 * 20 + 2 * 216];
    example_db(db);
    memcpy(wide, db, 32);
    put32(wide + 20, 20);
    put32(wide + 8, sizeof wide);
    for (int i = 0; i < 2; i++) {
        memset(wide + 32 + 20 * i, 0xee, 20);
        memcpy(wide + 32 + 20 * i, db + 32 + 16 * i, 16);
        put32(wide + 32 + 20 * i + 8, 72 + 216 * (uint32_t)i);
        memcpy(wide + 72 + 216 * i, db + 0x40 + 216 * i, 216);
    }
    CHECK(cfw_wavedb_head(wide, sizeof wide, &head) == 0 && cfw_wavedb_index(&head, wide + 32, entries, 0, head.entries) == 0);
    CHECK(entries[1].dbid == 0x0fedcba987654321ull && entries[1].offset == 72 + 216);
}

static void media_types(void)
{
    CHECK(cfw_wave_is_music(0x1));                 /* music */
    CHECK(!cfw_wave_is_music(0x0));                /* nothing set */
    CHECK(!cfw_wave_is_music(0x4) && !cfw_wave_is_music(0x5));  /* podcast */
    CHECK(!cfw_wave_is_music(0x8) && !cfw_wave_is_music(0x9));  /* audiobook */
    CHECK(!cfw_wave_is_music(0x20) && !cfw_wave_is_music(0x21)); /* music video */
    CHECK(!cfw_wave_is_music(0x2) && !cfw_wave_is_music(0x40));  /* movie, TV show */
    CHECK(!cfw_wave_is_music(0x200001));           /* iTunes U */
    CHECK(!cfw_wave_is_music(0x4001) && !cfw_wave_is_music(0x100001)); /* ringtone, memo */
}

int main(void)
{
    parsing();
    columns();
    database();
    media_types();
    if (failures)
        return 1;
    printf("ok\n");
    return 0;
}
