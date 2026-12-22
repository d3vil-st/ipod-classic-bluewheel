/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Settings > Plugins: the plugins that are on the iPod, each On or Off for
 * the starts to come. Itself a plugin, the one that always loads, in safe
 * mode too (plugin.h CFW_PLUGIN_ALWAYS): after a start a plugin broke, this
 * is where that plugin is switched off. It has no row of its own.
 *
 * The page is build.py's (plugins_ui: a row per plugin the firmware has,
 * plugins_rows.h naming each row's item and value Str). The rows of the
 * plugins that are not on this iPod are hidden when the plugin loads; a row
 * has Settings > Main Menu's check mark when the store has the plugin on,
 * which the next start follows; choosing the row turns it over (the core
 * writes the store, behind the UI's back: the disk may have to start). The last row restarts the iPod, which is when the
 * choices take effect. Resting on Settings > Plugins shows its panel: the
 * Plugins tile and how many of the rows are on ("Plugins active 10"). */
#include "osos.h"
#include "plugin.h"
#include "plugins_ui.h"

#ifndef CFW_PLUGIN_FIRST_ID
#error "build.py defines CFW_PLUGIN_FIRST_ID, the first of the plugin's resource IDs"
#endif
#define SEARCHED_IDS 0x100u /* the page's ITEM table is among the block's first */
#define ITEM_TYPE 0x4954454du
#define BMAP_TYPE 0x424d6170u

static const struct {
    uint32_t id, item, value;
} rows[] = {
#include "plugins_rows.h"
};
#define ROWS (sizeof rows / sizeof rows[0])

static const struct cfw_core_api *core;

/* The panel's phrase ("Plugins active %d") with the number filled in; at
 * most `room` bytes. */
static void count_text(char *out, uint32_t room, uint32_t on)
{
    const char *format = osos_localized_string(CFW_PL_T_Count);
    if (!format)
        format = "Plugins active %d";
    uint32_t used = 0;
    while (*format && used + 12 < room) {
        if (format[0] != '%' || format[1] != 'd') {
            out[used++] = *format++;
            continue;
        }
        char digits[10];
        uint32_t n = 0, value = on;
        do
            digits[n++] = (char)('0' + value % 10);
        while ((value /= 10) && n < sizeof digits);
        while (n)
            out[used++] = digits[--n];
        format += 2;
    }
    out[used] = 0;
}

/* The panel's text: how many of the rows on this iPod are on. */
static void panel_render(void)
{
    uint32_t on = 0;
    for (uint32_t row = 0; row < ROWS; row++)
        on += (core->installed >> rows[row].id & 1) && !(core->disabled >> rows[row].id & 1);
    char text[48];
    count_text(text, sizeof text, on);
    uint32_t length = 0;
    while (text[length])
        length++;
    osos_resource_set(osos_resource_bank(), 0x53747220u /* 'Str ' */, CFW_PL_Panel_Value, text,
                      length + 1);
    if (core->settings_model)
        osos_model_notify(core->settings_model, OSOS_NOTIFY_ANY, CFW_PL_Panel_Value);
}

/* Show or hide the row of `item`: the visibility word of its block in the
 * page's ITEM table, as the bank holds it (a hidden row is one the generator
 * wrote with that word 0). Before the page is first shown. */
static void row_show(uint32_t item, uint32_t visible)
{
    void *bank = osos_resource_bank();
    for (uint32_t id = CFW_PLUGIN_FIRST_ID; id < CFW_PLUGIN_FIRST_ID + SEARCHED_IDS; id++) {
        uint32_t size = 0;
        uint8_t *table = osos_resource_get(bank, ITEM_TYPE, id, &size);
        if (!table || size < 4)
            continue;
        uint32_t position = 4;
        for (uint32_t i = 0; i < *(uint32_t *)table && position + 8 <= size; i++) {
            uint32_t bytes = *(uint32_t *)(table + position), start = position + 8;
            if (bytes > size || start + bytes > size)
                break;
            if (bytes >= 0x68 && *(uint32_t *)(table + start + 0x30) == item) {
                *(volatile uint32_t *)(table + start + 0x64) = visible;
                return;
            }
            position = (start + bytes + 3) & ~3u;
        }
    }
}

/* A row's check mark, as the model's read of the row's value (the row's
 * binding, toolkit/menus.py toggle style "check"): the image when the plugin
 * is on, the white one (the next id) on the row the list rests on, and
 * nothing when it is off. Rows count as the list shows them. */
static int property(uint32_t type, uint32_t value, uintptr_t *out)
{
    uint32_t shown = 0;
    for (uint32_t row = 0; row < ROWS; row++) {
        if (rows[row].value == value) {
            if (type != BMAP_TYPE)
                return 0;
            if (!(core->disabled >> rows[row].id & 1))
                *out = (uintptr_t)osos_ui_bitmap(CFW_UI_CheckBlack +
                                                 (osos_ui_selected_row() == shown));
            return 1;
        }
        shown += core->installed >> rows[row].id & 1;
    }
    return 0;
}

/* A row's mark changed: the views that show it are told. */
static void row_changed(uint32_t row)
{
    if (core->settings_model)
        osos_model_notify(core->settings_model, OSOS_NOTIFY_ANY, rows[row].value);
}

/* "CFW_PL_Open": the page opens. "CFW_PL_<id>_Toggle": its row was chosen.
 * "CFW_PL_Restart": the last row, for the choices to take effect. */
static int action(void *controller, const char *name, uint32_t argument)
{
    (void)controller;
    (void)argument;
    const char *text = name + sizeof "CFW_PL_" - 1;
    if (*text == 'R')
        core->restart();
    if (*text < '0' || *text > '9')
        return 1;
    uint32_t id = 0;
    while (*text >= '0' && *text <= '9')
        id = id * 10 + (uint32_t)(*text++ - '0');
    for (uint32_t row = 0; row < ROWS; row++) {
        if (rows[row].id != id)
            continue;
        core->set_disabled(core->disabled ^ 1u << id);
        row_changed(row);
        panel_render();
    }
    return 1;
}

int cfw_plugin_init(const struct cfw_core_api *api)
{
    core = api;
    api->actions("CFW_PL_", action);
    api->properties(property);
    return 0;
}

void cfw_plugin_ready(const struct cfw_core_api *api)
{
    for (uint32_t row = 0; row < ROWS; row++)
        if (!(api->installed >> rows[row].id & 1))
            row_show(rows[row].item, 0);
    panel_render();
}
