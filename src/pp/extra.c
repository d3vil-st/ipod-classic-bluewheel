/* SPDX-License-Identifier: GPL-3.0-or-later */
/* CFW_EXTRA on 1.3: the page engine (screens.c) with our pages and, with
 * Bluetooth, the Classic's worker (src/bt). extra_entry.S zeroes the BSS and
 * calls here when the payload's loader (loader.c) has read the body, at the
 * boot-time settings load. As the Classic's extra_main.c: start the worker,
 * then publish the ABI (src/bt/extra_abi.h), magic last; the payload's hooks
 * call the engine from then on (ui_hooks.c). The Classic's Backlight-screen
 * patch has no 1.3 counterpart: our pages call the actions directly. */

#include "extra_abi.h"
#include "pp.h"
#if defined(CFW_FEATURE_FLAC)
#include "flac_api.h"
extern const struct cfw_flac_media_api cfw_flac_media; /* flac_media.c */
#endif
#if defined(CFW_FEATURE_BT)
#include "bluetooth_ui.h"
#include "bt.h"
#include "osos.h"
#endif

#if defined(CFW_FEATURE_BT)
/* The pages' actions are the Classic's (bt_menu.c). */
void cfw_ui_event(const char *action, uint32_t argument)
{
    (void)cfw_bt_action(action, argument);
}

#if defined(CFW_DEBUG_UI)
/* Bluetooth > Debug and Log: the Classic's dumps, written in place into the
 * pages' texts every 500 ms, as its render task writes the resource slots. */
enum { RENDER_PRIORITY = 0x20, RENDER_STACK = 0x2000, RENDER_TICKS = 50 };

static void render_task(int argc, char **argv)
{
    (void)argc;
    (void)argv;
    char *debug = 0, *log = 0;
    for (;;) {
        if (!debug)
            debug = cfw_ui_text_room(CFW_BT_Debug_Text, CFW_BT_DEBUG_BYTES + 1);
        if (!log)
            log = cfw_ui_text_room(CFW_BT_Log_Text, CFW_BT_LOG_BYTES + 1);
        if (debug) {
            cfw_bt_debug_dump(debug);
            debug[CFW_BT_DEBUG_BYTES] = 0;
        }
        if (log) {
            cfw_bt_log_dump(log);
            log[CFW_BT_LOG_BYTES] = 0;
        }
        osos_task_sleep(RENDER_TICKS);
    }
}
#endif
#endif

void cfw_extra_main(void)
{
    volatile struct cfw_extra_abi *abi = (volatile struct cfw_extra_abi *)CFW_EXTRA_ABI_RAM_ADDR;
#if defined(CFW_FEATURE_BT)
    /* Nothing on 1.3 sets the disk-mode flag yet (plan C5); after a warm
     * reset the page keeps the last boot's bytes. */
    *(volatile uint32_t *)CFW_DISK_MODE_ADDR = 0;
    /* The worker, through bt_menu.c's ensure_task, and its first look at the
     * module (after an iPod reset it can still be on and connected). This
     * runs on the task that loads the settings; the first Bluetooth action
     * links the UI task's refresh message from the UI task. */
    cfw_bt_load();
    cfw_bt_start();
#if defined(CFW_DEBUG_UI)
    (void)osos_task_spawn("CFW BT Render", render_task, RENDER_PRIORITY, RENDER_STACK);
#endif
    abi->bt_action = cfw_bt_action;
    abi->bt_output_active = cfw_bt_output_active;
    abi->bt_radio_on = cfw_bt_radio_on;
#else
    abi->bt_action = 0;
    abi->bt_output_active = 0;
    abi->bt_radio_on = 0;
#endif
    abi->ui = &cfw_ui_engine;
#if defined(CFW_FEATURE_FLAC)
    abi->flac = &cfw_flac_media;
#else
    abi->flac = 0;
#endif
    abi->version = CFW_EXTRA_ABI_VERSION;
    abi->magic = CFW_EXTRA_ABI_MAGIC;
}
