/* SPDX-License-Identifier: GPL-3.0-only */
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

/* Input: refilled whenever less than INPUT_KEEP bytes are left, which is more
 * than any subset frame (4608 x 2 x 24 bit plus headers is under 28 KiB).
 *
 * Reads must suit DMA: the file stream can transfer large reads straight into
 * the destination, and a transfer that starts or ends inside a cache line
 * corrupts the bytes sharing it (a 2.0.4 device build lost a frame every few
 * seconds that way). So the buffer is INPUT_ALIGN-aligned, every byte sits at
 * an address congruent to its file offset modulo INPUT_ALIGN (file sectors map
 * to whole cache lines), and reads are whole INPUT_CHUNKs. */
#define INPUT_BYTES     0x10000u
#define INPUT_KEEP      0x8000u
#define INPUT_SLACK     8u   /* the bit reader may look a word past the end */
#define INPUT_ALIGN     64u
#define INPUT_CHUNK     0x200u
/* Give up on a stream after this many bytes without a frame that decodes. */
#define RESYNC_LIMIT    0x40000u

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

static void zero(void *memory, uint32_t size)
{
    uint8_t *bytes = memory;
    while (size--)
        *bytes++ = 0;
}

static void copy(void *to, const void *from, uint32_t size)
{
    uint8_t *out = to;
    const uint8_t *in = from;
    if (out > in && out < in + size) { /* overlapping, upwards */
        while (size--)
            out[size] = in[size];
        return;
    }
    while (size--)
        *out++ = *in++;
}

static uint32_t ms_of(const struct cfw_flac_source *source, uint64_t sample)
{
    return (uint32_t)(sample * 1000u / source->info.rate);
}

/* --- input ------------------------------------------------------------- */

static int input_seek(struct cfw_flac_source *source, uint32_t offset)
{
    source->input_file = offset & ~(INPUT_ALIGN - 1);
    source->input_len = source->input_at = offset - source->input_file;
    source->input_eof = 0;
    return source->stream->vtable->seek(source->stream, offset, 0);
}

/* Keep at least INPUT_KEEP bytes ahead of input_at unless the file ends. */
static void input_fill(struct cfw_flac_source *source)
{
    uint32_t left = source->input_len - source->input_at;
    if (left >= INPUT_KEEP || source->input_eof)
        return;
    /* Move the unread bytes down, keeping their offset modulo INPUT_ALIGN. */
    uint32_t from = source->input_at & ~(INPUT_ALIGN - 1);
    copy(source->input, source->input + from, source->input_len - from);
    source->input_file += from;
    source->input_at -= from;
    source->input_len -= from;
    for (;;) {
        uint32_t room = (INPUT_BYTES - source->input_len) & ~(INPUT_CHUNK - 1);
        if (room == 0)
            break;
        int32_t got = source->stream->vtable->read(source->stream,
                                                   source->input + source->input_len, room, 2);
        if (got <= 0) {
            source->input_eof = 1;
            break;
        }
        /* Appending keeps every byte at its file offset modulo INPUT_ALIGN, so
         * a short read needs no realignment: just read on. */
        source->input_len += (uint32_t)got;
    }
    zero(source->input + source->input_len, INPUT_SLACK);
}

/* --- decoding ---------------------------------------------------------- */

/* Decode the next frame into pcm[]. 1 on success, 0 at the end of the stream.
 * A frame that fails to decode is skipped by searching for the next one. */
static int decode_next(struct cfw_flac_source *source)
{
    uint32_t skipped = 0;
    for (;;) {
        input_fill(source);
        uint32_t left = source->input_len - source->input_at;
        if (left == 0)
            return 0;
        const uint8_t *at = source->input + source->input_at;
        int used = 0;
        if (at[0] == 0xff && (at[1] & 0xfe) == 0xf8)
            used = cfw_flac_decode(source->decoder, &source->info, at, left);
        if (used > 0) {
            source->input_at += (uint32_t)used;
            source->pcm_frames = cfw_flac_pcm16(source->decoder, source->pcm);
            source->pcm_at = 0;
            source->sample = cfw_flac_sample(source->decoder);
            return 1;
        }
        if (used == 0 && at[0] == 0xff && (at[1] & 0xfe) == 0xf8 && source->input_eof)
            return 0; /* a truncated last frame */
        source->input_at++;
        if (++skipped > RESYNC_LIMIT)
            return 0;
    }
}

/* Probe for the first frame at or after file offset `offset`: its offset and
 * first sample. 0 if none decodes before the end. */
static int probe(struct cfw_flac_source *source, uint32_t offset, uint32_t *frame,
                 uint64_t *sample)
{
    if (input_seek(source, offset) != 0)
        return 0;
    input_fill(source);
    while (source->input_at + 1 < source->input_len) {
        const uint8_t *at = source->input + source->input_at;
        if (at[0] == 0xff && (at[1] & 0xfe) == 0xf8 &&
            cfw_flac_decode(source->decoder, &source->info, at, source->input_len - source->input_at) > 0) {
            *frame = source->input_file + source->input_at;
            *sample = cfw_flac_sample(source->decoder);
            return 1;
        }
        source->input_at++;
        if (source->input_len - source->input_at < INPUT_KEEP / 2) {
            if (source->input_eof)
                break;
            input_fill(source);
        }
    }
    return 0;
}

/* Position the stream so the next sample out is `target`. */
static int seek_sample(struct cfw_flac_source *source, uint64_t target)
{
    source->pcm_frames = source->pcm_at = 0;
    if (target == 0) { /* every track start */
        source->sample = 0;
        return input_seek(source, source->data_start) == 0 ? SOURCE_OK : SOURCE_FAIL;
    }
    uint32_t best = source->data_start, low = source->data_start, high = source->file_size;
    uint64_t best_sample = 0;
    /* Bisect on byte offsets down to a few frames, keeping the last frame that
     * starts at or before the target. */
    while (high - low > INPUT_KEEP) {
        uint32_t middle = low + (high - low) / 2, frame;
        uint64_t sample;
        if (!probe(source, middle, &frame, &sample) || sample > target) {
            high = middle;
        } else {
            best = frame;
            best_sample = sample;
            low = frame + 1;
        }
    }
    if (input_seek(source, best) != 0)
        return SOURCE_FAIL;
    source->sample = best_sample;
    source->pcm_frames = source->pcm_at = 0;
    /* Decode forward to the frame holding the target, then drop its head. */
    while (decode_next(source)) {
        if (source->sample + source->pcm_frames > target) {
            if (target > source->sample)
                source->pcm_at = (uint32_t)(target - source->sample);
            source->sample += source->pcm_at;
            return SOURCE_OK;
        }
    }
    source->pcm_frames = source->pcm_at = 0;
    return SOURCE_OK; /* at the end: the next Read reports it */
}

/* Fill `frames` interleaved stereo frames at out. Returns how many came from
 * the stream; the rest of the packet is silence. */
static uint32_t take(struct cfw_flac_source *source, int16_t *out, uint32_t frames)
{
    uint32_t done = 0;
    while (done < frames) {
        if (source->pcm_at == source->pcm_frames && !decode_next(source))
            break;
        uint32_t count = source->pcm_frames - source->pcm_at;
        if (count > frames - done)
            count = frames - done;
        copy(out + 2 * done, source->pcm + 2 * source->pcm_at, count * 4);
        source->pcm_at += count;
        source->sample += count;
        done += count;
    }
    zero(out + 2 * done, (frames - done) * 4);
    return done;
}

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

static int read_exact(struct cfw_flac_source *source, void *buf, uint32_t len)
{
    uint8_t *out = buf;
    while (len) {
        int32_t got = source->stream->vtable->read(source->stream, out, len, 2);
        if (got <= 0)
            return 0;
        out += got;
        len -= (uint32_t)got;
    }
    return 1;
}

/* Walk the metadata through the stream (a PICTURE block can be megabytes). */
static int parse_header(struct cfw_flac_source *source)
{
    uint8_t head[10], block[CFW_FLAC_STREAMINFO_BYTES];
    uint32_t at = 0;
    if (!read_exact(source, head, 10))
        return 0;
    uint32_t tag = cfw_flac_id3v2_bytes(head, 10);
    if (tag) {
        if (source->stream->vtable->seek(source->stream, tag, 0) != 0 ||
            !read_exact(source, head, 4))
            return 0;
        at = tag;
    }
    if (((uint32_t)head[0] << 24 | (uint32_t)head[1] << 16 | (uint32_t)head[2] << 8 |
         head[3]) != CFW_FLAC_MAGIC)
        return 0;
    at += 4;
    if (source->stream->vtable->seek(source->stream, at, 0) != 0)
        return 0;
    int seen = 0, last = 0;
    while (!last) {
        if (!read_exact(source, head, 4))
            return 0;
        last = head[0] & 0x80;
        uint32_t length = (uint32_t)head[1] << 16 | (uint32_t)head[2] << 8 | head[3];
        at += 4;
        if ((head[0] & 0x7f) == 0 && !seen) {
            if (length != CFW_FLAC_STREAMINFO_BYTES || !read_exact(source, block, length) ||
                cfw_flac_streaminfo(block, &source->info) != 0)
                return 0;
            seen = 1;
        } else if (!seen) {
            return 0; /* STREAMINFO must come first */
        }
        at += length;
        if (source->stream->vtable->seek(source->stream, at, 0) != 0)
            return 0;
    }
    if (source->info.total == 0)
        return 0; /* no length: the player needs a duration */
    source->data_start = at;
    source->duration_ms = ms_of(source, source->info.total);
    return 1;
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
