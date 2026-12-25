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

static void library(const char *file, uint32_t type, uint32_t kilobits, int ours, uint32_t format,
                    const char *expected)
{
    char name[BADGE_FILE_NAME + 4];
    memset(name, '.', sizeof name); /* what follows the field is not read */
    strncpy(name, file, BADGE_FILE_NAME);
    struct badge_track track = {0};
    int known = badge_from_library(name, type, kilobits, ours, &track);
    if (known != (format != BADGE_NONE) || track.format != format) {
        printf("%s is %u, not %u\n", file, track.format, format);
        exit(1);
    }
    if (known)
        details(track, expected);
}

static void from_library(void)
{
    library("F00\\ABCD.mp3", 0x12d, 320, 0, BADGE_MP3, "320 kb/s");
    library("F00\\ABCD.MP3", 0x12e, 97, 0, BADGE_MP3, "96 kb/s");
    library("F00\\ABCD.mp3", 0x12d, 326, 0, BADGE_MP3, "320 kb/s"); /* with a cover */
    library("F00\\ABCD.mp3", 0x12d, 0, 0, BADGE_MP3, "");
    library("F00\\ABCD.m4a", 0x1f6, 128, 0, BADGE_AAC, "128 kb/s");
    library("F00\\ABCD.m4a", 0x1f6, 64, 0, BADGE_NONE, 0);
    library("F00\\ABCD.m4a", 0, 1010, 0, BADGE_ALAC, "");
    library("F00\\ABCD.m4a", 0, 180, 0, BADGE_NONE, 0);
    library("F00\\ABCD.wav", 0, 1411, 0, BADGE_WAV, "");
    library("F00\\ABCD.aif", 0, 1411, 0, BADGE_AIFF, "");
    library("F00\\ABCD.flac", 0, 2900, 1, BADGE_FLAC, "");
    library("F00\\ABCD.flac", 0, 2900, 0, BADGE_NONE, 0);
    library("F00\\ABCD.opus", 0, 257, 1, BADGE_OPUS, "256 kb/s");
    library("F00\\ABCD.opus", 0, 155, 1, BADGE_OPUS, "155 kb/s");
    library("F00\\ABCD.ogg", 0, 157, 1, BADGE_VORBIS, "157 kb/s");
    library("F00\\ABCD.m4v", 0x1f6, 128, 1, BADGE_NONE, 0);
    library("F00\\ABCD", 0x12d, 128, 1, BADGE_NONE, 0);
    library("", 0x12d, 128, 1, BADGE_NONE, 0);
    library("F00\\A name as long as the field.mp3", 0x12d, 128, 1, BADGE_MP3,
            "128 kb/s");
    library("F00\\A name that is cut by the field.mp3", 0x12d, 128, 1, BADGE_NONE, 0);
    if (badge_bit_rate(128000, 167000) != 167000 || badge_bit_rate(156200, 0) != 156200) {
        printf("the wrong bit rate\n");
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
    details((struct badge_track){BADGE_AAC, 44100, 16, 255760}, "256 kb/s");
    details((struct badge_track){BADGE_AAC, 44100, 16, 325000}, "325 kb/s");
    details((struct badge_track){BADGE_MP3, 44100, 16, 364000}, "320 kb/s");
    details((struct badge_track){BADGE_MP3, 22050, 16, 64000}, "64 kb/s");
    details((struct badge_track){BADGE_MP3, 11025, 0, 32000}, "32 kb/s");
    details((struct badge_track){BADGE_OPUS, 48000, 0, 0}, "");
    details((struct badge_track){BADGE_OPUS, 48000, 0, 193050}, "192 kb/s");
    details((struct badge_track){BADGE_OPUS, 48000, 0, 156200}, "156 kb/s");
    details((struct badge_track){BADGE_VORBIS, 44100, 0, 193050}, "193 kb/s");
    details((struct badge_track){BADGE_VORBIS, 0, 0, 0}, "");
    from_library();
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
