/* SPDX-License-Identifier: GPL-3.0-or-later */
/* What a plugin with menus carries besides its code (plugin.h, the header's
 * resources): its own UI resources, as the payload's (resources.h), and its
 * splices into lists it shares with the stock UI and the other plugins. A
 * plugin can't replace such a list, as a payload does the Settings menu's:
 * the next plugin's copy would drop its row. It says what to add, and the
 * core adds it to the list as the bank has it then (plugin_ui.c). */
#ifndef CFW_PLUGIN_UI_H
#define CFW_PLUGIN_UI_H
#include <stdint.h>
#include "resources.h"

enum {
    /* One block (its size and kind words, the data, the padding) into a block
     * list, after the first block whose item (the data's word 0x30) is the
     * first of `anchors` the list has; at the end when it has none. */
    CFW_SPLICE_INSERT = 1,
    /* Records onto the end of a counted list (a screen's events). */
    CFW_SPLICE_APPEND = 2,
};

struct cfw_splice {
    uint32_t op, type, id;      /* CFW_SPLICE_*, and the list: a stock resource */
    const uint32_t *anchors;
    uint32_t anchor_count;
    struct cfw_resource block;  /* what goes in (its type and id unused) */
    uint32_t count;             /* how many entries that is, for the list's count */
};

struct cfw_plugin_resources {
    const struct cfw_resource *resources;
    uint32_t resource_count;
    const struct cfw_resource_name *names;
    uint32_t name_count;
    const struct cfw_l10n_locale *locales;
    uint32_t locale_count;
    const struct cfw_splice *splices;
    uint32_t splice_count;
    uint32_t scratch;           /* bytes the largest resource or block assembles to */
};

/* A plugin's descriptor (toolkit/menus.py writes it into ui_resources.c). */
extern const struct cfw_plugin_resources cfw_plugin_resources;

#define CFW_UI_TABLES 48 /* the loaded plugins and sidecars that have resources */

/* `splice` applied to the list `current` reads as, `block` being its bytes:
 * the new list into `out` (room for size + block_size) and its size, or 0
 * when `current` is not such a list. */
uint32_t cfw_splice_apply(const uint8_t *current, uint32_t size, const struct cfw_splice *splice,
                          const uint8_t *block, uint32_t block_size, uint8_t *out);
/* Put a loaded plugin's resources into the bank and its splices into their
 * lists. */
void cfw_ui_add(const struct cfw_plugin_resources *table);
#endif
