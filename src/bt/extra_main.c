/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * CFW_EXTRA body entry (C). Called by the ARM entry stub in entry.S
 * after the main loader has placed the body at CFW_EXTRA_LOAD_ADDR,
 * flushed caches, and stamped a pre-call OK sentinel (CFW Info "Boot:").
 *
 * On top of starting the BT worker (cfw_bt_start), this entry
 *   (a) publishes the ABI struct at CFW_EXTRA_ABI_RAM_ADDR so the
 *       main payload can forward CFW_BT_* actions to cfw_bt_action and
 *       ask cfw_bt_output_active without bt.c's addresses at link time,
 *   (b) patches the Backlight screen class's action slots (see below),
 *   (c) in debug builds (CFW_DEBUG_UI) spawns a render task that rewrites
 *       the Bluetooth > Debug and Log pages' text (the `@@BTDBG` /
 *       `@@BTLOG` placeholders) with cfw_bt_debug_dump / cfw_bt_log_dump.
 * The main payload reads the ABI struct's magic to confirm
 * CFW_EXTRA is live; if the magic doesn't match (CFW_EXTRA.BIN
 * absent or crashed before publishing), the action forwarder
 * falls back to the stock dispatcher.
 */

#include "osos.h"
#include "bt.h"
#include "extra_abi.h"

/* Debug builds: the task that rewrites the Debug and Log pages' text every
 * CFW_BT_RENDER_SLEEP_TICKS (about 500 ms). Same priority as the BT task. */
#define CFW_BT_RENDER_PRIORITY    0x20u
#define CFW_BT_RENDER_STACK_BYTES 0x2000u /* FS calls (cfw_bt_log_save) */
#define CFW_BT_RENDER_SLEEP_TICKS 50u

/* CFW-generated resource IDs start at 0x0cf00000 (UI generator). */
#define CFW_RESOURCE_ID_FIRST  0x0cf00000u
#define CFW_RESOURCE_ID_LAST   0x0cf00800u /* past every ID we allocate */

#ifdef CFW_DEBUG_UI /* build.py --debug: the Debug page exists */
/* Bluetooth > Debug and Log pages: byte-scan every CFW Str for the magic
 * ("@@BTDBG", "@@BTLOG") that starts their `bytes` placeholder
 * (bt_debug.txt, bt_log.txt). */
static volatile char *find_bank_slot(const char *magic, uint32_t bytes)
{
    void *bank = osos_resource_bank();
    for (uint32_t id = CFW_RESOURCE_ID_FIRST; id < CFW_RESOURCE_ID_LAST; id++) {
        uint32_t size = 0;
        void *data = osos_resource_get(bank, 0x53747220u, id, &size);
        if (!data || size < bytes) continue;
        const unsigned char *p = (const unsigned char *)data;
        for (uint32_t i = 0; i + bytes <= size; i++) {
            unsigned k = 0;
            while (magic[k] && p[i + k] == (unsigned char)magic[k])
                k++;
            if (!magic[k])
                return (volatile char *)(p + i);
        }
    }
    return 0;
}

static void cfw_bt_render_task(int argc, char **argv)
{
    (void)argc; (void)argv;
    /* Apple's resource bank snapshots Str bytes at install time, so the
     * write must land in the bank's own buffer: find each once by magic
     * (the magic is overwritten by the first dump) and refresh them every
     * CFW_BT_RENDER_SLEEP_TICKS. The pages show the latest bytes on open.
     * CFW_EXTRA loads at boot, possibly before the UI resources are
     * installed, so keep looking until the slots exist. */
    volatile char *debug_slot = 0, *log_slot = 0;
    for (;;) {
        if (!debug_slot)
            debug_slot = find_bank_slot("@@BTDBG", CFW_BT_DEBUG_BYTES);
        if (!log_slot)
            log_slot = find_bank_slot("@@BTLOG", CFW_BT_LOG_BYTES);
        if (debug_slot)
            cfw_bt_debug_dump(debug_slot);
        if (log_slot)
            cfw_bt_log_dump(log_slot);
        cfw_bt_log_save();
        osos_task_sleep(CFW_BT_RENDER_SLEEP_TICKS);
    }
}
#endif

/* Backlight-screen (TCSettings_BacklightTimer) class action handler.
 * The native class only recognises SetBacklight_* / SaveBacklight /
 * CancelBacklight / ShowSetting_Backlight and returns 0 for anything
 * else, dropping our CFW_BT_Power_Toggle before it reaches
 * cfw_settings_action. We patch the two vtable slots that hold this
 * function pointer so our wrapper runs instead:
 *   - CFW_* actions dispatch to cfw_bt_action (same path
 *     cfw_settings_action takes), and the wrapper reports support=1
 *     during the SUPPORT_QUERY pass.
 *   - Everything else falls through to the original handler so
 *     native Backlight behaviour is unchanged for Apple's own screen.
 *
 * Addresses from disassembly of iPod_35.2.0.4-retailos.bin.dec:
 *   grep for `a4 73 20 08` → vtable slots at 0x08992b24, 0x0899a410
 *   both pointing at 0x082073a4 (TCSettings_BacklightTimer action
 *   handler). RTTI name "25TCSettings_BacklightTimer" lives at
 *   0x0897d914, referenced from typeinfo at 0x0897c154.
 * 1.1.2: the same handler is 0x081e11b8 (signature match, same body);
 * its only two references are the vtable slots 0x088dd4e0, 0x088e414c. */
#if defined(OSOS_FIRMWARE_112)
#define BACKLIGHT_VTABLE_SLOT_A  0x088dd4e0u
#define BACKLIGHT_VTABLE_SLOT_B  0x088e414cu
#define BACKLIGHT_ACTION_ORIG    0x081e11b8u
#else
#define BACKLIGHT_VTABLE_SLOT_A  0x08992b24u
#define BACKLIGHT_VTABLE_SLOT_B  0x0899a410u
#define BACKLIGHT_ACTION_ORIG    0x082073a4u
#endif

typedef int (*backlight_action_fn)(void *controller, const char *action,
                                   uint32_t argument);

static backlight_action_fn original_backlight_action;

static int cfw_backlight_action_hook(void *controller, const char *action,
                                     uint32_t argument)
{
    /* CFW_DAC_* (the USB DAC screen, src/features/usb_dac.c) belong to the
     * payload's hook of these same slots, which this patch found there and
     * keeps as the original: pass them on. */
    if (action && action[0] == 'C' && action[1] == 'F' && action[2] == 'W'
        && action[3] == '_' && action[4] == 'D' && action[5] == 'A'
        && action[6] == 'C' && action[7] == '_' && original_backlight_action)
        return original_backlight_action(controller, action, argument);
    if (action && action[0] == 'C' && action[1] == 'F'
        && action[2] == 'W' && action[3] == '_') {
        if (argument == OSOS_ACTION_SUPPORT_QUERY)
            return 1;
        const struct cfw_extra_abi *abi =
            (const struct cfw_extra_abi *)CFW_EXTRA_ABI_RAM_ADDR;
        if (abi->magic == CFW_EXTRA_ABI_MAGIC && abi->bt_action) {
            cfw_bt_action_controller = controller;
            (void)abi->bt_action(action, argument);
            cfw_bt_action_controller = 0;
        }
        return 1;
    }
    if (original_backlight_action)
        return original_backlight_action(controller, action, argument);
    return 0;
}

static void patch_backlight_vtable(void)
{
    volatile uint32_t *slot_a = (volatile uint32_t *)BACKLIGHT_VTABLE_SLOT_A;
    volatile uint32_t *slot_b = (volatile uint32_t *)BACKLIGHT_VTABLE_SLOT_B;
    /* Guard against repeat patches (shouldn't happen -- cfw_extra_main
     * only runs once -- but cheap insurance against future callers). */
    if (*slot_a == (uint32_t)cfw_backlight_action_hook)
        return;
    original_backlight_action =
        (backlight_action_fn)(*slot_a == BACKLIGHT_ACTION_ORIG
                              ? BACKLIGHT_ACTION_ORIG
                              : *slot_a);
    *slot_a = (uint32_t)cfw_backlight_action_hook;
    *slot_b = (uint32_t)cfw_backlight_action_hook;
    /* No cache flush needed: these are data words in OSOS .data, read
     * through a normal load every dispatch. The write barrier below
     * (publishing the ABI struct) orders this before any observer. */
}

void cfw_extra_main(void)
{
    cfw_bt_load();
    patch_backlight_vtable();

    /* Start the BT worker through bt_menu.c's ensure_task() (it sets
     * bt.task_started, so a later Power tap cannot spawn a second worker
     * -- two workers racing on bt.* and the UART rebooted the iPod) and
     * have it ask the module for its state: after an iPod reset the module
     * can still be on and connected. This normally runs on the "CFW Boot"
     * task (settings.c); the first Bluetooth action re-links the UI-task
     * refresh message from the UI task. */
    cfw_bt_start();

#ifdef CFW_DEBUG_UI
    (void)osos_task_spawn(
        "CFW BT Render", cfw_bt_render_task,
        CFW_BT_RENDER_PRIORITY, CFW_BT_RENDER_STACK_BYTES);
#endif

    /* Publish the ABI struct AFTER tasks are up so the main payload
     * only sees the magic once bt_action is a real function pointer
     * living in loaded CFW_EXTRA memory. Writes go through a volatile
     * cast so -Os doesn't reorder past the task spawns. */
    volatile struct cfw_extra_abi *abi =
        (volatile struct cfw_extra_abi *)CFW_EXTRA_ABI_RAM_ADDR;
    abi->version       = CFW_EXTRA_ABI_VERSION;
    abi->bt_action     = cfw_bt_action;
    abi->bt_output_active = cfw_bt_output_active;
    abi->bt_radio_on   = cfw_bt_radio_on;
    /* Magic last so a reader seeing it knows the rest of the struct
     * is already filled in. */
    abi->magic         = CFW_EXTRA_ABI_MAGIC;
}
