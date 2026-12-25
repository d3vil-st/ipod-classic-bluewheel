/* SPDX-License-Identifier: GPL-3.0-or-later */
/* The format badge's OSOS-free half (badge.c): what a track is called and
 * its details in words, and the picture. Host-tested: tests/host/test_badge.c. */
#ifndef CFW_BADGE_H
#define CFW_BADGE_H

#include <stdint.h>
#include "badge_font.h"

enum {
    BADGE_NONE = 0, BADGE_FLAC, BADGE_ALAC, BADGE_WAV, BADGE_AIFF, BADGE_AAC, BADGE_HE_AAC,
    BADGE_MP3, BADGE_OPUS, BADGE_VORBIS, BADGE_AUDIBLE, BADGE_FORMATS
};

struct badge_track {
    uint32_t format;   /* BADGE_* */
    uint32_t rate;     /* Hz */
    uint32_t bits;     /* a sample's, 0 unknown */
    uint32_t bit_rate; /* bits a second */
};

static const struct {
    const char *name;
    uint32_t colour; /* of the name's half, and nothing else of it */
    uint8_t lossless;
} badge_formats[BADGE_FORMATS] = {
    [BADGE_FLAC] = {"FLAC", 0x2668d4, 1},     [BADGE_ALAC] = {"ALAC", 0x7a48c4, 1},
    [BADGE_WAV] = {"WAV", 0x108694, 1},       [BADGE_AIFF] = {"AIFF", 0x108694, 1},
    [BADGE_AAC] = {"AAC", 0x2c8c3a, 0},       [BADGE_HE_AAC] = {"HE-AAC", 0x2c8c3a, 0},
    [BADGE_MP3] = {"MP3", 0xcc600a, 0},       [BADGE_OPUS] = {"Opus", 0xcc2c78, 0},
    [BADGE_VORBIS] = {"Vorbis", 0xbe2c28, 0}, [BADGE_AUDIBLE] = {"Audible", 0x585a60, 0},
};

#define BADGE_WIDTH  156 /* from the song's column to the screen's edge */
#define BADGE_HEIGHT 15
#define BADGE_TEXT   32

static inline char *badge_number(char *out, uint32_t value)
{
    char digits[10];
    int count = 0;
    do
        digits[count++] = (char)('0' + value % 10);
    while (value /= 10);
    while (count)
        *out++ = digits[--count];
    return out;
}

static inline char *badge_words(char *out, const char *words)
{
    while (*words)
        *out++ = *words++;
    return out;
}

/* What the library says of a track, kept in memory: known as the title is,
 * a second or more before the file is open. `name` is the file's, `type`
 * OSOS's code for it, `ours` whether the formats plugin plays FLAC, Opus and
 * Vorbis. The library has no sample size, so a lossless track is its format
 * only: its details are added once the file is open. 0 when it can't be told
 * what the track is. */
#define BADGE_FILE_NAME 36u
#define BADGE_TYPE_AAC  0x1f6u /* the database's 0x33 */
static inline int badge_from_library(const char *name, uint32_t type, uint32_t kilobits,
                                     int ours, struct badge_track *track)
{
    static const struct {
        char extension[5];
        uint8_t format;
    } files[] = {{"mp3", BADGE_MP3},   {"m4a", BADGE_AAC},     {"m4b", BADGE_AAC},
                 {"m4p", BADGE_AAC},   {"wav", BADGE_WAV},     {"aif", BADGE_AIFF},
                 {"aiff", BADGE_AIFF}, {"aa", BADGE_AUDIBLE},  {"aax", BADGE_AUDIBLE},
                 {"flac", BADGE_FLAC}, {"opus", BADGE_OPUS},   {"ogg", BADGE_VORBIS},
                 {"oga", BADGE_VORBIS}};
    uint32_t end = 0, dot = 0, format = BADGE_NONE;
    for (; end < BADGE_FILE_NAME && name[end]; end++)
        if (name[end] == '.')
            dot = end + 1;
    if (!dot || end == BADGE_FILE_NAME)
        return 0;
    for (uint32_t i = 0; i < sizeof files / sizeof files[0]; i++) {
        uint32_t c = 0;
        while (files[i].extension[c] && files[i].extension[c] == (name[dot + c] | 0x20))
            c++;
        if (!files[i].extension[c] && !name[dot + c])
            format = files[i].format;
    }
    if (!ours && (format == BADGE_FLAC || format == BADGE_OPUS || format == BADGE_VORBIS))
        return 0;
    /* AAC and Apple Lossless files are named alike, and HE-AAC has AAC's
     * type; its bit rates are low, a lossless track's mostly high. */
    if (format == BADGE_AAC) {
        if (kilobits >= 450)
            format = BADGE_ALAC;
        else if (type != BADGE_TYPE_AAC || kilobits < 96)
            return 0;
    }
    if (format == BADGE_NONE)
        return 0;
    track->format = format;
    track->rate = track->bits = 0;
    track->bit_rate = kilobits * 1000;
    return 1;
}

/* The bit rate to show of a track that is open: the library's, the average
 * over the file. Of an MP3 with a variable bit rate OSOS has the first
 * frame's. The file's own when the library has none. */
static inline uint32_t badge_bit_rate(uint32_t opened, uint32_t library)
{
    return library ? library : opened;
}

/* Kilobits a second. An Opus track's are counted from its file, whose Ogg
 * pages add some 0.5 %: 193 for an encoder's 192. An MP3's and an AAC's may
 * be one off, as counted from the file's size; some tools that fill the iPod
 * count an MP3's cover in too, so it has at most 320, the most there is. */
static inline uint32_t badge_kilobits(const struct badge_track *track)
{
    static const uint16_t usual[] = {32, 48, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320, 384,
                                     450, 510};
    if (track->format == BADGE_OPUS)
        for (unsigned i = 0; i < sizeof usual / sizeof usual[0]; i++)
            if (track->bit_rate >= usual[i] * 1000u && track->bit_rate <= usual[i] * 1009u)
                return usual[i];
    uint32_t kilobits = (track->bit_rate + 500) / 1000;
    if (track->format == BADGE_MP3 && kilobits > 320)
        return 320;
    if (track->format == BADGE_MP3 || track->format == BADGE_AAC)
        for (unsigned i = 0; i < sizeof usual / sizeof usual[0]; i++)
            if (kilobits + 1 >= usual[i] && kilobits <= usual[i] + 1u)
                return usual[i];
    return kilobits;
}

/* "16-bit  44.1 kHz" for a lossless track, "256 kb/s" for another: Opus is
 * always 48 kHz, and nearly every other one 44.1. */
static inline void badge_details(const struct badge_track *track, char out[BADGE_TEXT])
{
    char *at = out;
    *at = 0;
    if (!badge_formats[track->format].lossless) {
        if (track->bit_rate >= 1000 && track->bit_rate < 10000000)
            *badge_words(badge_number(at, badge_kilobits(track)), " kb/s") = 0;
        return;
    }
    if (track->bits && track->bits <= 64)
        at = badge_words(badge_number(at, track->bits), "-bit");
    if (track->rate && track->rate < 1000000) {
        if (at != out)
            at = badge_words(at, "  ");
        uint32_t rest = (track->rate % 1000 + 5) / 10; /* 44.1, 22.05 */
        at = badge_number(at, track->rate / 1000 + rest / 100);
        rest %= 100;
        if (rest) {
            *at++ = '.';
            *at++ = (char)('0' + rest / 10);
            if (rest % 10)
                *at++ = (char)('0' + rest % 10);
        }
        at = badge_words(at, " kHz");
    }
    *at = 0;
}

static inline int badge_letter(char letter)
{
    for (unsigned i = 0; i < sizeof badge_font / sizeof badge_font[0]; i++)
        if (badge_font[i].letter == letter)
            return (int)i;
    return -1;
}

static inline int badge_text_width(const char *text)
{
    int width = 0;
    for (; *text; text++) {
        int i = badge_letter(*text);
        width += i < 0 ? 0 : badge_font[i].columns;
    }
    return width;
}

/* `t` 256ths of the way from one colour to the other. */
static inline uint32_t badge_mix(uint32_t from, uint32_t to, uint32_t t)
{
    uint32_t out = 0;
    for (int shift = 16; shift >= 0; shift -= 8)
        out |= (((from >> shift & 0xff) * (256 - t) + (to >> shift & 0xff) * t) >> 8) << shift;
    return out;
}

static inline void badge_text(uint32_t out[BADGE_HEIGHT][BADGE_WIDTH], int x, const char *text,
                              uint32_t colour)
{
    for (; *text; text++) {
        int i = badge_letter(*text);
        if (i < 0)
            continue;
        const uint8_t *cover = badge_font_pixels + badge_font[i].at;
        for (int y = 0; y < BADGE_FONT_ROWS; y++)
            for (int c = 0; c < badge_font[i].columns; c++, cover++)
                if (*cover && x + c < BADGE_WIDTH)
                    out[3 + y][x + c] = 0xff000000u |
                                        badge_mix(out[3 + y][x + c], colour, *cover + (*cover >> 7));
        x += badge_font[i].columns;
    }
}

/* The badge at the left of `out`, 0xAARRGGBB not multiplied by alpha, the
 * rest clear: a rounded capsule, the name white on its colour with Apple's
 * gloss, the details grey on nearly white. Returns its columns. */
static inline int badge_picture(uint32_t out[BADGE_HEIGHT][BADGE_WIDTH],
                                const struct badge_track *track)
{
    for (int y = 0; y < BADGE_HEIGHT; y++)
        for (int x = 0; x < BADGE_WIDTH; x++)
            out[y][x] = 0;
    if (track->format == BADGE_NONE || track->format >= BADGE_FORMATS)
        return 0;
    const char *name = badge_formats[track->format].name;
    uint32_t colour = badge_formats[track->format].colour, edge = badge_mix(colour, 0, 72);
    char details[BADGE_TEXT];
    badge_details(track, details);
    int split = badge_text_width(name) + 11, width = split;
    if (details[0])
        width += badge_text_width(details) + 10;
    if (width > BADGE_WIDTH)
        width = BADGE_WIDTH;
    /* a corner's coverage, by the pixel's place from it: a radius of 4 */
    static const uint8_t corner[4][4] = {{0, 26, 158, 236}, {26, 215, 255, 255},
                                         {158, 255, 255, 255}, {236, 255, 255, 255}};
    for (int y = 0; y < BADGE_HEIGHT; y++) {
        int v = y < BADGE_HEIGHT - 1 - y ? y : BADGE_HEIGHT - 1 - y;
        for (int x = 0; x < width; x++) {
            int h = x < width - 1 - x ? x : width - 1 - x, named = x < split;
            uint32_t alpha = v < 4 && h < 4 ? corner[v][h] : 255, rgb = 0xf6f7f9;
            /* the gloss: lighter to the middle, the colour, a little lighter at the foot */
            if (named)
                rgb = y < 7 ? badge_mix(colour, 0xffffff, (uint32_t)(118 - 10 * y))
                            : badge_mix(colour, 0xffffff, (uint32_t)(4 * (y - 7)));
            if (v == 0 || h == 0 || (v == 1 && h == 1) || (named && x == split - 1))
                rgb = named ? edge : 0xa8abb1;
            out[y][x] = alpha ? alpha << 24 | rgb : 0;
        }
    }
    badge_text(out, 6, name, 0xffffff);
    badge_text(out, split + 5, details, 0x4a4c52);
    return width;
}

#endif
