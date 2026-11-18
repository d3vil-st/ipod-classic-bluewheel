/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Settings rows. The settings object asks get() for a row's value text and
 * calls set() when the row is selected; for our keys these answer, the rest
 * go to the stock methods. Same protocol as iPodFirm's settings items
 * (patches/up-next). Our rows are the ones written in C (cfw_rows) and the
 * page engine's (its generated toggles and actions, screens.c). */

#include "pp.h"

extern const struct cfw_row cfw_info_row, cfw_clicker_row, cfw_bt_row, cfw_ui_root_row;

const struct cfw_row *const cfw_rows[] = {
#if defined(CFW_DEBUG_UI)
    &cfw_info_row,
#endif
#if defined(CFW_FEATURE_CLICKER)
    &cfw_clicker_row,
#endif
#if defined(CFW_FEATURE_BT) && !defined(CFW_UI_PAGES)
    &cfw_bt_row,
#endif
#if defined(CFW_UI_PAGES)
    &cfw_ui_root_row, /* the generated pages' Settings row (pp_menus.py) */
#endif
    0,
};

static const struct cfw_row *row_of(uint32_t key)
{
    for (const struct cfw_row *const *row = cfw_rows; *row; row++)
        if ((*row)->key && (*row)->key == key) /* key 0: a row with the template's key */
            return *row;
    return 0;
}

/* The value of a row: 'prID' wants a pointer to its 'Str ' ID (the object has
 * room at +0x88), 'Str ' the text. */
static int value(void *self, uint32_t op, void *out, uint16_t id, const char *(*text)(void))
{
    if (op == OSOS_SETTINGS_OP_TEXT_ID) {
        uint16_t *slot = (uint16_t *)((char *)self + 0x88);
        *slot = id;
        *(void **)out = slot;
        return 1;
    }
    if (op == OSOS_SETTINGS_OP_TEXT && text) {
        *(const char **)out = text();
        return 1;
    }
    return 0;
}

PATCH_ARM int cfw_settings_get(void *self, uint32_t op, uint32_t key, void *out)
{
    const struct cfw_row *row = row_of(key);
#if defined(CFW_SCREENS_EXTRA)
    const struct cfw_ui_engine *engine = row ? 0 : cfw_engine();
    int answered = engine ? engine->get(self, op, key, out) : -1;
    if (answered >= 0)
        return answered;
#endif
    if (!row)
        return OSOS_CALL(OSOS_SETTINGS_GET, cfw_settings_method)(self, op, key, out);
    if (row->get)
        return row->get(self, op, key, out);
    if (!row->value_text) /* a row that opens a page shows no value */
        return 0;
    return value(self, op, out, row->value, row->value_text);
}

PATCH_ARM int cfw_settings_set(void *self, uint32_t op, uint32_t key, void *value)
{
    const struct cfw_row *row = row_of(key);
#if defined(CFW_SCREENS_EXTRA)
    const struct cfw_ui_engine *engine = row ? 0 : cfw_engine();
    int answered = engine ? engine->set(self, op, key, value) : -1;
    if (answered >= 0)
        return answered;
#endif
    if (!row)
        return OSOS_CALL(OSOS_SETTINGS_SET, cfw_settings_method)(self, op, key, value);
    if (row->set)
        return row->set(self, op, key, value);
    if (row->select)
        row->select();
    void (*notify)(void *, uint32_t, uint32_t) =
        *(void (**)(void *, uint32_t, uint32_t))(*(char **)self + OSOS_SETTINGS_NOTIFY_SLOT);
    notify(self, OSOS_SETTINGS_NOTIFY_BOOL, key);
    return 1;
}
