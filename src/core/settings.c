/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Settings hooks: action and property dispatch (hooks.c), the CFW_EXTRA
 * load (settings.S cfw_boot_test) and the CFW Info "Boot:" status line. */
#include "osos.h"
#include "patch.h"
#if defined(CFW_LOAD_EXTRA)
#include "extra_abi.h"
#endif
#if defined(CFW_FEATURE_CLICKER)
#include "clicker.h"
#endif

/* 1.1.2 always runs the loader (the Boot: line reports why nothing loaded);
 * 2.0.4 only in the bt profile. */
#if defined(OSOS_FIRMWARE_112) || defined(CFW_LOAD_EXTRA)
#define CFW_EXTRA_LOADER 1
#endif

#if CFW_EXTRA_LOADER
extern void cfw_boot_test(void);
static volatile int cfw_boot_test_done = 0; /* or the boot task is loading */
#endif

#if defined(CFW_LOAD_EXTRA)
/* rsrc is not readable yet when preferences load, but it is by the time the
 * UI database is read, so a small task retries the loader until it opens and
 * Bluetooth starts at boot. While it runs it holds cfw_boot_test_done, which
 * keeps the Settings-time load (the loader is not re-entrant) away; it clears
 * it when done, so the first Settings read still pushes the Boot: line, or
 * loads CFW_EXTRA itself if the task gave up. */
extern uint32_t cfw_extra_loaded;

enum {
    /* Tries for a minute outside disk mode (the SoC's microsecond counter:
     * scheduler ticks follow the CPU clock, so 240 x 25 of them was no fixed
     * time), every CFW_EXTRA_BOOT_WAIT ticks. */
    CFW_EXTRA_BOOT_US = 60000000,
    CFW_EXTRA_BOOT_WAIT = 25,
};

static void cfw_extra_boot_task(int argc, char **argv)
{
    (void)argc;
    (void)argv;
    uint32_t tried_us = 0, last = osos_usec();
    while (tried_us < CFW_EXTRA_BOOT_US && !cfw_extra_loaded) {
        /* A boot on USB goes into disk mode, where rsrc stays unreadable:
         * wait it out without spending the minute (device, 2026-11-01: a
         * minute in disk mode used up the tries, and Bluetooth then started
         * only from the Settings-time load). */
        uint32_t now = osos_usec();
        if (*(volatile uint32_t *)CFW_DISK_MODE_ADDR != CFW_DISK_MODE_ACTIVE) {
            cfw_boot_test();
            tried_us += now - last;
        }
        last = now;
        osos_task_sleep(CFW_EXTRA_BOOT_WAIT);
    }
    cfw_boot_test_done = 0;
    for (;;)
        osos_task_sleep(0x10000); /* task exit is not known to be safe */
}

/* From cfw_preferences_hook. If the task can't start, the Settings read loads. */
void cfw_extra_boot_start(void)
{
#ifdef CFW_DISK_MODE_ADDR
    /* The ABI page survives a warm reset: no disk mode at boot (F11). */
    *(volatile uint32_t *)CFW_DISK_MODE_ADDR = 0;
#endif
    cfw_boot_test_done = osos_task_spawn("CFWL", cfw_extra_boot_task, 0x20, 0x800) != 0;
}
#endif

#if CFW_EXTRA_LOADER || defined(CFW_FEATURE_CLICKER)
/* The 30-byte "Boot:" status. cfw_boot_test writes it here (.bss, always
 * writable); cfw_x_push_to_bank copies it into the resource bank's own copy
 * of cfw_info.txt, which starts the field with the "@@CFWX" marker. The
 * clicker profile reuses the line for its diagnostics. */
char cfw_x_slot[30];

static volatile char *cfw_x_find_bank_slot(void)
{
    void *bank = osos_resource_bank();
    for (uint32_t id = 0x0cf00000u; id < 0x0cf00400u; id++) {
        uint32_t size = 0;
        void *data = osos_resource_get(bank, 0x53747220u /* 'Str ' */, id, &size);
        if (!data || size < 30u) continue;
        const unsigned char *bytes = (const unsigned char *)data;
        for (uint32_t i = 0; i + 30u <= size; i++) {
            if (bytes[i] == '@' && bytes[i+1] == '@' &&
                bytes[i+2] == 'C' && bytes[i+3] == 'F' &&
                bytes[i+4] == 'W' && bytes[i+5] == 'X') {
                return (volatile char *)(bytes + i);
            }
        }
    }
    return 0;
}

/* The first push overwrites the marker, so remember where it was. */
static volatile char *cfw_x_bank_slot_cache;

void cfw_x_push_to_bank(void)
{
    volatile char *slot = cfw_x_bank_slot_cache;
    if (!slot) {
        slot = cfw_x_find_bank_slot();
        if (!slot) return;
        cfw_x_bank_slot_cache = slot;
    }
    for (int i = 0; i < 30; i++)
        slot[i] = cfw_x_slot[i];
}
#endif

#if defined(CFW_FEATURE_USBDAC)
int cfw_usbdac_action(const char *action, uint32_t argument);
void cfw_usbdac_settings_init(void *model);
int cfw_usbdac_property(uint32_t type, uint32_t property, uintptr_t *out);
#endif

PATCH_ARM int cfw_settings_action(void *screen, const char *action, uint32_t argument)
{
#if defined(CFW_FEATURE_USBDAC)
    /* Settings > USB Mode (the usbdac profile's row): its CFW_DAC_ actions. */
    if (action && action[0] == 'C' && action[1] == 'F' && action[2] == 'W' &&
        action[3] == '_' && action[4] == 'D' && action[5] == 'A' && action[6] == 'C' &&
        action[7] == '_')
        return cfw_usbdac_action(action, argument);
#endif
#if defined(CFW_LOAD_EXTRA)
    /* CFW_* actions go to cfw_bt_action in CFW_EXTRA through the ABI struct.
     * Claim them even before CFW_EXTRA is up: the support query can come
     * first, and an unclaimed action would also skip the row's navigation. */
    if (action
        && action[0] == 'C' && action[1] == 'F'
        && action[2] == 'W' && action[3] == '_') {
        if (argument == OSOS_ACTION_SUPPORT_QUERY)
            return 1;
        const struct cfw_extra_abi *abi =
            (const struct cfw_extra_abi *)CFW_EXTRA_ABI_RAM_ADDR;
        if (abi->magic == CFW_EXTRA_ABI_MAGIC && abi->bt_action)
            (void)abi->bt_action(action, argument);
        return 1;
    }
#endif
    return osos_settings_action(screen, action, argument);
}

PATCH_ARM int cfw_settings_property(void *model, uint32_t kind, uint32_t id, uintptr_t *value)
{
#if CFW_EXTRA_LOADER
    /* Fallback load on the first Settings property read: rsrc is mounted
     * by then. Also the earliest the user can open CFW Info, so push the
     * Boot: line now. */
    if (!cfw_boot_test_done) {
        cfw_boot_test_done = 1;
        cfw_boot_test();
        cfw_x_push_to_bank();
    }
#endif
#if defined(CFW_FEATURE_CLICKER)
    /* Needs the resource bank live; idempotent. */
    cfw_clicker_init();
#endif
#if defined(CFW_FEATURE_USBDAC)
    cfw_usbdac_settings_init(model);
    if (cfw_usbdac_property(kind, id, value))
        return 1;
#endif
#if defined(CFW_LOAD_EXTRA)
    volatile uintptr_t *slot = (volatile uintptr_t *)CFW_SETTINGS_MODEL_ADDR;
    slot[1] = (uintptr_t)model;
    slot[0] = CFW_SETTINGS_MODEL_MAGIC;
    volatile uintptr_t *reads = (volatile uintptr_t *)CFW_PANEL_READS_ADDR;
    if (id == reads[0])
        reads[1]++;
#endif
    return osos_settings_property(model, kind, id, value);
}
