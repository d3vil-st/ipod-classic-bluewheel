/* SPDX-License-Identifier: GPL-3.0-or-later */

#include "album_years.h"
#include "now_playing_year.h"
#include "osos.h"
#include "patch.h"

/* Replace the MediaItem class's album_text method so Now Playing (and
 * every other site that reads an item's album text) renders
 * "<Album> (YYYY)" when the track carries a non-zero year.
 *
 * The stock method at OSOS_MEDIA_ITEM_ALBUM_TEXT (0x082989ec) looks
 * like:
 *     if (!valid(item)) { assign_empty_str(out); return; }
 *     uint16_t units_prefix_and_chars[256];
 *     OSOS_RECORD_ALBUM_NAME(item->record, &units_prefix_and_chars);
 *     osos_native_string_assign_utf16(out, &chars[1], units);
 *
 * We replicate that exactly, then prepend " (YYYY)" to the UTF-16 before
 * the final assign. Year lives on the record at offset 0x7a (same read
 * the album_year list hook uses). */

PATCH_ARM void cfw_media_item_album_text(void *item,
                                         struct osos_native_string *out)
{
    /* Match the native prologue: valid() → empty on invalid. */
    if (!osos_media_item_valid((struct osos_media_item *)item)) {
        /* Empty UTF-16 assignment covers the "no track" path. */
        uint16_t empty = 0;
        osos_native_string_assign_utf16(out, &empty, 0);
        return;
    }

    void *record = ((void **)item)[2];  /* item->record at offset 8 */

    /* Fetch the album name UTF-16 the way the native getter does.
     * OSOS_RECORD_ALBUM_NAME writes {units_prefix_u16, char_buf[510B]} into
     * a 512-byte stack buffer. */
    typedef void (*record_album_fn)(void *, uint16_t *);
    uint16_t stock[256];
    stock[0] = 0;
    ((record_album_fn)OSOS_RECORD_ALBUM_NAME)(record, stock);
    uint32_t units = stock[0];
    if (units > 255) units = 255;

    uint16_t year = record ? *(const uint16_t *)((const uint8_t *)record + 0x7a) : 0;
    if (!year) {
        osos_native_string_assign_utf16(out, &stock[1], (int32_t)units);
        return;
    }

    /* Build "<album> (YYYY)" — 255 chars + 7 chars suffix = 262. */
    uint16_t buffer[262];
    for (uint32_t i = 0; i < units; i++)
        buffer[i] = stock[1 + i];
    uint16_t *p = buffer + units;
    p[0] = ' '; p[1] = '('; p += 2;
    year_text(p, year);
    p += YEAR_UNITS;
    p[0] = ')';
    osos_native_string_assign_utf16(out, buffer, (int32_t)(units + 7));
}
