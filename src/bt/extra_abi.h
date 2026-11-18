/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * Fixed-address ABI handoff between the main CFW payload and
 * CFW_EXTRA.BIN on 2.0.4.
 *
 * Main payload lives in the dead-zone (0x086d9a68, 16 KiB inside
 * Apple's .text). CFW_EXTRA.BIN loads at RAM 0x08b40000 (above the
 * FS cache, inside the pushed-reserved window Apple's heap can't
 * reach because the heap literals were pushed to 0x08c00000). The
 * two can't take each other's addresses at link time -- they're
 * built in separate passes. So they rendezvous via this struct
 * written at a fixed RAM address inside the reserved window.
 *
 *   0x08b3f000  one 4 KiB page below CFW_EXTRA_LOAD_ADDR, inside
 *               the 0x08b32b58..0x08c00000 reserved window; Apple
 *               never allocates here while the heap push is live.
 *
 * CFW_EXTRA's entry (src/bt/extra_main.c) writes the struct
 * right after osos_task_spawn succeeds, then returns to the loader.
 * The main payload reads the slot on every cfw_settings_action
 * call; if `magic` matches, it forwards CFW_BT_* action strings
 * through `bt_action` and otherwise falls back to the stock
 * dispatcher.
 */

#ifndef CFW_EXTRA_ABI_H
#define CFW_EXTRA_ABI_H

#include <stdint.h>
#include "extra.h"

/* Address from src/bt/extra.h (0x08b3f000 on 2.0.4 and 1.1.2). */
#define CFW_EXTRA_ABI_RAM_ADDR ((uint32_t)CFW_EXTRA_ABI_ADDR)
/* 'XXAE' little-endian (v4 added bt_radio_on; v3 dropped bt_state_dump) --
 * rotate it if the struct ever changes shape; the main payload checks exact
 * match so an old CFW_EXTRA.BIN with a stale struct can't be mis-dispatched. */
#define CFW_EXTRA_ABI_MAGIC    0x58584145u
#if defined(OSOS_FIRMWARE_13)
#define CFW_EXTRA_ABI_VERSION  0x1308u /* v4, the 1.3 page engine (with rested), FLAC */
#else
#define CFW_EXTRA_ABI_VERSION  4u
#endif

struct cfw_extra_abi {
    uint32_t magic;      /* CFW_EXTRA_ABI_MAGIC */
    uint32_t version;    /* CFW_EXTRA_ABI_VERSION */
    /* Settings action forwarder. Called from the main payload's
     * cfw_settings_action for action strings starting with CFW_BT_
     * when magic + version match. Signature matches bt.c's
     * cfw_bt_action; return value propagates (nonzero == handled). */
    int  (*bt_action)(const char *action, uint32_t argument);
    /* 1 while audio goes to the BT module over I2S. The main payload's
     * resampler-lock shims (src/features/resampler_lock.c) call this on
     * every music track bind; it must stay cheap and lock-free. */
    int  (*bt_output_active)(void);
    /* 1 while Bluetooth is on (the module answered, radio on). The main
     * payload's deep-sleep alarm shim (src/bt/deep_sleep.c) asks it when
     * light sleep starts. */
    int  (*bt_radio_on)(void);
#if defined(OSOS_FIRMWARE_13)
    /* The 1.3 page engine (struct cfw_ui_engine, src/pp/pp.h): the generated
     * pages live in CFW_EXTRA, and the payload's hooks call it (ui_hooks.c). */
    const void *ui;
    /* FLAC playback (struct cfw_flac_media_api, src/pp/flac_api.h), or 0 in
     * a build without it: the payload's audio hooks (flac_hooks.c). */
    const void *flac;
#endif
};

#endif
