/* SPDX-License-Identifier: GPL-3.0-or-later */
/* The iPod's FLAC decoder as the iPod runs it, for tests/test_flac_arm.py:
 * src/flac built for the ARM926 with the payload's flags (this driver Thumb,
 * the decoder ARM, Rockbox's arm.S kernels) and run in an emulator. The same
 * frame loop as test_flac.c, the host's portable C build: decode the stream
 * at `data`, check the sample count and (1..2 channels) STREAMINFO's MD5, and
 * write the 16-bit stereo output to `pcm`. Freestanding: no libc. */
#include <stddef.h>

#include "flac.h"
#include "flac_md5.h"

struct flac_arm_report {
    int32_t step; /* 0 ok, 1 open, 2 decode, 3 samples, 4 md5, 5 decoder space */
    int32_t code;
    uint32_t frames;
    uint32_t samples;
};

/* The decoder's state (cfw_flac_decoder_bytes(), ~130 KB). */
static uint64_t decoder_space[180 * 1024 / 8];

/* What GCC may call by itself. */
void *memset(void *dst, int value, size_t size)
{
    uint8_t *d = dst;
    while (size--)
        *d++ = (uint8_t)value;
    return dst;
}

void *memcpy(void *dst, const void *src, size_t size)
{
    uint8_t *d = dst;
    const uint8_t *s = src;
    while (size--)
        *d++ = *s++;
    return dst;
}

static int fail(struct flac_arm_report *report, int step, int code)
{
    report->step = step;
    report->code = code;
    return step;
}

int flac_arm_run(const uint8_t *data, uint32_t size, int16_t *pcm,
                 struct flac_arm_report *report)
{
    report->step = report->code = 0;
    report->frames = report->samples = 0;
    if (cfw_flac_decoder_bytes() > sizeof decoder_space)
        return fail(report, 5, (int)cfw_flac_decoder_bytes());
    struct cfw_flac_decoder *decoder = (struct cfw_flac_decoder *)decoder_space;
    struct cfw_flac_info info;
    int at = cfw_flac_open(data, size, &info);
    if (at < 0)
        return fail(report, 1, at);
    struct cfw_md5 md5;
    cfw_md5_init(&md5);
    while ((uint32_t)at < size) {
        int used = cfw_flac_decode(decoder, &info, data + at, size - (uint32_t)at);
        if (used <= 0)
            return fail(report, 2, used);
        if (info.channels <= 2)
            cfw_md5_samples(&md5, decoder, info.channels, info.bps);
        uint32_t count = cfw_flac_pcm16(decoder, pcm);
        pcm += 2 * count;
        report->samples += count;
        report->frames++;
        at += used;
    }
    if (report->samples != info.total)
        return fail(report, 3, (int)report->samples);
    uint8_t digest[16];
    cfw_md5_final(&md5, digest);
    int known = 0, same = 1;
    for (int i = 0; i < 16; i++) {
        known |= info.md5[i];
        same &= digest[i] == info.md5[i];
    }
    if (info.channels <= 2 && known && !same)
        return fail(report, 4, 0);
    return 0;
}
