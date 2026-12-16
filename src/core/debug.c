/* SPDX-License-Identifier: GPL-3.0-or-later */
/* The debug plugin: a developer's switch and page.
 *
 * While it is loaded the loader loads each feature's debug sidecar after the
 * feature (plugin.h), and Settings > CFW Info (src/ui/debug.ui) says what
 * this start loaded: the masks the core hands every plugin, one bit per
 * plugin id (build.py PROFILE_BITS), in hex. The page's text is resources,
 * fixed when the plugin is built; its numbers are written into the bank's
 * copy of them once every plugin is loaded, over the placeholders the text
 * has for them: "@@BW", a letter, three more characters, eight in all for
 * eight digits. */
#include "osos.h"
#include "plugin.h"

#ifndef CFW_PLUGIN_FIRST_ID
#error "build.py defines CFW_PLUGIN_FIRST_ID, the first of the plugin's resource IDs"
#endif
#define SEARCHED_IDS 0x100u /* the page's Strs are among the block's first */

static void fill(char letter, uint32_t value)
{
    static const char digits[] = "0123456789ABCDEF";
    void *bank = osos_resource_bank();
    for (uint32_t id = CFW_PLUGIN_FIRST_ID; id < CFW_PLUGIN_FIRST_ID + SEARCHED_IDS; id++) {
        uint32_t size = 0;
        volatile char *text = osos_resource_get(bank, 0x53747220u /* 'Str ' */, id, &size);
        for (uint32_t i = 0; text && i + 8 <= size; i++) {
            if (text[i] != '@' || text[i + 1] != '@' || text[i + 2] != 'B' ||
                text[i + 3] != 'W' || text[i + 4] != letter)
                continue;
            for (uint32_t digit = 0; digit < 8; digit++)
                text[i + digit] = digits[value >> (28 - 4 * digit) & 15];
            return;
        }
    }
}

void cfw_plugin_ready(const struct cfw_core_api *api)
{
    fill('L', api->loaded);
    fill('I', api->installed);
    fill('X', api->disabled);
    fill('D', api->debugged);
    fill('B', api->builtin);
    fill('S', api->safe);
}
