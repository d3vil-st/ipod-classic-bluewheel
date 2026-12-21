/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Bluetooth as one plugin (src/core/plugin.h). The old builds have it in two
 * parts, a few hooks in the payload and the rest in CFW_EXTRA.BIN, which
 * talk through a page at a fixed address (extra.h, extra_abi.h): the ABI
 * struct, and words for the Settings model, the status-bar icon, the panel's
 * reads, disk mode and the Preferences record. Here both parts are in one
 * file, and the page is a block of the plugin's own, cfw_bt_page (extra.h
 * points every one of those addresses into it), so the parts are as they
 * were and this file is what stood between them:
 *
 *   extra_main.c   the start, and the ABI struct, which the hooks here still
 *                  read (deep_sleep.c, resampler_lock.c)
 *   statusbar.c    the status-bar icon: a slot of the statusbar plugin's
 *   settings.c     the Settings actions, the model and the count of the
 *                  panel's reads: through the core's actions and properties
 *   settings.S     the Preferences record: the core's
 *   disk_mode.c,   disk mode's enter and exit: the core's events, which the
 *   bt_hooks.c     waveform plugin hears too
 *
 * The heap push, the CFW_EXTRA loader and its retry task are gone with the
 * fixed addresses. The USB DAC asks whether Bluetooth is on through the
 * interface published here (plugin_interfaces.h). */
#include "bt.h"
#include "bt_debug_interface.h"
#include "bt_internal.h"
#include "bt_uart.h"
#include "extra.h"
#include "extra_abi.h"
#include "osos.h"
#include "plugin.h"
#include "plugin_interfaces.h"
#include "statusbar_ui.h"

/* The page: zero when the plugin is loaded, like the rest of its .bss, so
 * no word of it has its magic until its writer has run. */
unsigned char cfw_bt_page[0x800] __attribute__((aligned(8)));

static const struct cfw_core_api *core;

/* The pages are of Backlight's screen class and the row is Settings' own:
 * the core hands both kinds of action over with the controller, which a
 * hold needs (bt_menu.c). */
static int action(void *controller, const char *name, uint32_t argument)
{
    cfw_bt_action_controller = controller;
    (void)cfw_bt_action(name, argument);
    cfw_bt_action_controller = 0;
    return 1;
}

/* Every property read of the Settings model comes by: bt_menu.c wants the
 * model, to notify it, and how often its panel's text was read. None of the
 * reads is answered here. */
static int property(uint32_t type, uint32_t property, uintptr_t *out)
{
    (void)type;
    (void)out;
    volatile uintptr_t *slot = (volatile uintptr_t *)CFW_SETTINGS_MODEL_ADDR;
    slot[1] = (uintptr_t)core->settings_model;
    slot[0] = CFW_SETTINGS_MODEL_MAGIC;
    volatile uintptr_t *reads = (volatile uintptr_t *)CFW_PANEL_READS_ADDR;
    if (property == reads[0])
        reads[1]++;
    return 0;
}

/* Set before disk mode is entered, so the worker stops polling the UART
 * before USB mass storage starts starving it; cleared once the database is
 * back, and the worker re-reads the link. */
static void event(uint32_t what)
{
    if (what == CFW_EVENT_DISK_MODE_ENTER)
        *(volatile uint32_t *)CFW_DISK_MODE_ADDR = CFW_DISK_MODE_ACTIVE;
    else if (what == CFW_EVENT_DISK_MODE_EXIT)
        *(volatile uint32_t *)CFW_DISK_MODE_ADDR = 0;
}

/* The status-bar icon, in the statusbar plugin's slot for it: bt_menu.c says
 * which (the page's word). UI task, and early: the first bar links the UI to
 * the worker, so its state reaches the menu and this icon from boot, not
 * from the first Bluetooth action. */
static const struct cfw_statusbar_interface *status_bar;

static uint32_t status_icon(uint32_t dark)
{
    static const uint32_t bitmaps[2][CFW_STATUSBAR_ICONS] = {
        {
            [CFW_STATUSBAR_ON] = CFW_STATUSBAR_ON_BMAP,
            [CFW_STATUSBAR_CONNECTED] = CFW_STATUSBAR_CONNECTED_BMAP,
            [CFW_STATUSBAR_MISSING] = CFW_STATUSBAR_MISSING_BMAP,
        },
        {
            [CFW_STATUSBAR_ON] = CFW_STATUSBAR_DARK_ON_BMAP,
            [CFW_STATUSBAR_CONNECTED] = CFW_STATUSBAR_DARK_CONNECTED_BMAP,
            [CFW_STATUSBAR_MISSING] = CFW_STATUSBAR_DARK_MISSING_BMAP,
        },
    };
    static int linked;
    if (!linked)
        linked = cfw_bt_action("CFW_BT_Link", 0);
    uintptr_t word = *(volatile uintptr_t *)CFW_STATUSBAR_ADDR;
    uint32_t icon = word & ~CFW_STATUSBAR_MAGIC_MASK;
    return (word & CFW_STATUSBAR_MAGIC_MASK) == CFW_STATUSBAR_MAGIC && icon < CFW_STATUSBAR_ICONS
               ? bitmaps[dark][icon]
               : 0;
}

void cfw_bt_icon_changed(void)
{
    if (status_bar)
        status_bar->changed();
}

/* For the debug sidecar (bt_sidecar.c): the log's hook and what the Debug
 * page reads. The disk-mode word's place is filled in at init (the page). */
extern void (*volatile cfw_bt_log_hook)(const char *prefix, const char *text); /* bt_debug.c */
static struct cfw_bt_debug_interface debug_interface = {
    .log_hook = &cfw_bt_log_hook,
    .bt = &bt,
    .dbg = &dbg,
    .vol = &vol,
    .pm = &pm,
    .uart_stats = &cfw_bt_uart_stats,
    .remote_presses = &remote_presses,
    .power_mode = power_mode,
    .clock_ms = clock_ms,
};

static const struct cfw_bt_interface interface = {
    .radio_on = cfw_bt_radio_on,
    .output_active = cfw_bt_output_active,
    .debug = &debug_interface,
};

int cfw_plugin_init(const struct cfw_core_api *api)
{
    core = api;
    debug_interface.disk_mode = (volatile uint32_t *)CFW_DISK_MODE_ADDR;
    volatile uintptr_t *prefs = (volatile uintptr_t *)CFW_PREFS_ADDR;
    prefs[0] = (uintptr_t)api->preferences;
    prefs[1] = (uintptr_t)api->preferences ^ CFW_PREFS_KEY;
    api->actions("CFW_BT_", action);
    api->properties(property);
    api->events(event);
    api->publish(CFW_ID_BT, &interface);
    return 0;
}

/* Every plugin is loaded and this one's hooks are in: the settings, the
 * worker (which asks the module for its state: after an iPod reset it can
 * still be on and connected), then the ABI struct, its magic last, as
 * extra_main.c does; and the icon, whose first read links the UI task. */
void cfw_plugin_ready(const struct cfw_core_api *api)
{
    cfw_bt_load();
    cfw_bt_start();
    volatile struct cfw_extra_abi *abi = (volatile struct cfw_extra_abi *)CFW_EXTRA_ABI_RAM_ADDR;
    abi->version = CFW_EXTRA_ABI_VERSION;
    abi->bt_action = cfw_bt_action;
    abi->bt_output_active = cfw_bt_output_active;
    abi->bt_radio_on = cfw_bt_radio_on;
    abi->magic = CFW_EXTRA_ABI_MAGIC;
    status_bar = api->lookup(CFW_ID_STATUSBAR);
    if (status_bar)
        status_bar->claim(CFW_STATUS_BLUETOOTH, status_icon);
}
