/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Host driver for src/flac (tests/test_flac_host.py):
 *
 *   test_flac FILE [PCM16_OUT]
 *
 * Decodes FILE frame by frame, as the iPod does, checks the sample count and
 * (1..2 channels) STREAMINFO's MD5, and writes the 16-bit stereo output.
 * Prints "rate bps channels frames"; on failure prints the step and code and
 * exits 1. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "flac.h"
#include "flac_md5.h"

static int fail(const char *step, long code)
{
    printf("%s %ld\n", step, code);
    return 1;
}

int main(int argc, char **argv)
{
    if (argc < 2)
        return 2;
    FILE *in = fopen(argv[1], "rb");
    if (!in)
        return 2;
    fseek(in, 0, SEEK_END);
    long size = ftell(in);
    fseek(in, 0, SEEK_SET);
    uint8_t *data = malloc((size_t)size);
    if (fread(data, 1, (size_t)size, in) != (size_t)size)
        return 2;
    fclose(in);
    FILE *out = argc > 2 ? fopen(argv[2], "wb") : NULL;

    struct cfw_flac_info info;
    struct cfw_flac_decoder *decoder = malloc(cfw_flac_decoder_bytes());
    int at = cfw_flac_open(data, (uint32_t)size, &info);
    if (at < 0)
        return fail("open", at);

    struct cfw_md5 md5;
    cfw_md5_init(&md5);
    static int16_t pcm[2 * CFW_FLAC_MAX_BLOCK];
    uint64_t samples = 0;
    unsigned frames = 0;
    while (at < size) {
        int used = cfw_flac_decode(decoder, &info, data + at, (uint32_t)(size - at));
        if (used <= 0)
            return fail("decode", used);
        if (info.channels <= 2)
            cfw_md5_samples(&md5, decoder, info.channels, info.bps);
        uint32_t count = cfw_flac_pcm16(decoder, pcm);
        if (out)
            fwrite(pcm, sizeof pcm[0], 2 * count, out);
        samples += count;
        frames++;
        at += used;
    }
    if (out)
        fclose(out);
    if (samples != info.total)
        return fail("samples", (long)samples);
    static const uint8_t unset[16];
    uint8_t digest[16];
    cfw_md5_final(&md5, digest);
    if (info.channels <= 2 && memcmp(info.md5, unset, 16) && memcmp(digest, info.md5, 16))
        return fail("md5", 0);
    printf("%u %u %u %u\n", info.rate, info.bps, info.channels, frames);
    free(decoder);
    free(data);
    return 0;
}
