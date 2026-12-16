/* SPDX-License-Identifier: GPL-3.0-or-later */
/* For the debug plugin and the features' debug sidecars: numbers in a text
 * page. A page's text is resources, fixed when the plugin is built; where a
 * number goes, the text has a placeholder of eight characters: "@@", a tag
 * of three, three more ("@@CKT___"). cfw_debug_slot finds it in the bank's
 * copy of the plugin's Strs (once: the digits written there take its place),
 * cfw_debug_hex writes a value there as eight hex digits. A page shows what
 * its Strs hold when it opens. */
#ifndef CFW_PLUGIN_DEBUG_H
#define CFW_PLUGIN_DEBUG_H

#include "osos.h"

#define CFW_DEBUG_SEARCHED_IDS 0x100u /* a page's Strs are among its block's first IDs */

static inline volatile char *cfw_debug_slot(uint32_t first_id, const char *tag)
{
    void *bank = osos_resource_bank();
    for (uint32_t id = first_id; id < first_id + CFW_DEBUG_SEARCHED_IDS; id++) {
        uint32_t size = 0;
        volatile char *text = osos_resource_get(bank, 0x53747220u /* 'Str ' */, id, &size);
        for (uint32_t i = 0; text && i + 8 <= size; i++)
            if (text[i] == '@' && text[i + 1] == '@' && text[i + 2] == tag[0] &&
                text[i + 3] == tag[1] && text[i + 4] == tag[2])
                return text + i;
    }
    return 0;
}

static inline void cfw_debug_hex(volatile char *slot, uint32_t value)
{
    static const char digits[] = "0123456789ABCDEF";
    for (uint32_t digit = 0; slot && digit < 8; digit++)
        slot[digit] = digits[value >> (28 - 4 * digit) & 15];
}

#endif
