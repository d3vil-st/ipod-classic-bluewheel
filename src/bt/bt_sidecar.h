/* SPDX-License-Identifier: GPL-3.0-or-later */
/* For bt_debug.c built into the debug sidecar (bt_sidecar.c), after its
 * other headers: the worker's globals it reads are the Bluetooth plugin's,
 * reached through that plugin's debug interface. */
#ifndef CFW_BT_SIDECAR_H
#define CFW_BT_SIDECAR_H

#include "bt_debug_interface.h"

extern const struct cfw_bt_debug_interface *cfw_bt_debug_state;

#define bt                (*cfw_bt_debug_state->bt)
#define dbg               (*cfw_bt_debug_state->dbg)
#define vol               (*cfw_bt_debug_state->vol)
#define pm                (*cfw_bt_debug_state->pm)
#define remote_presses    (*cfw_bt_debug_state->remote_presses)
#define power_mode()      (cfw_bt_debug_state->power_mode())
#define clock_ms()        (cfw_bt_debug_state->clock_ms())
#undef CFW_DISK_MODE_ADDR
#define CFW_DISK_MODE_ADDR ((unsigned long)cfw_bt_debug_state->disk_mode)

#endif
