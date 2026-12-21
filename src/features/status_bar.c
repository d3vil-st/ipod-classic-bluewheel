/* SPDX-License-Identifier: GPL-3.0-or-later */
/* The statusbar plugin: the status bar's places for the plugins' icons.
 *
 * OSOS draws a status bar from a template, and a template has one owner: two
 * plugins that each put an icon into it would undo each other. So this
 * plugin has the templates (toolkit/statusbar.py shared(), a row of slots
 * left of Play) and the one hook that answers what the slots read, and the
 * plugins with an icon claim a slot of plugin_interfaces.h and say which
 * bitmap it shows (struct cfw_statusbar_interface). Like usbmode it is on
 * the iPod with the plugins that need it and has no switch of its own.
 *
 * A slot reads (Power model, CFW_STATUS_PROPERTY + 2 * slot) on the white
 * bars and the property after it on the near-black one, as Apple's Hold
 * padlock has two; an empty slot answers nothing, as the padlock does with
 * Hold off. */
#include <stdint.h>
#include "bindings.h"
#include "osos.h"
#include "patch.h"
#include "plugin.h"
#include "plugin_interfaces.h"
#include "sites.h"

#define CFW_STATUS_PROPERTY 0x8c03u      /* toolkit/statusbar.py PROPERTIES */
#define BMAP_TYPE           0x424d6170u  /* 'BMap' */
#define DRAW_TYPE           0x44726177u  /* 'Draw', as the Hold handler sends */
#define MESSAGE_REPAINT     0x43465742u  /* 'CFWB' */

static volatile cfw_status_icon_fn icons[CFW_STATUS_SLOTS];
static void *volatile power;    /* the Power model's provider, once a bar was drawn */
static void *volatile ui_port;  /* the UI task's messages, from then on */
static volatile uint8_t queued; /* a repaint is on its way there */

/* UI task: the bars read their slots again. */
static int repaint(uint32_t *message, void *arg)
{
    (void)message;
    (void)arg;
    queued = 0;
    for (uint32_t property = 0; property < 2 * CFW_STATUS_SLOTS; property++)
        osos_model_notify(power, DRAW_TYPE, CFW_STATUS_PROPERTY + property);
    return 1;
}

/* Any task. Before the first bar there is nothing to repaint: it will read
 * the icons as they are then. */
static void changed(void)
{
    if (!ui_port || queued)
        return;
    uint32_t message[7];
    message[0] = MESSAGE_REPAINT;
    for (uint32_t i = 1; i < 7; i++)
        message[i] = 0;
    queued = 1;
    if (!osos_message_post(ui_port, ui_port, message))
        queued = 0;
}

static void claim(uint32_t slot, cfw_status_icon_fn icon)
{
    if (slot >= CFW_STATUS_SLOTS)
        return;
    icons[slot] = icon;
    changed();
}

/* `provider` is the Power controller's +0x48 sub-object, what the UI
 * resource service asks and what the Hold handler notifies. UI task. */
PATCH_ARM int cfw_status_bar_property(void *provider, uint32_t type, uint32_t property,
                                      uintptr_t *out)
{
    uint32_t place = property - CFW_STATUS_PROPERTY;
    if (place >= 2 * CFW_STATUS_SLOTS)
        return OSOS_CALL(OSOS_POWER_PROPERTY_THUNK,
                         int (*)(void *, uint32_t, uint32_t, uintptr_t *))(provider, type,
                                                                           property, out);
    if (!ui_port) {
        void *port = osos_task_port();
        if (port) {
            power = provider;
            osos_message_add_handler(MESSAGE_REPAINT, repaint, 0);
            ui_port = port;
        }
    }
    cfw_status_icon_fn icon = icons[place / 2];
    uint32_t id = icon ? icon(place & 1) : 0;
    if (type != BMAP_TYPE || !id)
        return 0;
    void *bitmap = OSOS_CALL(OSOS_UI_RESOURCE_LOOKUP, void *(*)(void *, uint32_t, uint32_t))(
        osos_ui_resources(), BMAP_TYPE, id);
    if (!bitmap)
        return 0;
    *out = (uintptr_t)bitmap;
    return 1;
}
PATCH_POINTER(OSOS_POWER_PROPERTY_SLOT, OSOS_POWER_PROPERTY_THUNK, cfw_status_bar_property);

static const struct cfw_statusbar_interface interface = {
    .claim = claim,
    .changed = changed,
};

int cfw_plugin_init(const struct cfw_core_api *api)
{
    api->publish(CFW_ID_STATUSBAR, &interface);
    return 0;
}
