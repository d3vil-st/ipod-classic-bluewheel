/* SPDX-License-Identifier: GPL-3.0-or-later */
/* The debug plugin: a developer's switch and page.
 *
 * While it is loaded the loader loads each feature's debug sidecar after the
 * feature (plugin.h), under Settings > Debug, its menu (src/ui/debug.ui),
 * where the sidecars put their pages; and Debug > CFW Info says what
 * this start loaded: the masks the core hands every plugin, one bit per
 * plugin id (build.py PROFILE_BITS), in hex. The page's text is resources,
 * fixed when the plugin is built; its numbers are written into the bank's
 * copy of them once every plugin is loaded, over the placeholders the text
 * has for them: "@@BW", a letter, three more characters, eight in all for
 * eight digits. */
#include "osos.h"
#include "plugin.h"
#include "plugin_debug.h"

#ifndef CFW_PLUGIN_FIRST_ID
#error "build.py defines CFW_PLUGIN_FIRST_ID, the first of the plugin's resource IDs"
#endif

static void fill(char letter, uint32_t value)
{
    const char tag[3] = {'B', 'W', letter};
    cfw_debug_hex(cfw_debug_slot(CFW_PLUGIN_FIRST_ID, tag), value);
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
