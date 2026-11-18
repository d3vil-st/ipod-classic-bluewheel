/* SPDX-License-Identifier: GPL-3.0-or-later */
/* The track's rating on Now Playing, under the album, as the Classic shows it. The build gives the song-line Views
 * five picture elements in a row under the album (toolkit/pp502x.py
 * splice_rating_views), 'BMap' CFW_RATING_COVER.. beside the cover and
 * CFW_RATING_CENTRED.. without it, so that:
 *
 * - the lookup (lookup.c) answers each slot with our star (an anti-aliased
 *   blue star, toolkit/pp_rating.py) or a blank: beside the cover the stars
 *   fill from the left, under the centred lines from the middle;
 * - the main provider's notify, when it sends the stock rating (every song
 *   change), sends the slots too, to the objects their lookups started from
 *   (the screen's, which the elements listen to), so they follow.
 *
 * The rating is the main provider's own (MainProvider_GetRatingRange): asked
 * through the lookup from a song line's context the rating has no answer. The
 * fonts have no star of their own (CJK.ttf's U+2605 is a blocky 18 px strike).
 *
 * In the payload: the screens ask from the start, before CFW_EXTRA. */

#include "pp.h"
#include "sites.h"

typedef void (*notify_fn)(void *, uint32_t, uint32_t);
typedef const uint32_t *(*rating_fn)(void *);

extern const uint32_t cfw_rating_star[], cfw_rating_blank[]; /* rating_bitmaps.c */

/* The main provider, as its notify last saw it (cfw_provider_notify). Set by
 * the first song. */
static void *main_provider;

static uint32_t stars(void)
{
    uint32_t count = 0;
    if (main_provider)
        count = OSOS_CALL(OSOS_MAIN_PROVIDER_RATING, rating_fn)(main_provider)[0];
    return count <= CFW_RATING_SLOTS ? count : 0;
}

/* The objects each layout's slots were looked up through: an element hears
 * the notifies of the object its lookup started from, not of the main
 * provider, which never answered it. */
static void *cover_context, *centred_context;

/* Slot `id`'s picture: the star or the blank (a blank, not no answer: a
 * picture with none keeps what it had). */
const void *cfw_rating_slot(void *context, uint32_t id)
{
    uint32_t count = stars(), first = 0, slot = id - CFW_RATING_COVER;
    if (id >= CFW_RATING_CENTRED) {
        centred_context = context;
        slot = id - CFW_RATING_CENTRED;
        first = (CFW_RATING_SLOTS - count) / 2;
    } else {
        cover_context = context;
    }
    return slot >= first && slot < first + count ? cfw_rating_star : cfw_rating_blank;
}

static void notify_slots(void *object, uint32_t first)
{
    if (object)
        for (uint32_t slot = 0; slot < CFW_RATING_SLOTS; slot++)
            OSOS_CALL(OSOS_NOTIFY, notify_fn)(object, CFW_TYPE_BMAP, first + slot);
}

PATCH_ARM void cfw_provider_notify(void *provider, uint32_t type, uint32_t id)
{
    main_provider = provider;
    OSOS_CALL(OSOS_NOTIFY, notify_fn)(provider, type, id);
    if (type == CFW_TYPE_CNTL && id == OSOS_PROPERTY_RATING) {
        notify_slots(cover_context, CFW_RATING_COVER);
        notify_slots(centred_context, CFW_RATING_CENTRED);
    }
}

PATCH_POINTER(OSOS_PROVIDER_NOTIFY_SLOT, OSOS_NOTIFY, cfw_provider_notify);
