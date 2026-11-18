/* SPDX-License-Identifier: GPL-3.0-or-later */
/* "{Year} - {Album}" in the album lists. Albums whose tracks have no year
 * stay as they are.
 *
 * - The year comes from the tracks. The browser makes its album list out of
 *   their records, one call of its album step per record: cfw_album_year_group
 *   goes in front of that and keeps the album's year. The album's name is a
 *   number there, its string's token, and the finished list has the same one.
 * - The row's title comes from the list's model: cfw_album_year_title is that
 *   method, made again with the year in front of the name.
 *
 * Record: +0x34 the album name's token, +0x7a the year, 16 bits (the MediaItem
 * class's year getter reads it there, 0x082989c0 on 2.0.4). */
#include "osos.h"
#include "patch.h"

#define ALBUM_YEARS_ALLOC OSOS_IMPORT_ALLOC
#include "album_years.h"

enum { RECORD_ALBUM = 0x34, RECORD_YEAR = 0x7a };
enum { MODEL_BROWSER = 0x40 };
enum { ALBUM_WORDS = 24 / 4 }; /* an entry of the browser's list; first the token */
enum { NAME_UNITS = 255, PREFIX_UNITS = YEAR_UNITS + 3 };

/* The album step, which takes a 64-bit field mask and the record's place in
 * the list it is making. */
typedef int album_step(void *browser, void *callback, uint64_t fields, uint32_t place,
                       struct osos_media_entry *entry, struct osos_media_record *record,
                       int first);

PATCH_ARM int cfw_album_year_group(void *browser, void *callback, uint64_t fields, uint32_t place,
                                   struct osos_media_entry *entry,
                                   struct osos_media_record *record, int first)
{
    if (record) {
        uint32_t album = *(uint32_t *)((char *)record + RECORD_ALBUM);
        uint16_t year = *(uint16_t *)((char *)record + RECORD_YEAR);
        /* An album's first track with a year decides. */
        if (album && year && !find_year(album))
            add_year(album, year);
    }
    return ((album_step *)OSOS_BROWSER_ALBUM_GROUP)(browser, callback, fields, place, entry,
                                                    record, first);
}

/* The year of the browser's album `index`, 0 for none. */
static uint32_t year_at(const char *browser, int index)
{
    /* A vector: its begin and its end. */
    uint32_t *const *albums = (uint32_t *const *)(browser + OSOS_BROWSER_ALBUMS_OFFSET);
    if (index < 0 || index >= (albums[1] - albums[0]) / ALBUM_WORDS)
        return 0;
    const struct album_year *found = find_year(albums[0][index * ALBUM_WORDS]);
    return found ? found->year : 0;
}

PATCH_ARM void cfw_album_year_title(void *model, int index, struct osos_native_string *out)
{
    /* CoverFlow's albums have the same model, and their names stay as they
     * are: the lists are told by where they call from. */
    uintptr_t caller = (uintptr_t)__builtin_return_address(0);
    int in_list = caller >= OSOS_ALBUM_LIST_LR_LO && caller < OSOS_ALBUM_LIST_LR_HI;
    char *browser = *(char **)((char *)model + MODEL_BROWSER);

    /* OSOS writes a count and then up to 255 units. Read them to where they
     * go behind the year: the count is in the prefix's last unit. */
    uint16_t text[PREFIX_UNITS + NAME_UNITS];
    uint16_t *name = &text[PREFIX_UNITS], *count = name - 1;
    *count = 0;
    if (OSOS_CALL(OSOS_BROWSER_ALBUM_NAME, int (*)(void *, int, uint16_t *, int))(browser, index,
                                                                                 count, 0))
        return; /* no such album: the title stays empty */
    int units = *count < NAME_UNITS ? *count : NAME_UNITS;

    uint32_t year = in_list ? year_at(browser, index) : 0;
    if (!year) {
        osos_native_string_assign_utf16(out, name, units);
        return;
    }
    year_text(text, year);
    text[YEAR_UNITS] = ' ';
    text[YEAR_UNITS + 1] = '-';
    text[YEAR_UNITS + 2] = ' ';
    osos_native_string_assign_utf16(out, text, PREFIX_UNITS + units);
}
