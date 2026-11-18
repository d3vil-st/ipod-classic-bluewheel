/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef CFW_NOW_PLAYING_YEAR_H
#define CFW_NOW_PLAYING_YEAR_H
#include "osos.h"

/* Hook installed at the MediaItem vtable's album-text slot
 * (OSOS_MEDIA_ITEM_ALBUM_TEXT_SLOT = 0x089a5b84 on 2.0.4). Reproduces the
 * stock behaviour of OSOS_MEDIA_ITEM_ALBUM_TEXT (0x082989ec) — fetches
 * the album name UTF-16 from the record via OSOS_RECORD_ALBUM_NAME, then
 * assigns it to the output native_string — and appends " (YYYY)" when
 * the item's record carries a non-zero year.
 *
 * Only one album_text method exists in the firmware: a scan of every
 * data region found no vtable with slot 21 overriding this address, so
 * one hook catches every call site — Now Playing, Song Info, CoverFlow,
 * and anywhere else that reads an item's album text. */
void cfw_media_item_album_text(void *item, struct osos_native_string *out);

#endif
