/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Host driver for src/formats/source_flac.c (tests/test_flac_dsp_host.py): calls the source's vtable slots the way
 * OSOS's track loader does, over a fake of Apple's buffered file stream.
 *
 *   test_dsp_flac_source FILE [SEEK_MS ...]
 *
 * The source decodes nothing: it hands on each FLAC frame whole, with a filler packet for every further 1,024
 * samples of the frame. Reads the whole track - the frames must be the file's bytes from the first frame to the end,
 * in order, each with its fillers and times - then each SEEK_MS, in this track and in one just opened: the Read after
 * it must begin with the frame that holds the time and go on to the end. Prints "ok <frames> <packets> <duration_ms>
 * <rate> <at36> <at54>" (the frames that need the DSP at 36 / 54 MHz, pace.h's flac_frame_speed), or the failed
 * check, and
 * exits 1. */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "fake_stream.h"
#include "pace.h"

void *cfw_formats_flac_source_new(void);

typedef void (*delete_fn)(void *);
typedef int (*open_fn)(void *, const char *);
typedef int (*seek_fn)(void *, uint32_t);
typedef int (*read_fn)(void *, uint8_t *, int32_t, int, const uint8_t *);
typedef int (*format_fn)(void *, uint8_t *);

#define SLOT(object, index, type) ((type)(*(void *const *const *)(object))[index])
#define BUFFER_BYTES 0x80000      /* the loader's buffer on the iPod */
#define PACKET_FRAMES 1024u

static uint8_t *file;
static uint32_t file_bytes, rate;
static uint64_t total;

/* the frames of the first pass: where each begins in the file, its first sample and its length in samples */
static struct frame { uint32_t offset, block; uint64_t sample; } *frames;
static uint32_t frame_count, frames_at[3];

static void fail(const char *what, uint32_t a, uint32_t b)
{
    printf("%s (%u, %u)\n", what, a, b);
    exit(1);
}

/* A frame's length in samples, from its header. */
static uint32_t block_of(const uint8_t *p)
{
    static const uint16_t blocks[16] = { 0, 192, 576, 1152, 2304, 4608, 0, 0, 256, 512, 1024, 2048, 4096, 8192, 16384, 32768 };
    uint32_t code = p[2] >> 4, number = 1;
    for (uint32_t lead = p[4]; lead & 0x80; lead <<= 1)
        number++;
    if (number > 1)
        number--;                               /* (0xxxxxxx: one byte; 110xxxxx: two; ...) */
    const uint8_t *after = p + 4 + number;
    if (code == 6)
        return after[0] + 1u;
    if (code == 7)
        return (((uint32_t)after[0] << 8) | after[1]) + 1u;
    return blocks[code];
}

static uint32_t ms_of(uint64_t sample)
{
    return (uint32_t)(sample * 1000u / rate);
}

/* Reads to the end. first < 0: the track from its beginning, filling the frame table; otherwise the frame the first
 * packet must be. Returns the packets read. */
static uint32_t play(void *source, int first)
{
    static uint8_t buffer[BUFFER_BYTES];
    static const uint8_t flag = 0;
    uint32_t index = first < 0 ? 0 : (uint32_t)first, packets = 0, fillers_due = 0, at = 0;
    uint64_t sample = first < 0 ? 0 : frames[first].sample;
    for (;;) {
        uint32_t started = ms_of(sample);
        int result = SLOT(source, 5, read_fn)(source, buffer, BUFFER_BYTES, 0, &flag);
        if (result != 0 && result != 1)
            fail("read failed", (uint32_t)result, 0);
        const uint32_t *end = (const uint32_t *)(buffer + BUFFER_BYTES);
        const uint32_t *record = (const uint32_t *)(buffer + BUFFER_BYTES - 0x1c);
        if (fillers_due)
            fail("a frame's fillers split between two reads", index, fillers_due);
        for (uint32_t k = 0; k < end[-2]; k++, record -= 3, packets++) {
            const uint8_t *data = (const uint8_t *)(uintptr_t)record[0];
            uint32_t bytes = record[1];
            if (fillers_due) {
                if (bytes != 4 || memcmp(data, "SM1f", 4) != 0)
                    fail("a filler expected", index, bytes);
                uint32_t block = frames[index - 1].block;
                uint32_t nth = (block + PACKET_FRAMES - 1) / PACKET_FRAMES - fillers_due;
                if (record[2] != ms_of(frames[index - 1].sample + (uint64_t)nth * PACKET_FRAMES))
                    fail("a filler's time", record[2], index);
                fillers_due--;
                continue;
            }
            if (bytes < 16 || data[0] != 0xff || (data[1] & 0xfe) != 0xf8)
                fail("not a frame", index, bytes);
            if (first < 0) {
                if (index == 0) {
                    /* the first frame: wherever these bytes are in the file, after the metadata */
                    for (at = 4; at + bytes <= file_bytes && memcmp(file + at, data, bytes) != 0; at++)
                        ;
                }
                frames = realloc(frames, (index + 1) * sizeof *frames);
                frames[index].offset = at;
                frames[index].sample = sample;
                frames[index].block = block_of(data);
                frame_count = index + 1;
                frames_at[flac_frame_speed(data, bytes)]++;
            } else if (index >= frame_count) {
                fail("a frame past the last", index, frame_count);
            }
            const struct frame *frame = &frames[index];
            if (frame->offset + bytes > file_bytes || memcmp(file + frame->offset, data, bytes) != 0)
                fail("the frame is not the file's bytes there", index, frame->offset);
            if (index + 1 < frame_count && frames[index + 1].offset != frame->offset + bytes)
                fail("the frame's length", index, bytes);
            if (frame->block == 0 || frame->block != block_of(data))
                fail("the frame's block size", index, frame->block);
            if (record[2] != ms_of(frame->sample))
                fail("the frame's time", record[2], ms_of(frame->sample));
            fillers_due = (frame->block + PACKET_FRAMES - 1) / PACKET_FRAMES - 1;
            at = frame->offset + bytes;
            sample = frame->sample + frame->block;
            index++;
        }
        if (end[-1] != 0 || end[-3] != started || end[-4] != ms_of(sample) - started)
            fail("the read's trailer", end[-3], end[-4]);
        if (result == 1)
            break;
        if (end[-2] == 0)
            fail("a read with no packet and no end", index, 0);
    }
    if (fillers_due)
        fail("the track ended inside a frame's fillers", index, fillers_due);
    if (at != file_bytes)
        fail("the frames do not reach the end of the file", at, file_bytes);
    if (sample != total)
        fail("the frames' samples are not the track's", (uint32_t)sample, (uint32_t)total);
    return packets;
}

int main(int argc, char **argv)
{
    if (argc < 2)
        return 2;
    FILE *in = fopen(argv[1], "rb");
    if (!in)
        return 2;
    fseek(in, 0, SEEK_END);
    file_bytes = (uint32_t)ftell(in);
    fseek(in, 0, SEEK_SET);
    file = malloc(file_bytes + 1);
    if (fread(file, 1, file_bytes, in) != file_bytes)
        return 2;
    fclose(in);

    void *source = cfw_formats_flac_source_new();
    if (SLOT(source, 2, open_fn)(source, argv[1]) != 0)
        fail("open failed", 0, 0);
    static uint32_t words[0x80];
    if (SLOT(source, 6, format_fn)(source, (uint8_t *)words) != 0)
        fail("format failed", 0, 0);
    const uint8_t *out = (const uint8_t *)words;
    const uint8_t *blob = (const uint8_t *)(uintptr_t)words[0x62];
    rate = words[12];
    /* an AAC-LC track (codec 0) of 1,024-sample packets, stereo, with the rate's index in the decoder configuration */
    static const uint32_t rates[12] = { 96000, 88200, 64000, 48000, 44100, 32000, 24000, 22050, 16000, 12000, 11025, 8000 };
    uint32_t config = ((uint32_t)blob[0] << 8) | blob[1], index = (config >> 7) & 15;
    if (words[0] != 1 || out[9] != 0 || words[11] != 2 || words[13] != PACKET_FRAMES || words[0x63] != 2 ||
        (config >> 11) != 2 || ((config >> 3) & 15) != 2 || index < 3 || index > 11 || rates[index] != rate)
        fail("format", rate, config);
    free((void *)(uintptr_t)words[0x62]);
    uint32_t duration = words[1];

    /* a Read the player wants nothing of gives nothing and takes nothing */
    {
        static uint8_t buffer[0x4000];
        static const uint8_t skip = 1;
        int result = SLOT(source, 5, read_fn)(source, buffer, sizeof buffer, 0, &skip);
        const uint32_t *end = (const uint32_t *)(buffer + sizeof buffer);
        if (result != 2 || end[-2] != 0)
            fail("a read with the flag set", (uint32_t)result, end[-2]);
    }

    {
        /* the track's samples: STREAMINFO's total (the file may begin with an ID3v2 tag) */
        uint32_t at = 0;
        if (!memcmp(file, "ID3", 3))
            at = 10 + (((uint32_t)file[6] & 0x7f) << 21 | ((uint32_t)file[7] & 0x7f) << 14 |
                       ((uint32_t)file[8] & 0x7f) << 7 | ((uint32_t)file[9] & 0x7f));
        const uint8_t *si = file + at + 8;
        total = ((uint64_t)(si[13] & 0xf) << 32) | ((uint32_t)si[14] << 24) | ((uint32_t)si[15] << 16) |
                ((uint32_t)si[16] << 8) | si[17];
    }
    if (duration != ms_of(total))
        fail("duration", duration, ms_of(total));
    uint32_t packets = play(source, -1);

    for (int arg = 2; arg < argc; arg++) {
        uint32_t ms = (uint32_t)strtoul(argv[arg], NULL, 0);
        unsigned before = stream_seeks;
        if (SLOT(source, 4, seek_fn)(source, ms) != 0)
            fail("seek failed", ms, 0);
        uint64_t target = (uint64_t)ms * rate / 1000u;
        uint32_t want = 0;
        while (want + 1 < frame_count && frames[want + 1].sample <= target)
            want++;
        play(source, (int)want);
        unsigned warm = stream_seeks - before;
        /* and in a track just opened, as the player seeks into what it has not read: no frame is known yet */
        void *cold = cfw_formats_flac_source_new();
        before = stream_seeks;
        if (SLOT(cold, 2, open_fn)(cold, argv[1]) != 0 || SLOT(cold, 4, seek_fn)(cold, ms) != 0)
            fail("seek in a fresh track failed", ms, 0);
        play(cold, (int)want);
        SLOT(cold, 1, delete_fn)(cold);
        fprintf(stderr, "seek %u: frame %u, %u stream seeks (%u in a fresh track)\n", ms, want, warm,
                stream_seeks - before);
    }
    /* past the end: refused, and the track still reads from where it was */
    if (SLOT(source, 4, seek_fn)(source, duration) == 0)
        fail("a seek to the end taken", duration, 0);

    SLOT(source, 1, delete_fn)(source);
    printf("ok %u %u %u %u %u %u\n", frame_count, packets, duration, rate, frames_at[SPEED_36], frames_at[SPEED_54]);
    return 0;
}
