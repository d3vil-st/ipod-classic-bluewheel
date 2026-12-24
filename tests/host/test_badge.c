/* SPDX-License-Identifier: GPL-3.0-or-later */
/* src/features/badge.h: the details in words, every letter there, every badge
 * inside its picture. "test_badge pictures" writes one of each format. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "badge.h"

static void details(struct badge_track track, const char *expected)
{
    char out[BADGE_TEXT];
    badge_details(&track, out);
    if (strcmp(out, expected)) {
        printf("\"%s\", not \"%s\"\n", out, expected);
        exit(1);
    }
}

int main(int argc, char **argv)
{
    static uint32_t out[BADGE_HEIGHT][BADGE_WIDTH];
    if (argc > 1 && !strcmp(argv[1], "pictures")) {
        for (uint32_t f = 1; f < BADGE_FORMATS; f++) {
            badge_picture(out, &(struct badge_track){f, f == BADGE_OPUS ? 48000 : 44100,
                                                     f == BADGE_FLAC ? 24 : 16, 320000});
            fwrite(out, 1, sizeof out, stdout);
        }
        return 0;
    }
    details((struct badge_track){BADGE_FLAC, 44100, 16, 900000}, "16-bit  44.1 kHz");
    details((struct badge_track){BADGE_FLAC, 48000, 24, 2300000}, "24-bit  48 kHz");
    details((struct badge_track){BADGE_ALAC, 44100, 0, 900000}, "44.1 kHz");
    details((struct badge_track){BADGE_AAC, 44100, 16, 255760}, "256 kb/s  44.1 kHz");
    details((struct badge_track){BADGE_MP3, 22050, 16, 64000}, "64 kb/s  22.05 kHz");
    details((struct badge_track){BADGE_MP3, 11025, 0, 32000}, "32 kb/s  11.03 kHz");
    details((struct badge_track){BADGE_OPUS, 48000, 0, 0}, "48 kHz");
    details((struct badge_track){BADGE_OPUS, 48000, 0, 193050}, "192 kb/s  48 kHz");
    details((struct badge_track){BADGE_OPUS, 48000, 0, 156200}, "156 kb/s  48 kHz");
    details((struct badge_track){BADGE_VORBIS, 44100, 0, 193050}, "193 kb/s  44.1 kHz");
    details((struct badge_track){BADGE_VORBIS, 0, 0, 0}, "");
    for (uint32_t f = 0; f < BADGE_FORMATS; f++) {
        struct badge_track track = {f, 22050, 24, 9999000};
        char words[BADGE_TEXT];
        for (const char *c = f ? badge_formats[f].name : ""; *c; c++)
            if (badge_letter(*c) < 0)
                return printf("no letter %c\n", *c), 1;
        badge_details(&track, words);
        for (const char *c = words; *c; c++)
            if (badge_letter(*c) < 0)
                return printf("no letter %c\n", *c), 1;
        int width = badge_picture(out, &track);
        if (width > BADGE_WIDTH || (f && width < 40) || (!f && width))
            return printf("format %u is %d wide\n", f, width), 1;
        if (f == BADGE_HE_AAC || f == BADGE_AUDIBLE)
            continue;
        track.bit_rate = 510000;
        track.rate = 44100;
        badge_details(&track, words);
        if (badge_text_width(badge_formats[f].name ? badge_formats[f].name : "") + badge_text_width(words) + 21 > BADGE_WIDTH)
            return printf("format %u is cut\n", f), 1;
    }
    printf("ok\n");
    return 0;
}
