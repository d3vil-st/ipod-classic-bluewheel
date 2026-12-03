/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Additional formats: ".flac" tracks handed to the audio DSP instead of a decoder on the ARM.
 *
 * An audio source of our own, called as Apple's are (the slots below), that does not decode. It describes the track
 * as an AAC stream of 1024-sample packets and gives the player each FLAC frame whole as one packet, followed by a
 * four-byte filler packet for every further 1024 samples the frame holds. The player hands packets to SM1 one per
 * call and starts the DSP each time, so a decoder there that reads a frame on its first start and puts out 1024
 * samples per start gets exactly the starts it needs. The hooks (formats.c) put that decoder in place of Apple's AAC
 * program for such a track, reset the DSP's input before each call and pass a filler on as a start without input.
 *
 * The frames are found without decoding: a frame ends where the next header (sync code, sane fields, CRC-8) begins
 * and the CRC-16 over everything before it matches. Seeking lands on a frame boundary.
 *
 * Streams the DSP program takes: 8, 12, 16, 20 or 24 bits (16 bits come out: longer samples lose their low bits),
 * 1 or 2 channels, blocks of up to 4096 samples, up to 48 kHz, frames of up to 0x5f00 bytes (OSOS's input buffer),
 * and in stereo a predictor order it decodes in time at the stream's rate (keeps_pace). */
#if defined(CFW_HOST_TEST) || defined(CFW_FEATURE_FORMATS)
#include <stdint.h>
#if !defined(CFW_HOST_TEST)
#include "patch.h"
#include "bindings.h"
#include "sites.h"
#endif
/* Where the DSP driver's frame submit is hooked. */
#if defined(CFW_HOST_TEST) || (defined(OSOS_SOURCE_FACTORY) && defined(OSOS_SM1_SUBMIT))
#include "osos_stream.h"
#include "seek_index.h"

enum {
    SOURCE_OK = 0,
    SOURCE_END = 1,      /* Read: the stream ended in this buffer */
    SOURCE_SKIPPED = 2,  /* Read: the caller's flag asked for no data */
    SOURCE_FAIL = 3,
};
#define PACKET_FRAMES   1024u
#define MAX_BLOCK       4096u
#define AAC_CODEC_ID    0u
#define READ_PACKETS    0x600u    /* a Read fills the loader's buffer, up to as many packets as Apple's MP4 source:
                                     the loader comes back by buffers, and every visit starts the disk */
#define FILLER_BYTES    4u
#define FILLER_WORD     0x66314d53u /* "SM1f": what a filler packet holds */

/* Input window, as flac/flac_core.h keeps it: every byte at an address congruent to its file offset modulo
 * INPUT_ALIGN and whole INPUT_CHUNK reads, because the file stream may DMA straight into the buffer. */
#define INPUT_BYTES     0x10000u
#define INPUT_KEEP      0x8000u
#define INPUT_ALIGN     64u
#define INPUT_CHUNK     0x200u
#define RESYNC_LIMIT    0x40000u
/* Seeking (seek_track): looks at most, of which the first are guesses from the time; how far before the guess a
 * look starts; and how close a frame must be to the target to read on from it. */
#define SEEK_LOOKS      16u
#define SEEK_GUESSES    4u
#define SEEK_EARLY      0x6000u
#define SEEK_NEAR_MS    1500u

struct sm1flac_source {
    const void *const *vtable;
    struct osos_stream *stream;
    uint32_t rate, channels, bps, min_block, max_frame;
    uint64_t total;
    uint32_t duration_ms;
    uint32_t data_start;
    uint32_t file_size;
    uint8_t *input_memory;
    uint8_t *input;
    uint32_t input_file;      /* file offset of input[0], a multiple of INPUT_ALIGN */
    uint32_t input_len, input_at;
    uint8_t input_eof;
    uint64_t sample;          /* of the next frame to hand out */
    struct seek_index index;  /* frames read in order: where each starts and its first sample (seek_index.h) */
    uint32_t seek_ms;         /* a Seek not done yet: its time (seek_pending), done by the next Read */
    uint8_t seek_pending;
};

struct frame_header {
    uint32_t bytes;           /* of the header, its CRC-8 included */
    uint32_t block;           /* samples */
    uint64_t number;          /* frame number, or first sample for variable block sizes */
    uint8_t variable;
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
    if (out > in && out < in + size) {
        while (size--)
            out[size] = in[size];
        return;
    }
    while (size--)
        *out++ = *in++;
}

/* --- checksums ---------------------------------------------------------- */

static uint16_t crc16_table[256];
static uint8_t crc16_ready;

static void crc16_init(void)
{
    if (crc16_ready)
        return;
    for (uint32_t i = 0; i < 256; i++) {
        uint32_t crc = i << 8;
        for (int bit = 0; bit < 8; bit++)
            crc = (crc & 0x8000u) ? (crc << 1) ^ 0x8005u : crc << 1;
        crc16_table[i] = (uint16_t)crc;
    }
    crc16_ready = 1;
}

static uint8_t crc8(const uint8_t *data, uint32_t size)
{
    uint32_t crc = 0;
    while (size--) {
        crc ^= *data++;
        for (int bit = 0; bit < 8; bit++)
            crc = (crc & 0x80u) ? (crc << 1) ^ 0x07u : crc << 1;
    }
    return (uint8_t)crc;
}

/* --- frames ------------------------------------------------------------- */

/* The frame header at p[0..left): 1 and *out, or 0 if this is not one (or it does not fit). */
static int parse_frame_header(const uint8_t *p, uint32_t left, struct frame_header *out)
{
    static const uint16_t blocks[16] = { 0, 192, 576, 1152, 2304, 4608, 0, 0,
                                         256, 512, 1024, 2048, 4096, 8192, 16384, 32768 };
    if (left < 6 || p[0] != 0xff || (p[1] & 0xfe) != 0xf8)
        return 0;
    uint32_t block_code = p[2] >> 4, rate_code = p[2] & 0xf;
    uint32_t channel_code = p[3] >> 4, size_code = (p[3] >> 1) & 7;
    if (block_code == 0 || rate_code == 15 || channel_code > 10 || size_code == 3 || size_code == 7 ||
        (p[3] & 1))
        return 0;
    uint32_t at = 4, extra = 0;
    uint32_t first = p[at++];
    while (first & (0x80u >> extra))
        extra++;
    if (extra == 1 || extra > 7)
        return 0;
    uint64_t number = extra ? (first & (0xffu >> (extra + 1))) : first;
    for (uint32_t i = 1; i < extra; i++) {
        if (at >= left || (p[at] & 0xc0) != 0x80)
            return 0;
        number = (number << 6) | (p[at++] & 0x3f);
    }
    uint32_t block = blocks[block_code];
    if (block_code == 6) {
        if (at >= left)
            return 0;
        block = p[at++] + 1u;
    } else if (block_code == 7) {
        if (at + 1 >= left)
            return 0;
        block = (((uint32_t)p[at] << 8) | p[at + 1]) + 1u;
        at += 2;
    }
    if (rate_code == 12)
        at += 1;
    else if (rate_code == 13 || rate_code == 14)
        at += 2;
    if (at >= left || crc8(p, at) != p[at])
        return 0;
    out->bytes = at + 1;
    out->block = block;
    out->number = number;
    out->variable = p[1] & 1;
    return 1;
}

/* --- input (flac/flac_core.h's window) ----------------------------------- */

static int input_seek(struct sm1flac_source *source, uint32_t offset)
{
    source->input_file = offset & ~(INPUT_ALIGN - 1);
    source->input_len = source->input_at = offset - source->input_file;
    source->input_eof = 0;
    return source->stream->vtable->seek(source->stream, offset, 0);
}

static void input_fill(struct sm1flac_source *source)
{
    uint32_t left = source->input_len - source->input_at;
    if (left >= INPUT_KEEP || source->input_eof)
        return;
    uint32_t from = source->input_at & ~(INPUT_ALIGN - 1);
    copy(source->input, source->input + from, source->input_len - from);
    source->input_file += from;
    source->input_at -= from;
    source->input_len -= from;
    for (;;) {
        uint32_t room = (INPUT_BYTES - source->input_len) & ~(INPUT_CHUNK - 1);
        if (room == 0)
            break;
        int32_t got = source->stream->vtable->read(source->stream, source->input + source->input_len, room, 2);
        if (got <= 0) {
            source->input_eof = 1;
            break;
        }
        source->input_len += (uint32_t)got;
    }
}

/* The frame at input_at: its size and header, 1; or 0 when what is there is not a whole frame. A frame ends at
 * the next header, or at the end of the file, where the CRC-16 of all before its last two bytes matches them. */
static int frame_at(struct sm1flac_source *source, struct frame_header *header, uint32_t *size)
{
    const uint8_t *p = source->input + source->input_at;
    uint32_t left = source->input_len - source->input_at;
    if (!parse_frame_header(p, left, header) || header->block > MAX_BLOCK)
        return 0;
    uint32_t limit = left < INPUT_KEEP ? left : INPUT_KEEP;
    uint32_t crc = 0, before = 0, before2 = 0;   /* over p[0..i), p[0..i-1), p[0..i-2) */
    for (uint32_t i = 0; i <= limit; i++) {
        if (i >= header->bytes + 3) {
            int ends = i == left ? source->input_eof : 0;
            struct frame_header next;
            if (!ends && i + 1 < left && p[i] == 0xff && (p[i + 1] & 0xfe) == 0xf8)
                ends = parse_frame_header(p + i, left - i, &next);
            if (ends && before2 == (((uint32_t)p[i - 2] << 8) | p[i - 1])) {
                *size = i;
                return 1;
            }
        }
        if (i == limit)
            break;
        before2 = before;
        before = crc;
        crc = ((crc << 8) ^ crc16_table[((crc >> 8) ^ p[i]) & 0xff]) & 0xffffu;
    }
    return 0;
}

/* Move input_at to the next whole frame. 1 with its header and size, 0 at the end of the stream. */
static int next_frame(struct sm1flac_source *source, struct frame_header *header, uint32_t *size)
{
    uint32_t skipped = 0;
    for (;;) {
        input_fill(source);
        if (source->input_len - source->input_at < 8)
            return 0;
        if (frame_at(source, header, size))
            return 1;
        source->input_at++;
        if (++skipped > RESYNC_LIMIT)
            return 0;
    }
}

static uint64_t first_sample(const struct sm1flac_source *source, const struct frame_header *header)
{
    return header->variable ? header->number : header->number * source->min_block;
}

static uint32_t ms_of(const struct sm1flac_source *source, uint64_t sample)
{
    return (uint32_t)(sample * 1000u / source->rate);
}

/* --- metadata ------------------------------------------------------------ */

static int read_exact(struct sm1flac_source *source, void *buf, uint32_t len)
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

/* The AAC sampling-frequency index of a rate the iPod plays, 0 for any other: its codec has clocks for these nine
 * (OSOS's track bind takes any rate of 8,000..48,000; the codec's clock table has only these). */
static uint32_t rate_index(uint32_t rate)
{
    static const uint16_t rates[9] = { 48000, 44100, 32000, 24000, 22050, 16000, 12000, 11025, 8000 };
    for (uint32_t i = 0; i < 9; i++)
        if (rates[i] == rate)
            return i + 3;
    return 0;
}

/* "fLaC" (after an ID3v2 tag, if any), STREAMINFO first, then to the first frame. */
static int parse_header(struct sm1flac_source *source)
{
    uint8_t head[10], si[34];
    uint32_t at = 0;
    if (!read_exact(source, head, 10))
        return 0;
    if (head[0] == 'I' && head[1] == 'D' && head[2] == '3') {
        at = 10 + (((uint32_t)head[6] & 0x7f) << 21 | ((uint32_t)head[7] & 0x7f) << 14 |
                   ((uint32_t)head[8] & 0x7f) << 7 | ((uint32_t)head[9] & 0x7f));
        if (head[5] & 0x10)
            at += 10;
        if (source->stream->vtable->seek(source->stream, at, 0) != 0 || !read_exact(source, head, 4))
            return 0;
    }
    if (head[0] != 'f' || head[1] != 'L' || head[2] != 'a' || head[3] != 'C')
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
            if (length != sizeof si || !read_exact(source, si, length))
                return 0;
            source->min_block = (uint32_t)si[0] << 8 | si[1];
            uint32_t max_block = (uint32_t)si[2] << 8 | si[3];
            source->max_frame = (uint32_t)si[7] << 16 | (uint32_t)si[8] << 8 | si[9];
            source->rate = (uint32_t)si[10] << 12 | (uint32_t)si[11] << 4 | si[12] >> 4;
            source->channels = ((si[12] >> 1) & 7) + 1u;
            uint32_t bps = source->bps = (((uint32_t)si[12] & 1) << 4 | si[13] >> 4) + 1u;
            source->total = ((uint64_t)(si[13] & 0xf) << 32) | ((uint32_t)si[14] << 24) |
                            ((uint32_t)si[15] << 16) | ((uint32_t)si[16] << 8) | si[17];
            /* (the sample sizes a frame header can name: the program reads the size there) */
            if ((bps != 8 && bps != 12 && bps != 16 && bps != 20 && bps != 24) || source->channels > 2 ||
                max_block > MAX_BLOCK || source->min_block == 0 ||
                !rate_index(source->rate) || source->max_frame > 0x5f00)
                return 0;
            seen = 1;
        } else if (!seen) {
            return 0;
        }
        at += length;
        if (source->stream->vtable->seek(source->stream, at, 0) != 0)
            return 0;
    }
    if (source->total == 0)
        return 0;
    source->data_start = at;
    source->duration_ms = ms_of(source, source->total);
    return 1;
}

/* --- what the DSP decodes in time ---------------------------------------- */

/* The program's time for 4,096 samples of a stereo frame, in 0.1 ms (toolkit/sm1's simulator), by the predictor's
 * order: up to 12 the taps are straight-line code and every rate is in time; above it they are a loop of tap pairs,
 * dearer for samples of more than 16 bits (24-bit ones take the joint pass's wide sums). Mono costs half as much,
 * which is in time at any order. Neither depends on the block size. */
static uint32_t stereo_cost(uint32_t order, uint32_t bps)
{
    if (order <= 12)
        return 0;
    return bps > 16 ? 610u + 27u * (order - 13u) : 448u + 18u * (order - 13u);
}

/* At most 90 % of real time (the device runs ~6 % behind the simulator): cost x rate <= 0.9 x 4,096 x 10,000. */
#define PACE_BUDGET 36864000u
#define ORDER_LOOKS 8u          /* places over the file whose frames are looked at */
#define ORDER_FRAMES 4u         /* frames looked at from each */

/* A stereo track whose predictor (an encoder's own choice past the FLAC subset's order 12, e.g. flac --lax) would
 * cost the DSP more than PACE_BUDGET plays with gaps: it does not open. The order is in each frame's first subframe
 * header, the byte after the frame header (0, the type in six bits - 32 + order - 1 for LPC - and the wasted-bits
 * flag); frames from over the whole file are looked at, as an encoder picks the order frame by frame. 1 = in time. */
static int keeps_pace(struct sm1flac_source *source)
{
    if (source->channels != 2 || stereo_cost(32, source->bps) * source->rate <= PACE_BUDGET)
        return 1;
    uint32_t span = source->file_size > source->data_start ? source->file_size - source->data_start : 0, highest = 0;
    for (uint32_t k = 0; k < ORDER_LOOKS; k++) {
        if (input_seek(source, source->data_start + (uint32_t)((uint64_t)span * k / ORDER_LOOKS)) != 0)
            return 0;
        struct frame_header header;
        uint32_t size;
        for (uint32_t n = 0; n < ORDER_FRAMES && next_frame(source, &header, &size); n++) {
            uint32_t type = (uint32_t)(source->input[source->input_at + header.bytes] >> 1) & 0x3fu;
            if (type >= 32 && type - 31u > highest)
                highest = type - 31u;
            source->input_at += size;
        }
    }
    return stereo_cost(highest, source->bps) * source->rate <= PACE_BUDGET;
}

/* --- the source's virtual methods (slot numbers as in Apple's vtables) --- */

static void source_release(struct sm1flac_source *source)
{
    if (source->stream) {
        source->stream->vtable->close(source->stream);
        source->stream->vtable->destroy(source->stream);
        source->stream = 0;
    }
    if (source->input_memory)
        cfw_osos_delete(source->input_memory);
    source->input_memory = 0;
    source->input = 0;
}

static struct sm1flac_source *source_destruct(struct sm1flac_source *source)
{
    source_release(source);
    return source;
}

static void source_delete(struct sm1flac_source *source)
{
    if (!source)
        return;
    source_release(source);
    cfw_osos_delete(source);
}

/* Slot 2: Open(path). */
static int open_track(struct sm1flac_source *source, const char *path)
{
    source_release(source);
    crc16_init();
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
    source->input_memory = cfw_osos_new(INPUT_BYTES + INPUT_ALIGN);
    source->input = (uint8_t *)(((uintptr_t)source->input_memory + INPUT_ALIGN - 1) &
                                ~(uintptr_t)(INPUT_ALIGN - 1));
    if (!source->input_memory || !parse_header(source) || !keeps_pace(source) ||
        input_seek(source, source->data_start) != 0) {
        source_release(source);
        return SOURCE_FAIL;
    }
    source->sample = 0;
    seek_index_reset(&source->index);
    return SOURCE_OK;
}

/* A seek to ms (asked by source_seek, done at the next Read): to the frame that holds it. */
static int seek_track(struct sm1flac_source *source, uint32_t ms)
{
    if (!source->stream || ms >= source->duration_ms)
        return SOURCE_FAIL;
    uint64_t target = (uint64_t)ms * source->rate / 1000u;
    source->sample = 0;
    if (target == 0)
        return input_seek(source, source->data_start) == 0 ? SOURCE_OK : SOURCE_FAIL;
    /* [low, high): file offsets with a frame at or before the target at low and everything from high on after
     * it. A look goes where the time says the target should be (a track's bit rate varies little), a frame
     * early; a frame found there within SEEK_NEAR of the target ends the search, and the rest is read forward.
     * After SEEK_GUESSES looks that did not get there the range is halved instead. */
    uint32_t best = source->data_start, low = source->data_start, high = source->file_size;
    uint64_t best_sample = 0, high_sample = source->total;
    /* audio already read: the index's frames around the time (one frame apart: no search at all) */
    seek_index_bounds(&source->index, target, &best, &best_sample, &high, &high_sample);
    low = best;
    struct frame_header header;
    uint32_t size;
    int there = 0;                           /* the input stands at `best` */
    for (uint32_t look = 0; look < SEEK_LOOKS && high - low > INPUT_KEEP; look++) {
        uint32_t at = low + (high - low) / 2;
        if (look < SEEK_GUESSES && high_sample > best_sample) {
            at = low + (uint32_t)((uint64_t)(high - low) * (target - best_sample) / (high_sample - best_sample));
            at = at > low + SEEK_EARLY ? at - SEEK_EARLY : low + 1;
            if (at >= high)
                at = high - 1;
        }
        if (input_seek(source, at) != 0)
            return SOURCE_FAIL;
        there = 0;
        if (!next_frame(source, &header, &size)) {
            high = at;
        } else if (first_sample(source, &header) > target) {
            high = at;
            high_sample = first_sample(source, &header);
        } else {
            uint32_t found = source->input_file + source->input_at;
            there = 1;
            if (found == best)
                break;                       /* the guess fell into the frame we have: it is the one before the target */
            best = found;
            best_sample = first_sample(source, &header);
            low = best;
            if (target - best_sample < (uint64_t)source->rate * SEEK_NEAR_MS / 1000u)
                break;
        }
    }
    if (!there && input_seek(source, best) != 0)
        return SOURCE_FAIL;
    source->sample = best_sample;
    /* Forward to the frame that holds the target. */
    while (next_frame(source, &header, &size)) {
        uint64_t start = first_sample(source, &header);
        source->sample = start;
        if (start + header.block > target)
            break;
        source->input_at += size;
    }
    return SOURCE_OK;
}

/* Slot 5: Read(buf, size, mode, flag). Packets from buf[0]; per packet a {data, length, ms} record, written
 * downwards from buf + ((size - 0x1c) & ~3); the last 16 bytes are {duration ms, start ms, packets, 0}. */
static int read_packets(struct sm1flac_source *source, uint8_t *buf, int32_t size, int mode, const uint8_t *flag)
{
    if (mode != 0 || !buf || !source->stream || size < 0x1c)
        return SOURCE_FAIL;
    uint32_t *record = (uint32_t *)(buf + ((uint32_t)(size - 0x1c) & ~3u));
    uint32_t *end = (uint32_t *)(buf + ((uint32_t)size & ~3u));
    uint32_t start = ms_of(source, source->sample), packets = 0;
    uint8_t *data = buf;
    int result = SOURCE_OK;
    if (*flag == 1) {
        result = SOURCE_SKIPPED;
    } else {
        while (packets + MAX_BLOCK / PACKET_FRAMES <= READ_PACKETS) {
            if (*flag == 1) {
                /* the player wants no more of this Read (a seek, another track), as Apple's MP4 source looks at
                   the flag before every packet */
                result = SOURCE_SKIPPED;
                break;
            }
            struct frame_header header;
            uint32_t bytes;
            if (!next_frame(source, &header, &bytes)) {
                result = SOURCE_END;
                break;
            }
            uint32_t starts = (header.block + PACKET_FRAMES - 1) / PACKET_FRAMES;
            uint32_t need = ((bytes + 3) & ~3u) + FILLER_BYTES;
            if (data + need > (uint8_t *)(record - 3 * starts + 3))
                break;                               /* the next Read takes it */
            source->sample = first_sample(source, &header);
            /* read in order: the frame goes into the seek index */
            seek_index_add(&source->index, source->input_file + source->input_at, source->sample);
            copy(data, source->input + source->input_at, bytes);
            source->input_at += bytes;
            uint8_t *filler = data + ((bytes + 3) & ~3u);
            filler[0] = (uint8_t)FILLER_WORD;
            filler[1] = (uint8_t)(FILLER_WORD >> 8);
            filler[2] = (uint8_t)(FILLER_WORD >> 16);
            filler[3] = (uint8_t)(FILLER_WORD >> 24);
            for (uint32_t k = 0; k < starts; k++) {
                record[0] = (uint32_t)(uintptr_t)(k == 0 ? data : filler);
                record[1] = k == 0 ? bytes : FILLER_BYTES;
                record[2] = ms_of(source, source->sample + (uint64_t)k * PACKET_FRAMES);
                record -= 3;
                packets++;
            }
            data += need;
            source->sample += header.block;
        }
    }
    uint32_t stop = ms_of(source, source->sample);
    end[-1] = 0;
    end[-2] = packets;
    end[-3] = start;
    end[-4] = stop - start;
    return result;
}

/* The slots as the player calls them. */
static int source_open(struct sm1flac_source *source, const char *path)
{
    return open_track(source, path);
}

/* Slot 4: Seek(ms) only takes the time, as Apple's MP4 source moves no more than the stream's position (its disk work
 * comes with the next Read): the search reads the file, and with the disk asleep that is a spin-up (~1.7 s), while
 * the player shows the old position until Seek returns (the seek bar jumped back and forth). */
static int source_seek(struct sm1flac_source *source, uint32_t ms)
{
    if (!source->stream || ms >= source->duration_ms)
        return SOURCE_FAIL;
    source->seek_ms = ms;
    source->seek_pending = 1;
    return SOURCE_OK;
}

static int source_read(struct sm1flac_source *source, uint8_t *buf, int32_t size, int mode, const uint8_t *flag)
{
    if (source->seek_pending) {
        source->seek_pending = 0;
        int sought = seek_track(source, source->seek_ms);
        if (sought != SOURCE_OK)
            return sought;
    }
    return read_packets(source, buf, size, mode, flag);
}

/* Slot 6: GetFormat(out), as Apple's MP4 source describes an AAC-LC track: codec id 0, 1024 frames per packet,
 * the decoder configuration (two bytes) in a heap block the caller owns, and the profile bytes its parser leaves
 * (object type 2). */
static int source_format(struct sm1flac_source *source, uint8_t *out)
{
    uint32_t *words = (uint32_t *)out;
    uint32_t config = (2u << 11) | (rate_index(source->rate) << 7) | (2u << 3);
    uint8_t *blob = cfw_osos_new(2);
    if (!blob)
        return SOURCE_FAIL;
    blob[0] = (uint8_t)(config >> 8);
    blob[1] = (uint8_t)config;
    uint64_t bits = (uint64_t)(source->file_size - source->data_start) * 8u * source->rate / source->total;
    words[0] = 1;                                  /* streams */
    words[1] = source->duration_ms;
    out[8] = 0;
    out[9] = AAC_CODEC_ID;
    words[3] = bits < 0x8000 ? 0x8000u : (uint32_t)bits;   /* +0x0c bit rate */
    words[4] = 0;
    words[11] = 2;                                 /* +0x2c channels (the DSP program puts out stereo) */
    words[12] = source->rate;                      /* +0x30 */
    words[13] = PACKET_FRAMES;                     /* +0x34 frames per packet */
    out[0x38] = 0;
    words[0x18] = 0;                               /* +0x60..0x67: the gapless numbers */
    words[0x19] = 0;
    words[0x62] = (uint32_t)(uintptr_t)blob;       /* +0x188 decoder configuration */
    words[0x63] = 2;
    out[0x1b0] = 2;
    out[0x1b1] = 0xff;
    out[0x1b2] = 0xff;
    out[0x1b3] = 0;
    return SOURCE_OK;
}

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

struct sm1flac_source *cfw_formats_flac_source_new(void)
{
    struct sm1flac_source *source = cfw_osos_new(sizeof *source);
    if (source) {
        zero(source, sizeof *source);
        source->vtable = source_vtable;
    }
    return source;
}

#if !defined(CFW_HOST_TEST)
#include "source_ogg.h"
/* a source for each format whose DSP program is built in (formats.c) */
#include "formats.h"
#define FLAC_ARMED() cfw_formats_flac()
#define OPUS_ARMED() cfw_formats_opus()
#define VORBIS_ARMED() cfw_formats_vorbis()

/* Both calls to OSOS's source factory land here (formats_hooks.c): a ".flac" or Ogg file gets one of our sources
 * when the program for it is there; everything else goes to the factory unchanged. */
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

/* Does the file begin as an Ogg stream? The tools that fill the iPod's database take ".flac" files only, so an Ogg
 * Opus or Vorbis track may carry that name: the content decides which source a track gets. */
static int file_is_ogg(const char *path)
{
    uint8_t head[4] = { 0, 0, 0, 0 };
    void *memory = cfw_osos_new(CFW_OSOS_STREAM_BYTES);
    struct osos_stream *stream = memory ? cfw_osos_file_stream(memory, path) : 0;
    if (!stream)
        return 0;
    if (stream->vtable->open(stream) == 0) {
        stream->vtable->read(stream, head, 4, 2);
        stream->vtable->close(stream);
    }
    stream->vtable->destroy(stream);
    return head[0] == 'O' && head[1] == 'g' && head[2] == 'g' && head[3] == 'S';
}

PATCH_ARM int cfw_formats_source_factory(void *owner, const char *path, void **out)
{
    if (path && (cfw_formats_ogg_is_path(path) || is_flac_path(path))) {
        /* An Ogg file gets the Ogg source (source_ogg.c: Opus and Vorbis, each when its program is there), a FLAC
         * file the FLAC source (when the FLAC decoder is). */
        void *source = 0;
        if (file_is_ogg(path)) {
            if (OPUS_ARMED() || VORBIS_ARMED())
                source = cfw_formats_ogg_source_new();
        } else if (is_flac_path(path) && FLAC_ARMED()) {
            source = cfw_formats_flac_source_new();
        }
        if (source) {
            *out = source;
            return 0;
        }
    }
    return OSOS_CALL(OSOS_SOURCE_FACTORY, int (*)(void *, const char *, void **))(owner, path, out);
}
#endif
#endif
#endif
