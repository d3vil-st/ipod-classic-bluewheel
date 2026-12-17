/* SPDX-License-Identifier: GPL-3.0-or-later */
/* What the Bluetooth plugin gives its debug sidecar (struct cfw_bt_interface's
 * `debug`, src/core/plugin_interfaces.h): where to hang the log, and the
 * worker's state as the Debug page reads it. The two are built from one
 * tree, and the loader takes a sidecar only beside the very plugin file it
 * was built against, so the structures behind these pointers are the same on
 * both sides. */
#ifndef CFW_BT_DEBUG_INTERFACE_H
#define CFW_BT_DEBUG_INTERFACE_H

#include <stdint.h>

struct bt_state;
struct bt_debug;
struct bt_volume;
struct bt_holds;
struct cfw_bt_uart_stats;

struct cfw_bt_debug_interface {
    /* The log's hook (bt_debug.c log_line): 0, or the sidecar's writer. */
    void (*volatile *log_hook)(const char *prefix, const char *text);
    struct bt_state *bt;
    struct bt_debug *dbg;
    struct bt_volume *vol;
    struct bt_holds *pm;
    volatile struct cfw_bt_uart_stats *uart_stats;
    volatile uint16_t *remote_presses;
    volatile uint32_t *disk_mode; /* the word at CFW_DISK_MODE_ADDR */
    int8_t (*power_mode)(void);
    uint32_t (*clock_ms)(void);
};

#endif
