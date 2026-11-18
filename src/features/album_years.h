/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Which year each album is from, kept while OSOS's browser goes through the
 * tracks, and a year as text: for the album lists and Now Playing, on the
 * Classic (album_year.c, now_playing_year.c) and on 1.3 (src/pp/album_year.c).
 *
 * The file that keeps years defines ALBUM_YEARS_ALLOC, OSOS's allocator,
 * before it includes this one. */
#ifndef CFW_ALBUM_YEARS_H
#define CFW_ALBUM_YEARS_H
#include <stdint.h>

#define YEAR_UNITS 4

/* The year's four digits, UTF-16; of a longer number the last four. */
static inline void year_text(uint16_t out[YEAR_UNITS], unsigned int year)
{
    for (int i = YEAR_UNITS; i--; year /= 10)
        out[i] = (uint16_t)('0' + year % 10);
}

#ifdef ALBUM_YEARS_ALLOC
/* Lists of albums by a hash of their number. An entry never moves and is
 * never freed, and goes into its list complete, so the UI task can look one
 * up while a database task adds others. */
struct album_year {
    struct album_year *next;
    uint32_t album;
    uint32_t year;
};
#define YEAR_LISTS 128u
#define YEAR_BATCH 128u /* entries per allocation */

static struct album_year *volatile year_lists[YEAR_LISTS];
static struct album_year *year_spare; /* the batch entries come from */
static uint32_t year_spares;

static struct album_year *find_year(uint32_t album)
{
    struct album_year *entry = year_lists[(album ^ album >> 7 ^ album >> 14) % YEAR_LISTS];
    while (entry && entry->album != album)
        entry = entry->next;
    return entry;
}

static void add_year(uint32_t album, uint32_t year)
{
    if (!year_spares) {
        year_spare = ((void *(*)(uint32_t))ALBUM_YEARS_ALLOC)(YEAR_BATCH * sizeof *year_spare);
        if (!year_spare)
            return; /* the album goes without */
        year_spares = YEAR_BATCH;
    }
    struct album_year *entry = &year_spare[--year_spares];
    struct album_year *volatile *list =
        &year_lists[(album ^ album >> 7 ^ album >> 14) % YEAR_LISTS];
    entry->album = album;
    entry->year = year;
    entry->next = *list;
    __asm__ volatile("" : : : "memory"); /* complete before it can be found */
    *list = entry;
}
#endif
#endif
