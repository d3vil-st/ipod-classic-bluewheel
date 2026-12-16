/* SPDX-License-Identifier: GPL-3.0-or-later */
/* src/features/waveform.c's OSOS-free part on the host: NTWV parsing, bars onto screen columns, the path key,
 * WaveformDB parsing and the paths of its files. */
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

/* A WaveformDB: the given data files (number, slot size) and entries (path key, file number, slot). */
static size_t make_db(uint8_t *out, unsigned files, const unsigned (*file)[2], unsigned entries,
                      const unsigned (*entry)[3])
{
    size_t at = 64;
    memset(out, 0, 64);
    memcpy(out, "mhwd", 4);
    out[4] = 64;
    out[12] = 1;
    out[16] = (uint8_t)files;
    out[20] = (uint8_t)entries;
    out[24] = 7;
    for (unsigned i = 0; i < files; i++, at += 16) {
        memset(out + at, 0, 16);
        memcpy(out + at, "mhwf", 4);
        out[at + 4] = 16;
        out[at + 8] = (uint8_t)file[i][0];
        out[at + 12] = (uint8_t)file[i][1];
        out[at + 13] = (uint8_t)(file[i][1] >> 8);
    }
    for (unsigned i = 0; i < entries; i++, at += 32) {
        memset(out + at, 0, 32);
        memcpy(out + at, "mhwi", 4);
        out[at + 4] = 32;
        out[at + 8] = (uint8_t)(i + 1); /* dbid */
        for (int b = 0; b < 4; b++)
            out[at + 16 + b] = (uint8_t)(entry[i][0] >> (8 * b));
        out[at + 20] = (uint8_t)entry[i][1];
        for (int b = 0; b < 4; b++)
            out[at + 24 + b] = (uint8_t)(entry[i][2] >> (8 * b));
    }
    out[8] = (uint8_t)at;
    out[9] = (uint8_t)(at >> 8);
    return at;
}

static void database(void)
{
    /* the spec's example, byte for byte: one data file (W1, 216-byte slots), one entry */
    static const uint8_t example[112] = {
        0x6d, 0x68, 0x77, 0x64, 0x40, 0, 0, 0, 0x70, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0,
        [64] = 0x6d, 0x68, 0x77, 0x66, 0x10, 0, 0, 0, 1, 0, 0, 0, 0xd8, 0, 0, 0,
        [80] = 0x6d, 0x68, 0x77, 0x69, 0x20, 0, 0, 0, 0xef, 0xcd, 0xab, 0x89, 0x67, 0x45, 0x23, 0x01,
        0x88, 0xac, 0xc4, 0x0b, 1, 0, 0, 0, 0, 0, 0, 0,
    };
    struct cfw_wavedb_head head;
    struct cfw_wavedb_file files[CFW_WAVEDB_MAX_FILES];
    struct cfw_wavedb_entry entries[8];
    uint32_t file_count = 0;
    CHECK(cfw_wavedb_head(example, sizeof example, &head) == 0);
    CHECK(head.total == 112 && head.files == 1 && head.entries == 1 && head.generation == 1);
    CHECK(cfw_wavedb_parse(example, sizeof example, files, &file_count, entries) == 1);
    CHECK(file_count == 1 && files[0].number == 1 && files[0].slot_size == 216);
    CHECK(entries[0].key == cfw_wave_path_key("/iPod_Control/Music/F12/libgpod325022.m4a"));
    CHECK(entries[0].key == 0x0bc4ac88 && entries[0].slot == 0 && entries[0].file == 1);
    CHECK(entries[0].dbid == 0x0123456789abcdefull);

    /* two data files (after a compaction W3 and another size in W2), an entry pointing at no listed file */
    uint8_t db[64 + 2 * 16 + 4 * 32];
    const unsigned file[2][2] = { { 3, 216 }, { 2, 112 } };
    const unsigned entry[4][3] = { { 0x11, 3, 0 }, { 0x22, 2, 5 }, { 0x33, 9, 1 }, { 0x44, 3, 300 } };
    size_t size = make_db(db, 2, file, 4, entry);
    CHECK(cfw_wavedb_parse(db, size, files, &file_count, entries) == 3);
    CHECK(file_count == 2 && files[1].number == 2 && files[1].slot_size == 112);
    CHECK(entries[1].key == 0x22 && entries[1].file == 2 && entries[1].slot == 5 && entries[1].dbid == 2);
    CHECK(entries[2].key == 0x44 && entries[2].slot == 300);

    /* an empty database still lists its data file */
    CHECK(cfw_wavedb_parse(db, make_db(db, 1, file, 0, entry), files, &file_count, entries) == 0);

    /* refused: size other than total, wrong tag, version, no data file, a chunk that runs past the end */
    size = make_db(db, 2, file, 4, entry);
    CHECK(cfw_wavedb_parse(db, size - 1, files, &file_count, entries) == -1);
    db[64] = 'X';
    CHECK(cfw_wavedb_parse(db, size, files, &file_count, entries) == -1);
    size = make_db(db, 2, file, 4, entry);
    db[12] = 2;
    CHECK(cfw_wavedb_head(db, size, &head) != 0);
    size = make_db(db, 0, file, 0, entry);
    CHECK(cfw_wavedb_head(db, size, &head) != 0);
    size = make_db(db, 2, file, 4, entry);
    db[64 + 32 + 3 * 32 + 4] = 64; /* the last entry claims 64 bytes */
    CHECK(cfw_wavedb_parse(db, size, files, &file_count, entries) == -1);
    db[0] = 'x';
    CHECK(cfw_wavedb_head(db, size, &head) != 0);
}

static void paths(void)
{
    char out[64];
    CHECK(cfw_wave_db_path("/iPod_Control/Music/F12/x.m4a", "WaveformDB", out, sizeof out) &&
          strcmp(out, "/iPod_Control/Waveforms/WaveformDB") == 0);
    CHECK(cfw_wave_db_path("iPod_Control\\Music\\F01\\ABCD.mp3", "W1.wvd", out, sizeof out) &&
          strcmp(out, "iPod_Control\\Waveforms\\W1.wvd") == 0);
    CHECK(cfw_wave_db_path(":iPod_Control:Music:F01:ABCD.mp3", "W12.wvd", out, sizeof out) &&
          strcmp(out, ":iPod_Control:Waveforms:W12.wvd") == 0);
    CHECK(!cfw_wave_db_path("F01/ABCD.mp3", "WaveformDB", out, sizeof out));        /* too few parts */
    CHECK(!cfw_wave_db_path("/iPod_Control/Music/F12/x.m4a", "WaveformDB", out, 20)); /* no room */
}

int main(void)
{
    parsing();
    columns();
    keys();
    database();
    paths();
    if (failures)
        return 1;
    printf("ok\n");
    return 0;
}
