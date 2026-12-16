/* SPDX-License-Identifier: GPL-3.0-or-later */
/* The base's Settings hooks (hooks.c), in place of settings.c: the actions
 * the plugins' menus run reach the plugin that registered their prefix
 * (plugin.h cfw_core_api.actions), the model's property reads go through the
 * plugins that asked for them (properties), and the plugins get the Settings
 * model, to tell it when a value they show has changed. */
#include "osos.h"
#include "patch.h"
#include "plugin.h"
#include "sites.h"

#define HANDLERS 16
static struct {
    const char *prefix;
    cfw_action_fn handler;
} handlers[HANDLERS];
static uint32_t handler_count;

#define READERS 8
static cfw_property_fn readers[READERS];
static uint32_t reader_count;

extern struct cfw_core_api cfw_core;

void cfw_properties_add(cfw_property_fn handler)
{
    if (reader_count < READERS && handler)
        readers[reader_count++] = handler;
}

void cfw_actions_add(const char *prefix, cfw_action_fn handler)
{
    if (handler_count < HANDLERS && prefix && handler) {
        handlers[handler_count].prefix = prefix;
        handlers[handler_count].handler = handler;
        handler_count++;
    }
}

/* Run a plugin's action. 0 when no plugin has its prefix. OSOS first asks
 * whether an action is handled at all (OSOS_ACTION_SUPPORT_QUERY): yes. */
static int dispatch(void *controller, const char *action, uint32_t argument)
{
    for (uint32_t i = 0; action && i < handler_count; i++) {
        const char *prefix = handlers[i].prefix, *text = action;
        while (*prefix && *prefix == *text) {
            prefix++;
            text++;
        }
        if (*prefix)
            continue;
        if (argument != OSOS_ACTION_SUPPORT_QUERY)
            handlers[i].handler(controller, action, argument);
        return 1;
    }
    return 0;
}

PATCH_ARM int cfw_settings_action(void *screen, const char *action, uint32_t argument)
{
    int ours = dispatch(screen, action, argument);
    return ours ? ours : osos_settings_action(screen, action, argument);
}

PATCH_ARM int cfw_settings_property(void *model, uint32_t kind, uint32_t id, uintptr_t *value)
{
    cfw_core.settings_model = model;
    for (cfw_property_fn *reader = readers; reader < readers + reader_count; reader++)
        if ((*reader)(kind, id, value))
            return 1;
    return osos_settings_property(model, kind, id, value);
}

/* The plugins' menu pages are of Settings > Backlight's screen class
 * (toolkit/menus.py list_page), whose action handler knows only its own actions
 * and drops the rest. Its two vtable slots come here first. */
PATCH_ARM int cfw_backlight_action(void *controller, const char *action, uint32_t argument)
{
    if (dispatch(controller, action, argument))
        return 1;
    return OSOS_CALL(OSOS_USBDAC_BACKLIGHT_ACTION, int (*)(void *, const char *, uint32_t))(
        controller, action, argument);
}
PATCH_POINTER(OSOS_USBDAC_BACKLIGHT_ACTION_SLOT_A, OSOS_USBDAC_BACKLIGHT_ACTION,
              cfw_backlight_action);
PATCH_POINTER(OSOS_USBDAC_BACKLIGHT_ACTION_SLOT_B, OSOS_USBDAC_BACKLIGHT_ACTION,
              cfw_backlight_action);
