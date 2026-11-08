/* SPDX-License-Identifier: GPL-3.0-only */
/* The page engine's hooks (pp.h, struct cfw_ui_engine): the row the owner
 * selects and the display service's find, handed to the engine, which is
 * linked in (CFW Info) or in CFW_EXTRA (the generated pages), published in
 * its ABI once it has started. Without it the hooks are Apple's. */

#include "pp.h"
#include "sites.h"

struct cfw_boot_trace cfw_boot_trace;


/* A menu list's activate (the row the owner selected): the engine notes it,
 * then on to Apple's, which sends the row's 'MnuC' to the script. Rows are
 * told apart by their label, as in iPodFirm's album-artists. */
PATCH_ARM int cfw_menu_activate(void *list, int row)
{
    const struct cfw_ui_engine *engine = cfw_engine();
    void *menu = *(void **)((char *)list + OSOS_MENU_LIST_MENU);
    char *item = engine && menu ? OSOS_CALL(OSOS_MENU_ITEM_AT, char *(*)(void *, int))(menu, row)
                                : 0;
    const char *data = item ? *(const char **)(item + 0x10) : 0;
    if (engine)
        engine->selected(data ? *(const uint16_t *)(data + 0x14) : 0,
                         *(const uint16_t *)((char *)list + OSOS_MENU_LIST_ID));
    return OSOS_CALL(OSOS_MENU_ACTIVATE, int (*)(void *, int))(list, row);
}

PATCH_POINTER(OSOS_MENU_ACTIVATE_SLOT, OSOS_MENU_ACTIVATE, cfw_menu_activate);

/* A menu list's select (the cursor moved to `row`): Apple's, then the engine
 * hears where the cursor rests, as the Classic's delayedselected. */
PATCH_ARM void cfw_menu_select(void *list, int row)
{
    OSOS_CALL(OSOS_MENU_SELECT, void (*)(void *, int))(list, row);
    const struct cfw_ui_engine *engine = cfw_engine();
    if (engine)
        engine->rested(*(const uint16_t *)((char *)list + OSOS_MENU_LIST_ID), row);
}

PATCH_POINTER(OSOS_MENU_SELECT_SLOT, OSOS_MENU_SELECT, cfw_menu_select);

/* The display service's find: the engine may send it to a page of ours. If
 * that page is not there (the deck was made before the engine started), the
 * stock screen opens as before. */
PATCH_ARM void *cfw_view_find(void *service, void *root, int id, void *arg)
{
    typedef void *(*find_fn)(void *, void *, int, void *);
    const struct cfw_ui_engine *engine = cfw_engine();
    int ours = engine ? engine->find(id) : id;
    void *view = 0;
    if (ours != id) {
        cfw_boot_trace.shows++;
        if ((view = OSOS_CALL(OSOS_VIEW_FIND, find_fn)(service, root, ours, arg)))
            cfw_boot_trace.found++;
    }
    return view ? view : OSOS_CALL(OSOS_VIEW_FIND, find_fn)(service, root, id, arg);
}

PATCH_POINTER(OSOS_VIEW_FIND_SLOT, OSOS_VIEW_FIND, cfw_view_find);
PATCH_POINTER(OSOS_VIEW_FIND_SLOT_2, OSOS_VIEW_FIND, cfw_view_find);
