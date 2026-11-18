/* SPDX-License-Identifier: GPL-3.0-or-later */
/* FLAC tracks as an OSOS audio source.
 *
 * OSOS picks a source class by file extension and has none for ".flac", so the
 * player stalls at 0:00. cfw_flac_source_factory sits on both calls to the
 * source factory (flac_hooks.c): for a ".flac" path it builds a cfw_flac_source,
 * for anything else it calls Apple's factory unchanged.
 *
 * The source decodes inside Read and hands the player 16-bit stereo PCM the way
 * Apple's WAV source does (codec id 2), in 1024-frame packets, so nothing after
 * the source changes. Seeking bisects the file on frame sync codes, then
 * decodes forward to the exact sample. */
#include "flac_build.h"
#if !defined(CFW_HOST_TEST)
#include "bindings.h"
#endif
/* Every firmware with source bindings (2.0.4, 1.1.2). */
#if defined(CFW_HOST_TEST) || defined(OSOS_SOURCE_FACTORY)
#include "flac.h"
#include "flac_osos.h"

/* Apple's source contract (WAV / PCM sources). */
enum {
    SOURCE_OK = 0,
    SOURCE_END = 1,      /* Read: the stream ended in this buffer */
    SOURCE_SKIPPED = 2,  /* Read: the caller's flag asked for no data */
    SOURCE_FAIL = 3,
};
#define PACKET_FRAMES   1024u
#define PACKET_BYTES    (PACKET_FRAMES * 4u) /* 16-bit stereo */
#define WAV_CODEC_ID    2u
/* Packets decoded per Read (186 ms of audio). Apple's WAV source fills the
 * loader's whole buffer (up to 496 KB, 2.8 s) with one disk read; decoding that
 * much in one call held the loader long enough for playback to skip. The
 * loader takes the count from the trailer, so it just calls again sooner. */
#define READ_PACKETS    8

struct cfw_flac_source {
    const void *const *vtable;
    struct osos_stream *stream;
    struct cfw_flac_info info;
    uint32_t duration_ms;
    uint32_t data_start;      /* file offset of the first frame */
    uint32_t file_size;

    uint8_t *input_memory;    /* as allocated */
    uint8_t *input;           /* INPUT_ALIGN-aligned, INPUT_BYTES + INPUT_SLACK */
    uint32_t input_file;      /* file offset of input[0], a multiple of INPUT_ALIGN */
    uint32_t input_len, input_at;
    uint8_t input_eof;

    struct cfw_flac_decoder *decoder; /* own: the loaders decode on two tasks */
    int16_t *pcm;             /* the last decoded frame, interleaved stereo */
    uint32_t pcm_frames, pcm_at;
    uint64_t sample;          /* stream position of pcm[pcm_at] */
};

/* The reader (flac_core.h) reads through Apple's buffered file stream. */
#define CFW_FLAC_IO_READ(source, buf, len) \
    ((source)->stream->vtable->read((source)->stream, (buf), (len), 2))
#define CFW_FLAC_IO_SEEK(source, offset) \
    ((source)->stream->vtable->seek((source)->stream, (offset), 0))
#include "flac_core.h"

/* --- the source's virtual methods (slot numbers as in Apple's vtables) --- */

static void source_release(struct cfw_flac_source *source)
{
    if (source->stream) {
        source->stream->vtable->close(source->stream);
        source->stream->vtable->destroy(source->stream);
        source->stream = 0;
    }
    if (source->input_memory)
        cfw_osos_delete(source->input_memory);
    source->input_memory = 0;
    if (source->pcm)
        cfw_osos_delete(source->pcm);
    if (source->decoder)
        cfw_osos_delete(source->decoder);
    source->input = 0;
    source->pcm = 0;
    source->decoder = 0;
}

/* Slot 0: destructor. */
static struct cfw_flac_source *source_destruct(struct cfw_flac_source *source)
{
    source_release(source);
    return source;
}

/* Slot 1: deleting destructor. */
static void source_delete(struct cfw_flac_source *source)
{
    if (!source)
        return;
    source_release(source);
    cfw_osos_delete(source);
}


/* Slot 2: Open(path). */
static int source_open(struct cfw_flac_source *source, const char *path)
{
    source_release(source);
    void *memory = cfw_osos_new(CFW_OSOS_STREAM_BYTES);
    source->stream = memory ? cfw_osos_file_stream(memory, path) : 0;
    if (!source->stream)
        return SOURCE_FAIL;
    if (source->stream->vtable->open(source->stream) != 0) {
        source->stream->vtable->destroy(source->stream);
        source->stream = 0;
        return SOURCE_FAIL;
    }
    source->file_size = source->stream->vtable->size(source->stream);
    source->input_memory = cfw_osos_new(INPUT_BYTES + INPUT_SLACK + INPUT_ALIGN);
    source->input = (uint8_t *)(((uintptr_t)source->input_memory + INPUT_ALIGN - 1) &
                                ~(uintptr_t)(INPUT_ALIGN - 1));
    source->pcm = cfw_osos_new(CFW_FLAC_MAX_BLOCK * 4);
    source->decoder = cfw_osos_new(cfw_flac_decoder_bytes());
    if (!source->input || !source->pcm || !source->decoder || !parse_header(source) ||
        input_seek(source, source->data_start) != 0) {
        source_release(source);
        return SOURCE_FAIL;
    }
    source->sample = 0;
    source->pcm_frames = source->pcm_at = 0;
    return SOURCE_OK;
}

/* Slot 4: Seek(ms). */
static int source_seek(struct cfw_flac_source *source, uint32_t ms)
{
    if (!source->stream || ms >= source->duration_ms)
        return SOURCE_FAIL;
    return seek_sample(source, (uint64_t)ms * source->info.rate / 1000u);
}

/* Slot 5: Read(buf, size, mode, flag). PCM packets from buf[0]; per packet a
 * {data, length, ms} record, written downwards from buf + ((size - 0x1c) & ~3);
 * the last 16 bytes are {duration ms, start ms, packets, 0}. Mirrors Apple's
 * PCM source (0x08277cd4), including how many packets it fits, but stops at
 * READ_PACKETS. */
static int source_read(struct cfw_flac_source *source, uint8_t *buf, int32_t size,
                       int mode, const uint8_t *flag)
{
    if (mode != 0 || !buf || !source->stream || size < 0x1c)
        return SOURCE_FAIL;
    uint32_t *record = (uint32_t *)(buf + ((uint32_t)(size - 0x1c) & ~3u));
    uint32_t *end = (uint32_t *)(buf + ((uint32_t)size & ~3u));
    uint32_t start = ms_of(source, source->sample), packets = 0;
    int result = SOURCE_OK;
    if (*flag == 1) {
        result = SOURCE_SKIPPED;
    } else {
        int32_t fit = (size - 0x10) / (int32_t)PACKET_BYTES;
        if (size - (0x10 + fit * 12) <= fit * (int32_t)PACKET_BYTES)
            fit--;
        if (fit > READ_PACKETS)
            fit = READ_PACKETS;
        for (int32_t i = 0; i < fit; i++) {
            uint8_t *packet = buf + (uint32_t)i * PACKET_BYTES;
            uint32_t ms = ms_of(source, source->sample);
            uint32_t got = take(source, (int16_t *)packet, PACKET_FRAMES);
            if (got == 0) {
                result = SOURCE_END;
                break;
            }
            record[0] = (uint32_t)(uintptr_t)packet;
            record[1] = PACKET_BYTES;
            record[2] = ms;
            record -= 3;
            packets++;
            if (got < PACKET_FRAMES) {
                result = SOURCE_END; /* the tail is padded with silence */
                break;
            }
        }
    }
    uint32_t stop = ms_of(source, source->sample);
    end[-1] = 0;
    end[-2] = packets;
    end[-3] = start;
    end[-4] = stop - start;
    return result;
}

/* Slot 6: GetFormat(out), laid out as Apple's WAV source fills it
 * (0x0828a2c8): one stream of 16-bit stereo LPCM. */
static int source_format(struct cfw_flac_source *source, uint8_t *out)
{
    uint32_t *words = (uint32_t *)out;
    words[0] = 1;                                  /* streams */
    words[1] = source->duration_ms;
    out[8] = 0;
    out[9] = WAV_CODEC_ID;
    words[3] = source->info.rate * 32u;            /* +0x0c bit rate */
    words[4] = 16;                                 /* +0x10 bits per sample */
    words[11] = 2;                                 /* +0x2c channels */
    words[12] = source->info.rate;                 /* +0x30 */
    words[13] = PACKET_FRAMES;                     /* +0x34 frames per packet */
    out[0x38] = 0;
    return SOURCE_OK;
}

/* Slot 7 accepts (Apple's base returns 0); everything else is unsupported. */
static int source_accept(void)
{
    return SOURCE_OK;
}

static int source_unsupported(void)
{
    return SOURCE_FAIL;
}

static const void *const source_vtable[16] = {
    (const void *)source_destruct, (const void *)source_delete,
    (const void *)source_open, 0,
    (const void *)source_seek, (const void *)source_read,
    (const void *)source_format, (const void *)source_accept,
    (const void *)source_unsupported, (const void *)source_unsupported,
    (const void *)source_unsupported, (const void *)source_unsupported,
    (const void *)source_unsupported, (const void *)source_unsupported,
    (const void *)source_unsupported, (const void *)source_unsupported,
};

static int is_flac_path(const char *path)
{
    uint32_t length = 0;
    while (path[length])
        length++;
    if (length < 5 || path[length - 5] != '.')
        return 0;
    static const char ext[4] = { 'f', 'l', 'a', 'c' };
    for (int i = 0; i < 4; i++) {
        char c = path[length - 4 + i];
        if (c >= 'A' && c <= 'Z')
            c += 'a' - 'A';
        if (c != ext[i])
            return 0;
    }
    return 1;
}

struct cfw_flac_source *cfw_flac_source_new(void)
{
    struct cfw_flac_source *source = cfw_osos_new(sizeof *source);
    if (source) {
        zero(source, sizeof *source);
        source->vtable = source_vtable;
    }
    return source;
}

#if !defined(CFW_HOST_TEST)
/* Both calls to Apple's source factory land here (flac_hooks.c). Same
 * contract: 0 and *out set, or 1 for a file nobody can play. */
int cfw_flac_source_factory(void *owner, const char *path, void **out)
{
    if (path && is_flac_path(path)) {
        struct cfw_flac_source *source = cfw_flac_source_new();
        if (!source)
            return 1;
        *out = source;
        return 0;
    }
    return OSOS_CALL(OSOS_SOURCE_FACTORY, int (*)(void *, const char *, void **))(owner, path,
                                                                                  out);
}
#else
int cfw_flac_is_flac_path(const char *path)
{
    return is_flac_path(path);
}
#endif
#endif
