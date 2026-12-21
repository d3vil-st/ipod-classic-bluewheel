/* SPDX-License-Identifier: GPL-3.0-or-later */

#ifndef CFW_BT_H
#define CFW_BT_H
#include <stdint.h>

void cfw_bt_load(void);
/* UI task, once at CFW_EXTRA start: spawn the worker and ask the module for
 * its state (it can still be on after an iPod reset). */
void cfw_bt_start(void);
int cfw_bt_action(const char *action, uint32_t argument);
/* The screen controller whose action cfw_bt_action is handling: set around
 * the call by the Backlight-class forwarder (extra_main.c), the class every
 * Bluetooth page uses; 0 for actions from elsewhere (the Settings list, the
 * status bar). */
extern void *cfw_bt_action_controller;
/* Task worker. Not called directly on the main CFW payload (bt_action
 * spawns via ensure_task); exported for CFW_EXTRA on 2.0.4 which spawns
 * it from its own entry without going through the Settings UI. */
void cfw_bt_task(int argc, char **argv);
/* The worker's power state (enum power_state, bt_internal.h). For the host tests. */
int cfw_bt_power_state(void);

/* Bluetooth > Debug text page (2.0.4, CFW_EXTRA). The page text is a
 * CFW_BT_DEBUG_BYTES placeholder starting with "@@BTDBG"
 * (src/ui/bt_debug.txt); cfw_bt_debug_dump overwrites exactly that many
 * bytes with CFW_BT_DEBUG_LINES newline-separated, space-padded lines. */
#define CFW_BT_DEBUG_LINES 14
#define CFW_BT_DEBUG_COLS  23
#define CFW_BT_DEBUG_BYTES (CFW_BT_DEBUG_LINES * (CFW_BT_DEBUG_COLS + 1) - 1)
void cfw_bt_debug_dump(volatile char *buf);
/* Bluetooth > Log (debug builds, src/ui/bt_log.txt "@@BTLOG" placeholder of
 * CFW_BT_LOG_BYTES): UART traffic, ours as "AT...", the module's as it sent
 * them, and "# " events, newest first, each stamped with the worker's
 * time in seconds since boot (clock_ms); an entry wraps onto indented rows.
 * The page scrolls. */
#define CFW_BT_LOG_ROWS  120
#define CFW_BT_LOG_BYTES (CFW_BT_LOG_ROWS * (CFW_BT_DEBUG_COLS + 1) - 1)
void cfw_bt_log_dump(volatile char *buf);
/* build.py --bt-log (2.0.4): the same log, oldest first and not cut, saved to
 * iPod_Control\Device\CFWBTnn.TXT (one file per boot) by the render task.
 * Other builds: does nothing. */
void cfw_bt_log_save(void);
extern unsigned cfw_bt_debug_clipped; /* fixed-width characters lost; host tests expect 0 */

/* 1 iff audio goes to the BT module over I2S: source is I2S and an
 * A2DP link is up (+A2DPSTAT 3, 4 or 5). Safe to call from any thread;
 * reads volatile bytes only. The BT-gated resampler-lock shims in
 * src/features/resampler_lock.c use this to decide whether to force the
 * pipeline to 44.1 kHz output or pass it through unchanged. */
int cfw_bt_output_active(void);
#if defined(CFW_PLUGIN)
void cfw_bt_icon_changed(void); /* bt_plugin.c: the status-bar icon is another */
#endif
/* 1 while Bluetooth is on: the module answered and its radio is on. Any
 * thread; reads one volatile byte. */
int cfw_bt_radio_on(void);
#endif
