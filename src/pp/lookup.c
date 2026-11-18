/* SPDX-License-Identifier: GPL-3.0-or-later */
/* The general resource lookup, wrapped: the page engine answers what is its
 * (our pages' texts, Menus and Views, and the deck with our pages,
 * screens.c), our rows their label and value texts; everything else goes to
 * the stock lookup. It runs for every resource the UI draws, so it stays
 * short. */

#include "pp.h"
#include "sites.h"

void *cfw_lookup_stock(void *provider, uint32_t type, uint32_t id); /* lookup.S */

PATCH_ARM void *cfw_lookup(void *provider, uint32_t type, uint32_t id)
{
#if defined(CFW_SCREENS_EXTRA)
    const struct cfw_ui_engine *engine = cfw_engine();
    if (type == CFW_TYPE_VIEW && (int16_t)id == OSOS_VIEW_DECK) {
        if (cfw_loader_ran)
            cfw_boot_trace.deck_after++;
        else
            cfw_boot_trace.deck_before++;
    }
    void *ours = engine ? engine->resource(provider, type, id) : 0;
    if (ours)
        return ours;
#endif
#if defined(CFW_FEATURE_RATING)
    if (type == CFW_TYPE_BMAP && ((id >= CFW_RATING_COVER && id < CFW_RATING_COVER + CFW_RATING_SLOTS) ||
                                  (id >= CFW_RATING_CENTRED &&
                                   id < CFW_RATING_CENTRED + CFW_RATING_SLOTS)))
        return (void *)cfw_rating_slot(provider, id); /* rating.c */
#endif
    if (type == CFW_TYPE_STR)
        for (const struct cfw_row *const *row = cfw_rows; *row; row++) {
            if ((*row)->label && id == (*row)->label)
                return (void *)(*row)->label_text;
            if ((*row)->value && id == (*row)->value)
                return (void *)(*row)->value_text();
        }
    return cfw_lookup_stock(provider, type, id);
}
