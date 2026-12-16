/* SPDX-License-Identifier: GPL-3.0-or-later */
/* The clicker plugin's debug sidecar: Settings > Debug > Clicker, the three
 * numbers the plugin publishes (clicker.h), read when the page opens. On the
 * iPod only beside the clicker plugin's own file, loaded only while the
 * debug plugin is (src/core/plugin.h); the clicker is built the same with
 * and without it. */
#include "clicker.h"
#include "plugin.h"
#include "plugin_debug.h"

#ifndef CFW_PLUGIN_FIRST_ID
#error "build.py defines CFW_PLUGIN_FIRST_ID, the first of the sidecar's resource IDs"
#endif

static const struct cfw_core_api *core;
static volatile char *taps, *from, *to;

/* "CFW_CKD_Open": the page's row was chosen. */
static int action(void *controller, const char *name, uint32_t argument)
{
    (void)controller;
    (void)name;
    (void)argument;
    const struct cfw_clicker_state *state = core->lookup(CFW_PLUGIN_ID);
    cfw_debug_hex(taps, state ? state->taps : 0);
    cfw_debug_hex(from, state ? state->from : 0);
    cfw_debug_hex(to, state ? state->to : 0);
    return 1;
}

int cfw_plugin_init(const struct cfw_core_api *api)
{
    core = api;
    api->actions("CFW_CKD_", action);
    return 0;
}

void cfw_plugin_ready(const struct cfw_core_api *api)
{
    (void)api;
    taps = cfw_debug_slot(CFW_PLUGIN_FIRST_ID, "CKT");
    from = cfw_debug_slot(CFW_PLUGIN_FIRST_ID, "CKF");
    to = cfw_debug_slot(CFW_PLUGIN_FIRST_ID, "CKN");
    action(0, 0, 0);
}
