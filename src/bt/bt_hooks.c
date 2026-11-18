/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Bluetooth: disk mode enter/exit through src/bt/disk_mode.c. The enter call
 * is a blne on both firmwares (the screen only enters with a browser). */
#include "patch.h"
#include "bindings.h"
#include "sites.h"

PATCH_CALL_COND(OSOS_DISK_MODE_ENTER_CALL, 0x1, OSOS_DISK_MODE_ENTER, cfw_disk_mode_enter);
PATCH_CALL(OSOS_DISK_MODE_EXIT_CALL, OSOS_DISK_MODE_EXIT, cfw_disk_mode_exit);
/* The database load also ends disk mode's effects: clear the flag there too,
 * so it can't stay set (CFWL waits it out, the worker idles in it). */
PATCH_CALL(OSOS_DISK_MODE_LOAD_CALL, OSOS_DISK_MODE_EXIT, cfw_disk_mode_exit);
