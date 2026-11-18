/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Host driver for src/flac/flac_source.c (tests/test_flac_host.py): calls the
 * source's vtable slots the way OSOS's track loader does, over a fake of Apple's buffered file stream.
 *
 *   test_flac_source FILE REFERENCE [SEEK_MS ...]
 *
 * REFERENCE is the track as 16-bit stereo little-endian PCM (ffmpeg). Reads
 * the whole track, then each SEEK_MS, checking every packet record, trailer
 * and sample against REFERENCE. Prints "ok <packets> <duration_ms>", or the
 * failed check, and exits 1. */
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "flac_osos.h"

struct cfw_flac_source;
struct cfw_flac_source *cfw_flac_source_new(void);
int cfw_flac_is_flac_path(const char *path);

/* --- OSOS stand-ins ------------------------------------------------------ */

struct fake_stream {
    struct osos_stream base;
    FILE *file;
    char path[256];
};

/* Updated from two threads (thread_read), so atomically. */
static int open_streams;

static void fake_destroy(struct osos_stream *stream)
{
    __atomic_fetch_sub(&open_streams, 1, __ATOMIC_SEQ_CST);
    free(stream);
}

static int fake_open(struct osos_stream *stream)
{
    struct fake_stream *fake = (struct fake_stream *)stream;
    fake->file = fopen(fake->path, "rb");
    return fake->file ? 0 : 3;
}

static int fake_close(struct osos_stream *stream)
{
    struct fake_stream *fake = (struct fake_stream *)stream;
    if (fake->file)
        fclose(fake->file);
    fake->file = NULL;
    return 0;
}

static int32_t fake_read(struct osos_stream *stream, void *buf, uint32_t len, int mode)
{
    struct fake_stream *fake = (struct fake_stream *)stream;
    if (mode != 2)
        abort();
    /* Large reads may be DMA'd into buf: it must sit at its file offset modulo a
     * cache line (flac_source.c, INPUT_ALIGN), or the device corrupts frames. */
    if (len >= 0x200 && ((uintptr_t)buf - (uintptr_t)ftell(fake->file)) % 64 != 0) {
        printf("misaligned read: buf %p at file offset %ld\n", buf, ftell(fake->file));
        exit(1);
    }
    /* Apple's stream may return less than asked; do so now and then. */
    static __thread uint32_t seed = 12345;
    seed = seed * 1103515245u + 12345u;
    if ((seed >> 16) % 7 == 0 && len > 1)
        len = 1 + (seed >> 8) % (len - 1);
    return (int32_t)fread(buf, 1, len, fake->file);
}

static int fake_seek(struct osos_stream *stream, int64_t offset, int whence)
{
    struct fake_stream *fake = (struct fake_stream *)stream;
    return whence == 0 && fseek(fake->file, (long)offset, SEEK_SET) == 0 ? 0 : 3;
}

static uint32_t fake_size(struct osos_stream *stream)
{
    struct fake_stream *fake = (struct fake_stream *)stream;
    long at = ftell(fake->file);
    fseek(fake->file, 0, SEEK_END);
    long size = ftell(fake->file);
    fseek(fake->file, at, SEEK_SET);
    return (uint32_t)size;
}

static const struct osos_stream_vtable fake_vtable = {
    NULL, fake_destroy, fake_open, fake_close, fake_read, fake_seek, fake_size,
};

void *cfw_osos_new(uint32_t size)
{
    void *memory = malloc(size);
    memset(memory, 0xa5, size); /* operator new does not zero */
    return memory;
}

void cfw_osos_delete(void *object)
{
    free(object);
}

struct osos_stream *cfw_osos_file_stream(void *memory, const char *path)
{
    _Static_assert(sizeof(struct fake_stream) <= CFW_OSOS_STREAM_BYTES, "fits Apple's object");
    free(memory); /* the fake keeps its own allocation */
    struct fake_stream *fake = calloc(1, sizeof *fake);
    fake->base.vtable = &fake_vtable;
    snprintf(fake->path, sizeof fake->path, "%s", path);
    __atomic_fetch_add(&open_streams, 1, __ATOMIC_SEQ_CST);
    return &fake->base;
}

/* --- the loader's side ---------------------------------------------------- */

typedef void (*delete_fn)(void *);
typedef int (*open_fn)(void *, const char *);
typedef int (*seek_fn)(void *, uint32_t);
typedef int (*read_fn)(void *, uint8_t *, int32_t, int, const uint8_t *, int);
typedef int (*format_fn)(void *, uint8_t *);

#define SLOT(object, index, type) ((type)(*(void *const *const *)(object))[index])
#define BUFFER_BYTES 0x20000 /* the loader's first buffer (0x081fb8f8) */

static int16_t *reference;
static uint32_t reference_frames;

#define CHECK(condition, ...) do { if (!(condition)) { \
    printf(__VA_ARGS__); printf("\n"); exit(1); } } while (0)

/* Read from the current position to the end, comparing with the reference
 * from `frame`. Returns packets read. */
static uint32_t read_through(void *source, uint32_t frame, uint32_t rate, uint32_t limit)
{
    static uint8_t buffer[BUFFER_BYTES];
    uint8_t flag = 0;
    uint32_t total = 0, expected_ms = (uint32_t)((uint64_t)frame * 1000 / rate);
    for (;;) {
        memset(buffer, 0x5a, sizeof buffer);
        int result = SLOT(source, 5, read_fn)(source, buffer, BUFFER_BYTES, 0, &flag, 0);
        CHECK(result == 0 || result == 1, "read returned %d", result);
        uint32_t *end = (uint32_t *)(buffer + (BUFFER_BYTES & ~3));
        uint32_t packets = end[-2];
        CHECK(end[-1] == 0, "trailer word not 0");
        CHECK(end[-3] == expected_ms, "start ms %u, expected %u", end[-3], expected_ms);
        uint32_t *record = (uint32_t *)(buffer + ((BUFFER_BYTES - 0x1c) & ~3));
        CHECK(packets * (4096 + 12) + 0x10 <= BUFFER_BYTES, "packets overflow the buffer");
        for (uint32_t i = 0; i < packets; i++, record -= 3) {
            CHECK(record[0] == (uint32_t)(uintptr_t)(buffer + i * 4096), "packet %u pointer", i);
            CHECK(record[1] == 4096, "packet %u length %u", i, record[1]);
            CHECK(record[2] == (uint32_t)((uint64_t)frame * 1000 / rate), "packet %u ms", i);
            const int16_t *pcm = (const int16_t *)(buffer + i * 4096);
            for (uint32_t f = 0; f < 1024; f++, frame++) {
                int16_t l = frame < reference_frames ? reference[2 * frame] : 0;
                int16_t r = frame < reference_frames ? reference[2 * frame + 1] : 0;
                CHECK(pcm[2 * f] == l && pcm[2 * f + 1] == r,
                      "sample %u: %d/%d, expected %d/%d", frame, pcm[2 * f], pcm[2 * f + 1], l, r);
            }
        }
        uint32_t stop_ms = (uint32_t)((uint64_t)(frame < reference_frames ? frame : reference_frames)
                                      * 1000 / rate);
        CHECK(end[-4] == stop_ms - expected_ms, "duration ms %u, expected %u", end[-4],
              stop_ms - expected_ms);
        expected_ms = stop_ms;
        total += packets;
        if (result == 1 || total >= limit)
            break;
        CHECK(packets > 0, "no packets and no end");
    }
    if (limit == UINT32_MAX)
        CHECK(frame >= reference_frames && frame < reference_frames + 1024,
              "ended at frame %u of %u", frame, reference_frames);
    return total;
}

/* OSOS runs two track loaders on separate tasks; both may hold a source for
 * the same track. Each thread reads its own source to the end and checks the
 * PCM; any state shared between sources shows up as wrong samples. */
static const char *thread_path;

static void *thread_read(void *arg)
{
    (void)arg;
    void *source = cfw_flac_source_new();
    uint8_t flag = 0, *buffer = malloc(BUFFER_BYTES);
    uint32_t frame = 0;
    if (SLOT(source, 2, open_fn)(source, thread_path) != 0 ||
        SLOT(source, 4, seek_fn)(source, 0) != 0)
        return "open";
    for (;;) {
        int result = SLOT(source, 5, read_fn)(source, buffer, BUFFER_BYTES, 0, &flag, 0);
        if (result != 0 && result != 1)
            return "read";
        uint32_t packets = ((uint32_t *)(buffer + (BUFFER_BYTES & ~3)))[-2];
        for (uint32_t i = 0; i < packets; i++) {
            const int16_t *pcm = (const int16_t *)(buffer + i * 4096);
            for (uint32_t f = 0; f < 1024; f++, frame++) {
                int16_t l = frame < reference_frames ? reference[2 * frame] : 0;
                int16_t r = frame < reference_frames ? reference[2 * frame + 1] : 0;
                if (pcm[2 * f] != l || pcm[2 * f + 1] != r)
                    return "sample";
            }
        }
        if (result == 1)
            break;
    }
    SLOT(source, 1, delete_fn)(source);
    free(buffer);
    return frame >= reference_frames ? NULL : "short";
}

int main(int argc, char **argv)
{
    if (argc < 3)
        return 2;
    FILE *ref = fopen(argv[2], "rb");
    fseek(ref, 0, SEEK_END);
    long bytes = ftell(ref);
    fseek(ref, 0, SEEK_SET);
    reference = malloc((size_t)bytes);
    if (fread(reference, 1, (size_t)bytes, ref) != (size_t)bytes)
        return 2;
    fclose(ref);
    reference_frames = (uint32_t)(bytes / 4);

    CHECK(cfw_flac_is_flac_path("/iPod_Control/Music/F01/ABCD.flac") &&
          cfw_flac_is_flac_path("x.FLAC") && !cfw_flac_is_flac_path("x.m4a") &&
          !cfw_flac_is_flac_path("flac") && !cfw_flac_is_flac_path("x.aflac"), "path match");

    void *source = cfw_flac_source_new();
    CHECK(SLOT(source, 2, open_fn)(source, "/nonexistent.flac") == 3, "open of a missing file");
    CHECK(SLOT(source, 2, open_fn)(source, argv[1]) == 0, "open failed");

    uint8_t format[0x60];
    memset(format, 0xee, sizeof format);
    CHECK(SLOT(source, 6, format_fn)(source, format) == 0, "format");
    uint32_t words[16];
    memcpy(words, format, sizeof words);
    uint32_t rate = words[12];
    CHECK(words[0] == 1 && format[8] == 0 && format[9] == 2 && words[4] == 16 && words[11] == 2 &&
          words[13] == 1024 && words[3] == rate * 32 && format[0x38] == 0, "format fields");
    uint32_t duration = words[1];
    CHECK(duration == (uint32_t)((uint64_t)reference_frames * 1000 / rate), "duration %u", duration);

    /* The loader seeks to the start position after opening. */
    CHECK(SLOT(source, 4, seek_fn)(source, 0) == 0, "seek 0");
    uint8_t flag = 1, buffer[0x1000];
    CHECK(SLOT(source, 5, read_fn)(source, buffer, sizeof buffer, 0, &flag, 0) == 2, "flag 1");
    flag = 0;
    CHECK(SLOT(source, 5, read_fn)(source, buffer, sizeof buffer, 1, &flag, 0) == 3, "mode 1");
    uint32_t packets = read_through(source, 0, rate, UINT32_MAX);

    for (int i = 3; i < argc; i++) {
        uint32_t ms = (uint32_t)strtoul(argv[i], NULL, 10);
        int result = SLOT(source, 4, seek_fn)(source, ms);
        if (ms >= duration) {
            CHECK(result == 3, "seek past the end returned %d", result);
            continue;
        }
        CHECK(result == 0, "seek %u returned %d", ms, result);
        read_through(source, (uint32_t)((uint64_t)ms * rate / 1000), rate, 40);
    }

    SLOT(source, 1, delete_fn)(source);

    thread_path = argv[1];
    pthread_t threads[2];
    void *failed[2];
    for (int i = 0; i < 2; i++)
        pthread_create(&threads[i], NULL, thread_read, NULL);
    for (int i = 0; i < 2; i++)
        pthread_join(threads[i], &failed[i]);
    for (int i = 0; i < 2; i++)
        CHECK(!failed[i], "concurrent source %d: %s", i, (const char *)failed[i]);
    CHECK(open_streams == 0, "%d file streams leaked", open_streams);
    printf("ok %u %u\n", packets, duration);
    free(reference);
    return 0;
}
