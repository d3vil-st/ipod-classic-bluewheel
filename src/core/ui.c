/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "ui.h"
#include "osos.h"

#define ITEM_TYPE 0x4954454du /* 'ITEM' */
#define LIST_TYPE 0x4c697445u /* 'LitE' */

/* An ITEM table in the bank: how many rows, then the rows, each a block. */
struct item_row {
    uint32_t size, kind;
    uint32_t words[0x98 / 4];
};
struct item_table {
    uint32_t count;
    struct item_row rows[];
};
enum { ROW_VISIBLE = 0x64 / 4, ROW_LABEL = 0x68 / 4 };

/* The row's own words, which OSOS reads whenever it draws the list; 0 when
 * the bank has no such row. */
static uint32_t *row_words(const struct cfw_ui_action *action)
{
    uint32_t size = 0;
    struct item_table *table = osos_resource_get(osos_resource_bank(), ITEM_TYPE, action->table,
                                                 &size);
    if (!table || size < sizeof *table + (action->index + 1) * sizeof table->rows[0])
        return 0;
    return table->rows[action->index].words;
}

void cfw_ui_status(const struct cfw_ui_action *action, unsigned int status)
{
    if (status < action->count) {
        uint32_t *row = row_words(action);
        if (row)
            row[ROW_LABEL] = action->labels[status];
        osos_menu_item_changed(action->item);
    }
}

void cfw_ui_show(const struct cfw_ui_action *action, int visible)
{
    uint32_t *row = action && action->table && action->item ? row_words(action) : 0;
    uint32_t shown = visible != 0;
    if (!row || row[ROW_VISIBLE] == shown)
        return;
    /* OSOS keeps a register of the items that can hide, which points at this
     * very word. Its setter also sends what makes an open list count its rows
     * again; "changed" alone only draws them again. */
    if (osos_menu_item_set_visible(action->item, shown))
        return;
    /* Not in the register: the word and the setter's two notifications. */
    row[ROW_VISIBLE] = shown;
    osos_model_notify(osos_ui_resources(), LIST_TYPE, action->item);
    osos_menu_item_changed(action->item);
}
