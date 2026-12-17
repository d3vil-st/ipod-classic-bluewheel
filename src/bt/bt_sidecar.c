/* SPDX-License-Identifier: GPL-3.0-or-later */
/* The Bluetooth plugin's debug sidecar: Settings > Debug > Bluetooth (the
 * worker's state) and > Bluetooth Log (the UART traffic and events), the
 * pages a debug build has under Bluetooth. With bt_debug.c it holds the log
 * and writes both pages' text; the Bluetooth plugin, bt or ble, is the same
 * file with or without it and only hands over its log lines while this is
 * loaded. build.py --bt-log: the log saved to a file too.
 *
 * The pages' text are placeholders ("@@BTDBG...", "@@BTLOG...", bt_debug.txt
 * and bt_log.txt) in the bank's copy of the sidecar's Strs, rewritten twice
 * a second; a page shows the latest when it opens. */
#include "bt.h"
#include "bt_debug_interface.h"
#include "osos.h"
#include "plugin.h"
#include "plugin_debug.h"
#include "plugin_interfaces.h"

#ifndef CFW_PLUGIN_FIRST_ID
#error "build.py defines CFW_PLUGIN_FIRST_ID, the first of the sidecar's resource IDs"
#endif
#define RENDER_PRIORITY    0x20u   /* the worker's */
#define RENDER_STACK_BYTES 0x2000u /* FS calls (cfw_bt_log_save) */
#define RENDER_SLEEP_TICKS 50u

const struct cfw_bt_debug_interface *cfw_bt_debug_state;

void log_line(const char *prefix, const char *text); /* bt_debug.c: into the ring */

static void render_task(int argc, char **argv)
{
    (void)argc;
    (void)argv;
    volatile char *debug_slot = 0, *log_slot = 0;
    for (;;) {
        if (!debug_slot)
            debug_slot = cfw_debug_slot(CFW_PLUGIN_FIRST_ID, "BTD");
        if (!log_slot)
            log_slot = cfw_debug_slot(CFW_PLUGIN_FIRST_ID, "BTL");
        if (debug_slot)
            cfw_bt_debug_dump(debug_slot);
        if (log_slot)
            cfw_bt_log_dump(log_slot);
        cfw_bt_log_save();
        osos_task_sleep(RENDER_SLEEP_TICKS);
    }
}

/* Every plugin is loaded: the Bluetooth plugin (either of the two publishes
 * under CFW_ID_BT) has published its interface. Nothing without it. */
void cfw_plugin_ready(const struct cfw_core_api *api)
{
    const struct cfw_bt_interface *bluetooth = api->lookup(CFW_ID_BT);
    if (!bluetooth || !bluetooth->debug)
        return;
    cfw_bt_debug_state = bluetooth->debug;
    *cfw_bt_debug_state->log_hook = log_line;
    (void)osos_task_spawn("CFW BT Render", render_task, RENDER_PRIORITY, RENDER_STACK_BYTES);
}
