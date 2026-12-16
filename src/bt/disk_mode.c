/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Disk mode signal for the BT worker. The single
 * call site of DiskMode_Enter (the disk-mode screen's enter) and both of
 * DiskMode_Exit (DiskMode_ExitIfBrowserReady, and the database load when the
 * media app creates its browser) come here (bt_hooks.c). Main payload. */
#include <stdint.h>

#include "extra.h"
#include "osos.h"
#include "patch.h"
#include "sites.h"
#if defined(CFW_FEATURE_WAVEFORM)
#include "waveform.h"
#endif

typedef int (*disk_mode_fn)(void *, void *, void *, void *);

/* Set before entering, so the worker stops polling the UART before USB mass
 * storage starts starving it. */
PATCH_ARM int cfw_disk_mode_enter(void *a, void *b, void *c, void *d)
{
    *(volatile uint32_t *)CFW_DISK_MODE_ADDR = CFW_DISK_MODE_ACTIVE;
    return OSOS_CALL(OSOS_DISK_MODE_ENTER, disk_mode_fn)(a, b, c, d);
}

/* Cleared once the database is back: the worker then re-reads the link. */
PATCH_ARM int cfw_disk_mode_exit(void *a, void *b, void *c, void *d)
{
    int result = OSOS_CALL(OSOS_DISK_MODE_EXIT, disk_mode_fn)(a, b, c, d);
    *(volatile uint32_t *)CFW_DISK_MODE_ADDR = 0;
#if defined(CFW_FEATURE_WAVEFORM)
    cfw_waveform_database_changed(); /* the iPod may have been synced: read the waveforms again */
#endif
    return result;
}
