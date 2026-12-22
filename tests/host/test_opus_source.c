/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Host driver for src/formats/source_ogg.c: calls the source's vtable slots the way OSOS's track loader does, over a
 * fake of Apple's buffered file stream.
 *
 *   test_opus_source FILE PACKETS [SEEK_MS ...]
 *
 * PACKETS is the stream's audio packets, each as a 32-bit length and its bytes (20 ms each). Reads the whole track,
 * checking every packet record and trailer against PACKETS; then each SEEK_MS: the packets from where it lands must
 * be the stream's, beginning at or before the time and less than two seconds before it. Every packet carries the
 * same speed (SM1OPUS_SPEED_MASK: the DSP's clock, pace.h). Prints "ok <packets> <duration_ms> <speed>", or the
 * failed check, and exits 1. */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "fake_stream.h"
#include "gapless.h"
#include "source_ogg.h"

typedef void (*delete_fn)(void *);
typedef int (*open_fn)(void *, const char *);
typedef int (*seek_fn)(void *, uint32_t);
typedef int (*read_fn)(void *, uint8_t *, int32_t, int, const uint8_t *);
typedef int (*format_fn)(void *, uint8_t *);

#define SLOT(object, index, type) ((type)(*(void *const *const *)(object))[index])
#define BUFFER_BYTES 0x20000

static uint8_t **packets;
static uint32_t *sizes, count;
static int speed = -1;            /* the packets' speed bits (-1: none seen yet) */

static void fail(const char *what, uint32_t a, uint32_t b)
{
    printf("%s (%u, %u)\n", what, a, b);
    exit(1);
}

/* --- OSOS's side of the playback without gaps: what its packet function does with the player's context for each
 * packet (2.0.4 0x22006180), and our hook in its place in it (gapless.h). */
static uint32_t osos[0x100 / 4];
#define OSOS(offset) osos[(offset) / 4]
static uint32_t heard;               /* pairs since the start or the seek */
static uint32_t track_pairs;         /* the file's own: its last page's granule position less the pre-skip */
static uint32_t last_page_pairs;     /* and where its last page begins */

/* `first`: the player starts here (a track, a seek), at `ms`. `pairs`: what the DSP gives for the packet. */
static void osos_packet(int first, uint32_t ms, uint32_t rate, uint32_t frames, const uint8_t *packet, uint32_t pairs)
{
    uint8_t *context = (uint8_t *)osos;
    if (first) {
        uint32_t position = ((uint32_t)((uint64_t)ms * rate / 1000) + frames - 1) / frames * frames;
        OSOS(GAPLESS_POSITION) = position;
        if (context[GAPLESS_ON]) {
            uint32_t start = OSOS(GAPLESS_START), played = position <= start ? 0 : position - start;
            OSOS(GAPLESS_PLAYED) = played > OSOS(GAPLESS_LENGTH) ? OSOS(GAPLESS_LENGTH) : played;
        }
        heard = 0;
    }
    gapless_packet(context, packet);             /* our hook, in the packet's hand-over to the DSP */
    uint32_t out = pairs;
    if (context[GAPLESS_ON]) {
        if (OSOS(GAPLESS_POSITION) < OSOS(GAPLESS_START)) {
            uint32_t skip = OSOS(GAPLESS_START) - OSOS(GAPLESS_POSITION);
            out = skip < out ? out - skip : 0;
        }
        OSOS(GAPLESS_PLAYED) += out;
        if (OSOS(GAPLESS_PLAYED) > OSOS(GAPLESS_LENGTH) && !context[GAPLESS_NO_END]) {
            uint32_t over = OSOS(GAPLESS_PLAYED) - OSOS(GAPLESS_LENGTH);
            out = over >= out ? 0 : out - over;
            OSOS(GAPLESS_PLAYED) = OSOS(GAPLESS_LENGTH);
        }
    }
    OSOS(GAPLESS_POSITION) += pairs;
    heard += out;
}

/* A new track: the set-up clears what it has of these (and a track without the numbers has the comparison off). */
static void osos_track(const char *path, uint32_t pre_skip)
{
    memset(osos, 0, sizeof osos);
    FILE *f = fopen(path, "rb");
    static uint8_t tail[0x10000];
    fseek(f, 0, SEEK_END);
    long size = ftell(f), from = size > (long)sizeof tail ? size - (long)sizeof tail : 0;
    fseek(f, from, SEEK_SET);
    size_t n = fread(tail, 1, sizeof tail, f);
    fclose(f);
    for (size_t i = 0; i + 14 <= n; i++)
        if (!memcmp(tail + i, "OggS", 4)) {
            last_page_pairs = track_pairs;
            track_pairs = gapless_word(tail + i + 6) - pre_skip;
        }
}

/* Reads to the end from packet `first` on; with first < 0 the first packet is looked up (after a seek). Returns
 * the index of the first packet read. */
static int play(void *source, int first, int expect_fresh)
{
    static uint8_t buffer[BUFFER_BYTES];
    static const uint8_t flag = 0;
    int index = first, begun = -1;
    for (;;) {
        int result = SLOT(source, 5, read_fn)(source, buffer, BUFFER_BYTES, 0, &flag);
        if (result != 0 && result != 1)
            fail("read failed", (uint32_t)result, 0);
        const uint32_t *end = (const uint32_t *)(buffer + BUFFER_BYTES);
        const uint32_t *record = (const uint32_t *)(buffer + BUFFER_BYTES - 0x1c);
        for (uint32_t k = 0; k < end[-2]; k++, record -= 3) {
            const uint8_t *data = (const uint8_t *)(uintptr_t)record[0];
            uint32_t bytes = record[1];
            if (bytes < SM1OPUS_PREFIX || memcmp(data, "SM1o", 4) != 0)
                fail("no mark", k, bytes);
            if (index < 0) {
                for (index = 0; index < (int)count; index++)
                    if (sizes[index] == bytes - SM1OPUS_PREFIX && !memcmp(packets[index], data + SM1OPUS_PREFIX, sizes[index]))
                        break;
            }
            if (speed < 0)
                speed = (int)((data[4] & SM1OPUS_SPEED_MASK) >> SM1OPUS_SPEED_SHIFT);
            if ((int)((data[4] & SM1OPUS_SPEED_MASK) >> SM1OPUS_SPEED_SHIFT) != speed)
                fail("the speed differs between packets", (uint32_t)index, data[4]);
            if (begun < 0) {
                begun = index;
                if ((data[4] & SM1OPUS_FRESH) != (expect_fresh ? SM1OPUS_FRESH : 0))
                    fail("the first packet's flag", data[4], 0);
            } else if (data[4] & ~SM1OPUS_SPEED_MASK) {
                fail("a flag on a later packet", (uint32_t)index, data[4]);
            }
            if (index >= (int)count || sizes[index] != bytes - SM1OPUS_PREFIX || memcmp(packets[index], data + SM1OPUS_PREFIX, sizes[index]))
                fail("packet differs", (uint32_t)index, bytes);
            /* 20 ms packets; the pre-skip (312 samples = 6.5 ms) comes off the time */
            uint32_t ms = index * 20 > 6 ? (uint32_t)(index * 960 - 312) / 48 : 0;
            if (record[2] != ms)
                fail("packet time", record[2], ms);
            osos_packet(index == begun, record[2], 48000, 960, data, 960);
            index++;
        }
        if (result == 1)
            break;
    }
    if (index != (int)count)
        fail("the stream did not end at its last packet", (uint32_t)index, count);
    /* to the sample: the track from its first pair, or from where the seek landed, to its last */
    uint32_t before = begun ? (uint32_t)begun * 960 - 312 : 0;
    if (heard != track_pairs - before)
        fail("pairs heard", heard, track_pairs - before);
    return begun;
}

#ifdef TEST_VORBIS
/* An Ogg Vorbis file through the same source:
 *
 *   test_vorbis_source FILE PACKETS [SEEK_MS ...]
 *
 * PACKETS is the stream's audio packets, as for Opus. Every packet handed over must be the stream's next one with
 * the Vorbis mark; the first after the open or a seek carries the identification and setup headers and the fresh
 * flag; a packet's time is where its samples are (the blocks' sizes from the setup header's modes, read as the
 * firmware reads them: vorbis_setup.c). Then each SEEK_MS: the packets from where it lands are the stream's,
 * beginning at or a little before the time. */
#include "vorbis_layout.h"
#include "vorbis_setup.h"

static uint32_t word_at(const uint8_t *p)
{
    return p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

static uint32_t rate, *starts_ms, *starts;   /* where each packet's samples begin, and in pairs */
static long late;

/* The headers in front of a fresh packet: the first time, the stream's block sizes and the packets' times from
 * them. Returns their bytes. */
static uint32_t headers(const uint8_t *h, uint32_t left)
{
    uint32_t id_bytes = word_at(h), at = 4 + ((id_bytes + 3) & ~3u);
    uint32_t setup_bytes = word_at(h + at);
    const uint8_t *id = h + 4, *setup = h + at + 4;
    at += 4 + ((setup_bytes + 3) & ~3u);
    if (at >= left)
        fail("headers longer than the packet", at, left);
    if (!starts_ms) {
        static unsigned short table[SM1V_TABLE_WORDS + VORBIS_SETUP_SCRATCH];
        struct vorbis_setup v;
        if (!vorbis_setup_read(id, id_bytes, setup, setup_bytes, table, SM1V_TABLE_WORDS, &v))
            fail("the headers", id_bytes, setup_bytes);
        unsigned mode_bits = 0;
        while ((1u << mode_bits) < v.modes)
            mode_bits++;
        rate = word_at(id + 12);
        starts_ms = malloc((count + 1) * sizeof *starts_ms);
        starts = malloc((count + 1) * sizeof *starts);
        uint64_t position = 0;
        uint32_t before = 0;
        for (uint32_t k = 0; k < count; k++) {
            uint32_t mode = 0;
            for (unsigned b = 0; b < mode_bits; b++)
                mode |= (uint32_t)(packets[k][(1 + b) >> 3] >> ((1 + b) & 7) & 1) << b;
            uint32_t block = v.mode_long >> mode & 1 ? 2048u : 256u;
            starts_ms[k] = (uint32_t)(position * 1000 / rate);
            starts[k] = (uint32_t)position;
            if (before)
                position += (before + block) / 4;
            before = block;
        }
        starts_ms[count] = (uint32_t)(position * 1000 / rate);
        starts[count] = (uint32_t)position;
    }
    return at;
}

static int play_vorbis(void *source, int first)
{
    static uint8_t buffer[BUFFER_BYTES];
    static const uint8_t flag = 0;
    int index = first, begun = -1;
    for (;;) {
        int result = SLOT(source, 5, read_fn)(source, buffer, BUFFER_BYTES, 0, &flag);
        if (result != 0 && result != 1)
            fail("read failed", (uint32_t)result, 0);
        const uint32_t *end = (const uint32_t *)(buffer + BUFFER_BYTES);
        const uint32_t *record = (const uint32_t *)(buffer + BUFFER_BYTES - 0x1c);
        for (uint32_t k = 0; k < end[-2]; k++, record -= 3) {
            const uint8_t *data = (const uint8_t *)(uintptr_t)record[0];
            uint32_t bytes = record[1];
            if (bytes <= SM1OPUS_PREFIX || word_at(data) != SM1VORB_MARK)
                fail("not a Vorbis packet of the source", k, bytes);
            uint32_t flags = data[4], skip = 0;
            if (((flags & SM1VORB_HEADERS) != 0) != ((flags & SM1VORB_FRESH) != 0) || ((flags != 0) != (begun < 0)))
                fail("the flags", flags, (uint32_t)begun);
            if (flags & SM1VORB_HEADERS)
                skip = headers(data + SM1OPUS_PREFIX, bytes - SM1OPUS_PREFIX);
            const uint8_t *packet = data + SM1OPUS_PREFIX + skip;
            uint32_t size = bytes - SM1OPUS_PREFIX - skip;
            if (index < 0) {
                for (index = 0; index < (int)count; index++)
                    if (sizes[index] == size && !memcmp(packets[index], packet, size))
                        break;
            }
            if (begun < 0)
                begun = index;
            if (index >= (int)count || sizes[index] != size || memcmp(packets[index], packet, size))
                fail("packet differs", (uint32_t)index, size);
            long off = (long)record[2] - (long)starts_ms[index];
            if (labs(off) > late)
                late = labs(off);
            osos_packet(index == begun, record[2], rate, 1024, data,
                        index == begun ? SM1V_LEAD : starts[index + 1] - starts[index]);
            index++;
        }
        if (result == 1)
            break;
    }
    if (index != (int)count)
        fail("the stream did not end at its last packet", (uint32_t)index, count);
    /* a seek's first packet gives nothing but the program's silence: heard from the next one on */
    uint32_t before = begun ? starts[begun + 1] : 0, exact = track_pairs - before;
    /* a seek into the last page: the count is not put right by a page after it, so some of what fills up the last
     * packet may be heard; never less than the track */
    uint32_t more = begun && starts[begun] >= last_page_pairs ? starts[count] - track_pairs : 0;
    if (heard < exact || heard > exact + more)
        fail("pairs heard", heard, exact);
    return begun;
}

int main(int argc, char **argv)
{
    if (argc < 3)
        return 2;
    FILE *f = fopen(argv[2], "rb");
    uint32_t len;
    while (f && fread(&len, 4, 1, f) == 1) {
        packets = realloc(packets, (count + 1) * sizeof *packets);
        sizes = realloc(sizes, (count + 1) * sizeof *sizes);
        packets[count] = malloc(len);
        if (fread(packets[count], 1, len, f) != len)
            return 2;
        sizes[count++] = len;
    }
    void *source = cfw_formats_ogg_source_new();
    if (SLOT(source, 2, open_fn)(source, argv[1]) != 0)
        fail("open failed", 0, 0);
    osos_track(argv[1], 0);
    static uint8_t format[0x200];
    if (SLOT(source, 6, format_fn)(source, format) != 0)
        fail("format failed", 0, 0);
    const uint32_t *words = (const uint32_t *)format;
    uint32_t duration = words[1];
    play_vorbis(source, 0);
    if (words[13] != 1024 || words[12] != rate || duration > starts_ms[count] + 30 || duration + 100 < starts_ms[count])
        fail("format or duration", duration, starts_ms[count]);
    printf("%u packets, time stamps within %ld ms\n", count, late);
    for (int i = 3; i < argc; i++) {
        uint32_t ms = (uint32_t)atoi(argv[i]);
        if (SLOT(source, 4, seek_fn)(source, ms) != 0)
            fail("seek failed", ms, 0);
        int at = play_vorbis(source, -1);
        if (starts_ms[at] > ms || starts_ms[at] + 2500 < ms)
            fail("the seek landed far from the time", ms, starts_ms[at]);
        printf("seek %u: lands at %u ms\n", ms, starts_ms[at]);
    }
    SLOT(source, 1, delete_fn)(source);
    printf("ok\n");
    return 0;
}
#else
int main(int argc, char **argv)
{
    if (argc < 3)
        return 2;
    FILE *f = fopen(argv[2], "rb");
    uint32_t len;
    while (f && fread(&len, 4, 1, f) == 1) {
        packets = realloc(packets, (count + 1) * sizeof *packets);
        sizes = realloc(sizes, (count + 1) * sizeof *sizes);
        packets[count] = malloc(len);
        if (fread(packets[count], 1, len, f) != len)
            return 2;
        sizes[count++] = len;
    }
    if (!cfw_formats_ogg_is_path("a/B.OPUS") || cfw_formats_ogg_is_path("a.opu") || cfw_formats_ogg_is_path("opus"))
        fail("path test", 0, 0);
    void *source = cfw_formats_ogg_source_new();
    if (SLOT(source, 2, open_fn)(source, argv[1]) != 0)
        fail("open failed", 0, 0);
    osos_track(argv[1], 312);
    uint8_t format[0x200];
    memset(format, 0, sizeof format);
    if (SLOT(source, 6, format_fn)(source, format) != 0)
        fail("format failed", 0, 0);
    const uint32_t *words = (const uint32_t *)format;
    uint32_t duration = words[1];
    uint32_t expect = (count * 960 - 312) / 48;
    if (duration > expect || duration + 25 < expect || words[12] != 48000 || words[13] != 960)
        fail("duration or format", duration, expect);
    if (!getenv("OPUS_TEST_NO_FIRST_PLAY"))     /* (set: the seeks start on an empty seek index) */
        play(source, 0, 1);
    for (int i = 3; i < argc; i++) {
        uint32_t ms = (uint32_t)atoi(argv[i]);
        unsigned before = stream_seeks;
        if (SLOT(source, 4, seek_fn)(source, ms) != 0)
            fail("seek failed", ms, 0);
        int at = play(source, -1, 1);          /* (the search runs in the first Read; playing on seeks no more) */
        fprintf(stderr, "seek %u: %u stream seeks\n", ms, stream_seeks - before);
        uint32_t starts = at * 20 > 6 ? (uint32_t)(at * 960 - 312) / 48 : 0;
        if (starts > ms || starts + 2000 < ms)
            fail("seek landed far from the time", ms, starts);
    }
    SLOT(source, 1, delete_fn)(source);
    printf("ok %u %u %d\n", count, duration, speed > 0 ? speed : 0);
    return 0;
}
#endif
