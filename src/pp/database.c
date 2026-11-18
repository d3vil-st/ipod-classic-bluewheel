/* SPDX-License-Identifier: GPL-3.0-or-later */
/* The music database and USB disk mode on 1.3 (iPodFirm
 * docs/firmware-functions.md):
 *
 * - 0xb4a64 loads the database: at the start (0xa23fc) and after each USB
 *   session (0x1ed2d0). The Classic's Bluetooth waits for the media browser
 *   before it starts (bt_power.c hold_at_start); on 1.3 cfw_database_ready
 *   is that browser (osos.h osos_media_browser_ready).
 * - 0xb4fe4 closes it for a USB session ("Enter Disk Mode" in the usage
 *   log), its only call `blne` at 0x1ec30c. From there until the reload, the
 *   Classic's disk-mode flag (extra.h CFW_DISK_MODE_ADDR, as src/bt/
 *   disk_mode.c sets it) pauses the worker.
 *
 * In the payload: the first load may run before CFW_EXTRA is read. */

#include "extra.h"
#include "pp.h"
#include "sites.h"

typedef int (*database_fn)(void *, void *, void *, void *);

volatile uint8_t cfw_database_ready;

PATCH_ARM int cfw_database_load(void *database, void *a, void *b, void *c)
{
    int result = OSOS_CALL(OSOS_DATABASE_LOAD, database_fn)(database, a, b, c);
    cfw_database_ready = 1;
    *(volatile uint32_t *)CFW_DISK_MODE_ADDR = 0;
    return result;
}

PATCH_CALL(OSOS_DATABASE_LOAD_CALL, OSOS_DATABASE_LOAD, cfw_database_load);
PATCH_CALL_COND(OSOS_DATABASE_RELOAD_CALL, 0x1, OSOS_DATABASE_LOAD, cfw_database_load);

/* Set before the database closes, so the worker leaves the UART alone before
 * USB mass storage takes the iPod. */
PATCH_ARM int cfw_database_close(void *app, void *a, void *b, void *c)
{
    *(volatile uint32_t *)CFW_DISK_MODE_ADDR = CFW_DISK_MODE_ACTIVE;
    cfw_database_ready = 0;
    return OSOS_CALL(OSOS_DATABASE_CLOSE, database_fn)(app, a, b, c);
}

PATCH_CALL_COND(OSOS_DATABASE_CLOSE_CALL, 0x1, OSOS_DATABASE_CLOSE, cfw_database_close);
