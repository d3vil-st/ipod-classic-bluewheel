/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Album year: capture (album, year) as the browser builds its album
 * vector, prefix album-list rows with the year, and append " (Year)" to
 * every media item's album text (Now Playing). CoverFlow stays stock. */
#include "patch.h"
#include "bindings.h"
#include "sites.h"

PATCH_POINTER(OSOS_ALBUM_GROUP_LITERAL, OSOS_BROWSER_ALBUM_GROUP, cfw_album_year_group);
PATCH_POINTER(OSOS_ALBUM_TITLE_SLOT, OSOS_MODEL_ALBUM_TITLE, cfw_album_year_title);
PATCH_POINTER(OSOS_MEDIA_ITEM_ALBUM_TEXT_SLOT, OSOS_MEDIA_ITEM_ALBUM_TEXT,
              cfw_media_item_album_text);
