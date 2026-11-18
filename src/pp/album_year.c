/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Album year on 1.3, as the Classic's
 * src/features/album_year.c and now_playing_year.c: album lists read
 * "{Year} - {Album}", Now Playing's album line "{Album} ({Year})". Albums
 * whose tracks have no year stay as they are.
 *
 * - Capture: every track a list build takes (Browser_BuildFieldList's
 *   SortEntry_GetTrack) gives (its album pool index, its year).
 * - Rows: the album list's label asks Browser_GetAlbumName for album
 *   `index`, whose name is the pool index at browser + 0xc60: its year goes
 *   in front. The quick-nav letter is its own call and stays the album's.
 * - Now Playing: after Apple's album string, the track's own year goes
 *   after it.
 *
 * In the payload (the hooks run from the start). Every track's own year is
 * kept (the last build wins): the pool indexes are made again when the
 * database is. */

#include "pp.h"
#include "sites.h"

#define ALBUM_YEARS_ALLOC OSOS_ALLOC
#include "../features/album_years.h"

/* A word or half-word of one of OSOS's objects. */
#define AT(type, object, offset) (*(type *)((uintptr_t)(object) + (offset)))

enum { NAME_UNITS = 255, PREFIX_UNITS = YEAR_UNITS + 3 };

/* By album pool index: the last list build's year for it. */
static void keep(uint32_t album, uint32_t year)
{
    struct album_year *known = find_year(album);
    if (known && year)
        known->year = year;
    else if (year)
        add_year(album, year);
}

/* --- hooks ---------------------------------------------------------------- */

PATCH_ARM void *cfw_album_year_track(void *entry)
{
    void *track = OSOS_CALL(OSOS_SORT_ENTRY_TRACK, void *(*)(void *))(entry);
    if (track)
        keep(AT(uint32_t, track, OSOS_TRACK_ALBUM_KEY), AT(uint16_t, track, OSOS_TRACK_YEAR));
    return track;
}

PATCH_CALL(OSOS_FIELD_TRACK_CALL, OSOS_SORT_ENTRY_TRACK, cfw_album_year_track);

/* Album `index`'s row label: "YYYY - " in front, in the caller's buffer
 * (512 bytes: the count and 255 units), the name's end cut to fit. */
PATCH_ARM int cfw_album_year_row(void *browser, int index, uint16_t *out)
{
    int status = OSOS_CALL(OSOS_BROWSER_ALBUM_NAME, int (*)(void *, int, uint16_t *))(browser, index,
                                                                                    out);
    if (status || index < 0 || (uint32_t)index >= AT(uint32_t, browser, OSOS_BROWSER_ALBUM_COUNT))
        return status;
    const uint32_t *keys = AT(const uint32_t *, browser, OSOS_BROWSER_ALBUM_KEYS);
    const struct album_year *known = keys ? find_year(keys[index]) : 0;
    if (!known)
        return status;
    unsigned int units = out[0] < NAME_UNITS ? out[0] : NAME_UNITS;
    if (units > NAME_UNITS - PREFIX_UNITS)
        units = NAME_UNITS - PREFIX_UNITS;
    for (unsigned int i = units; i > 0; i--)
        out[PREFIX_UNITS + i] = out[i];
    year_text(&out[1], known->year);
    out[5] = ' ';
    out[6] = '-';
    out[7] = ' ';
    out[0] = (uint16_t)(PREFIX_UNITS + units);
    return status;
}

PATCH_CALL(OSOS_ALBUM_ROW_NAME_CALL, OSOS_BROWSER_ALBUM_NAME, cfw_album_year_row);

/* Now Playing's album line: Apple's, then the track's year after it, the
 * name as TrackRef_GetAlbumText reads it. */
PATCH_ARM void *cfw_album_year_now_playing(void *string, void **ref)
{
    void *result = OSOS_CALL(OSOS_TRACKREF_ALBUM, void *(*)(void *, void **))(string, ref);
    int (*valid)(void *) = *(int (**)(void *))*ref;
    if (!valid(ref) || AT(uint8_t, ref, OSOS_TRACKREF_TYPE) == 2)
        return result;
    void *track = AT(void *, ref, OSOS_TRACKREF_TRACK);
    uint16_t year = track ? AT(uint16_t, track, OSOS_TRACK_YEAR) : 0;
    if (!year)
        return result;
    uint16_t name[1 + NAME_UNITS + PREFIX_UNITS];
    name[0] = 0;
    OSOS_CALL(OSOS_TRACK_ALBUM_NAME, void (*)(void *, uint16_t *))(track, name);
    unsigned int units = name[0] < NAME_UNITS ? name[0] : NAME_UNITS;
    uint16_t *end = &name[1 + units];
    end[0] = ' ';
    end[1] = '(';
    year_text(&end[2], year);
    end[6] = ')';
    OSOS_CALL(OSOS_STRING_ASSIGN_UTF16, void (*)(void *, const uint16_t *, int))(
        string, &name[1], (int)(units + PREFIX_UNITS));
    return result;
}

PATCH_CALL(OSOS_NOW_PLAYING_ALBUM_CALL, OSOS_TRACKREF_ALBUM, cfw_album_year_now_playing);
