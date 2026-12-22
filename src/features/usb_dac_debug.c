/* SPDX-License-Identifier: GPL-3.0-or-later */
/* The USB DAC plugin's debug sidecar: Settings > Debug > USB DAC, the
 * stream's counters (the ones a debug build of the old profile shows on the
 * DAC screen), read when the page opens. The DAC screen holds the iPod while
 * a computer plays through it, so the page is for after the cable is out:
 * the counters stay until the next start. Hexadecimal. */
#include "plugin.h"
#include "plugin_debug.h"
#include "usb_dac_debug.h"

#ifndef CFW_PLUGIN_FIRST_ID
#error "build.py defines CFW_PLUGIN_FIRST_ID, the first of the sidecar's resource IDs"
#endif

static const struct cfw_core_api *core;
enum { PACKETS, RECLAIMED, UNDERRUNS, SILENT, LEVEL, DROPS, REPEATS, IRQS, STUCK, WAY, READS, SETS, KEYS,
       SLOTS };
static const char tags[SLOTS][4] = {"DAP", "DAR", "DAU", "DAZ", "DAL", "DAD", "DAE", "DAI", "DAS",
                                    "DAH", "DAG", "DAV", "DAK"};
static volatile char *slots[SLOTS];

/* "CFW_DACD_Open": the page's row was chosen. */
static int action(void *controller, const char *name, uint32_t argument)
{
    (void)controller;
    (void)name;
    (void)argument;
    const struct cfw_usbdac_debug *dac = core->lookup(CFW_PLUGIN_ID);
    if (!dac)
        return 1;
    cfw_debug_hex(slots[PACKETS], *dac->packets);
    cfw_debug_hex(slots[RECLAIMED], *dac->reclaimed);
    cfw_debug_hex(slots[UNDERRUNS], *dac->underruns);
    cfw_debug_hex(slots[SILENT], *dac->silent);
    cfw_debug_hex(slots[LEVEL], *dac->ring_write - *dac->ring_read);
    cfw_debug_hex(slots[DROPS], *dac->drops);
    cfw_debug_hex(slots[REPEATS], *dac->repeats);
    cfw_debug_hex(slots[IRQS], *dac->irqs);
    cfw_debug_hex(slots[STUCK], *dac->stuck);
    cfw_debug_hex(slots[WAY], *dac->host_way);
    cfw_debug_hex(slots[READS], *dac->volume_reads);
    cfw_debug_hex(slots[SETS], *dac->volume_sets);
    cfw_debug_hex(slots[KEYS], *dac->key_reports);
    return 1;
}

int cfw_plugin_init(const struct cfw_core_api *api)
{
    core = api;
    api->actions("CFW_DACD_", action);
    return 0;
}

void cfw_plugin_ready(const struct cfw_core_api *api)
{
    (void)api;
    for (uint32_t i = 0; i < SLOTS; i++) {
        slots[i] = cfw_debug_slot(CFW_PLUGIN_FIRST_ID, tags[i]);
        cfw_debug_hex(slots[i], 0);
    }
}
