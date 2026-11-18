/* SPDX-License-Identifier: GPL-3.0-or-later */
/* The FLAC reader both front ends share: the input buffer, frame decoding,
 * sample-exact seeking and the metadata walk. Included by a front end after
 * it defines struct cfw_flac_source (with at least the fields below use:
 * info, duration_ms, data_start, file_size, input_memory, input,
 * input_file, input_len, input_at, input_eof, decoder, pcm, pcm_frames,
 * pcm_at, sample) and its file I/O:
 *
 *   CFW_FLAC_IO_READ(source, buf, len)  bytes read, <= 0 at the end or on error
 *   CFW_FLAC_IO_SEEK(source, offset)    0 when positioned at byte `offset`
 *
 * The Classic's audio source (flac_source.c) reads through Apple's buffered
 * file stream; 1.3's (src/pp/flac_media.c) through its media file. */
#ifndef CFW_FLAC_CORE_H
#define CFW_FLAC_CORE_H

#include <stdint.h>
#include "flac.h"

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
    return CFW_FLAC_IO_SEEK(source, offset);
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
        int32_t got = CFW_FLAC_IO_READ(source, source->input + source->input_len, room);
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

static int read_exact(struct cfw_flac_source *source, void *buf, uint32_t len)
{
    uint8_t *out = buf;
    while (len) {
        int32_t got = CFW_FLAC_IO_READ(source, out, len);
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
        if (CFW_FLAC_IO_SEEK(source, tag) != 0 ||
            !read_exact(source, head, 4))
            return 0;
        at = tag;
    }
    if (((uint32_t)head[0] << 24 | (uint32_t)head[1] << 16 | (uint32_t)head[2] << 8 |
         head[3]) != CFW_FLAC_MAGIC)
        return 0;
    at += 4;
    if (CFW_FLAC_IO_SEEK(source, at) != 0)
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
        if (CFW_FLAC_IO_SEEK(source, at) != 0)
            return 0;
    }
    if (source->info.total == 0)
        return 0; /* no length: the player needs a duration */
    source->data_start = at;
    source->duration_ms = ms_of(source, source->info.total);
    return 1;
}

#endif
