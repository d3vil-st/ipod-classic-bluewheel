/* SPDX-License-Identifier: GPL-3.0-or-later */

#ifndef CFW_EXTRA_H
#define CFW_EXTRA_H

/*
 * CFW_EXTRA.BIN v1 format:
 *
 *   0x00  4   magic 'CFWX' (little-endian 0x58574643)
 *   0x04  2   version = 1
 *   0x06  2   header_size = 16
 *   0x08  4   load_addr   -- RAM address the body is linked to
 *   0x0C  4   entry_offset -- bytes from load_addr to entry fn
 *   0x10  N   code bytes
 *
 * The compile-time CFW_EXTRA_LOAD_ADDR MUST match the file's load_addr
 * field; the on-device bootloader (src/core/settings.S:cfw_boot_test)
 * rejects any mismatch so a build-tool/payload drift fails safely
 * instead of writing a stray RAM region.
 *
 * CFW_EXTRA_LOAD_ADDR must lie inside a RAM window nothing else uses;
 * see the per-firmware notes below.
 */
/* Unsuffixed so these constants parse cleanly from both C and GAS
 * (src/core/settings.S includes this header). */
#define CFW_EXTRA_MAGIC            0x58574643  /* 'CFWX' little-endian */
#define CFW_EXTRA_VERSION          1
#define CFW_EXTRA_HEADER_SIZE      16

/* CFW_EXTRA_LOAD_ADDR sits in the window the heap push reserves
 * (src/core/hooks.c moves both heap-base literals to 0x08c00000). The
 * window starts at the native heap base (0x08b32b58 on 2.0.4, 0x08ae18b8 on
 * 1.1.2), so the same addresses work on both; 0x08b40000 is also above
 * 2.0.4's FS cache (0x08b00000..0x08b30000).
 * CFW_EXTRA_LIMIT is the first byte the extra (code + data + bss) must
 * not reach; extra.lds.S asserts it at link time. It stops below the
 * resource scratch (src/core/resources.h, 0x08bf0000).
 *
 * CFW_EXTRA_ABI_ADDR: the ABI handoff struct (src/bt/extra_abi.h),
 * one page below the extra, inside the same window. */
/* 1.3, the iPod Video: no heap push. OSOS runs its
 * image at 0 and nothing uses the RAM after it up to 8 MiB, where its RW
 * data copy starts (0x10800004); the osos image may end at 0x738800
 * (firmware.json image_limit; past 0x736800 flash.py moves rsrc), the
 * ABI page follows, then the extra (src/pp/loader.c reads it there). */
#if defined(OSOS_FIRMWARE_13)
#define CFW_EXTRA_LOAD_ADDR        0x00739000
#define CFW_EXTRA_ABI_ADDR         0x00738800
#define CFW_EXTRA_LIMIT            0x007f0000
#endif
/* Bluetooth as one plugin (bt_plugin.c): no fixed address at all. The ABI
 * page, with every word below, is a block of the plugin's own. */
#if defined(CFW_PLUGIN) && !defined(__ASSEMBLER__)
extern unsigned char cfw_bt_page[];
#define CFW_EXTRA_ABI_ADDR         ((unsigned long)cfw_bt_page)
#endif
/* build.py passes LOAD_ADDR and LIMIT when the payload has a high section
 * (payload.lds.S): CFW_EXTRA then starts after it. These are the defaults. */
#ifndef CFW_EXTRA_LOAD_ADDR
#define CFW_EXTRA_LOAD_ADDR        0x08b40000
#endif
#ifndef CFW_EXTRA_ABI_ADDR
#define CFW_EXTRA_ABI_ADDR         0x08b3f000
#endif
/* Settings model handoff: words (uintptr_t) [0] magic, [1] the model. The main payload's
 * property hook (settings.c) stores the `model` every Settings property read
 * gets; bt_menu.c notifies it so views bound to a (0x8900, id) source repaint, the
 * way OSOS's own setting toggles do. Host tests point it at a fake. */
#ifndef CFW_SETTINGS_MODEL_ADDR
#define CFW_SETTINGS_MODEL_ADDR    (CFW_EXTRA_ABI_ADDR + 0x7f8)
#endif
#define CFW_SETTINGS_MODEL_MAGIC   0x4d544553u /* 'SETM' */
/* Status-bar Bluetooth icon: words (uintptr_t)
 * [0] CFW_STATUSBAR_MAGIC | icon, written by bt_menu.c; [1] the Power provider
 * the main payload's getter (src/core/statusbar.c) last answered and
 * [2] that pointer ^ CFW_STATUSBAR_PROVIDER_KEY; bt_menu.c sends the provider a
 * 'Draw' notify when the icon changes. The page is not cleared at boot, so
 * neither side trusts a word without its magic or check. */
#ifndef CFW_STATUSBAR_ADDR
#define CFW_STATUSBAR_ADDR         (CFW_EXTRA_ABI_ADDR + 0x7e0)
#endif
#define CFW_STATUSBAR_MAGIC        0x42544900u /* 'BTI' in the top three bytes */
#define CFW_STATUSBAR_MAGIC_MASK   0xffffff00u
#define CFW_STATUSBAR_PROVIDER_KEY 0x50575250u /* 'PWRP' */
/* Icons (defines: settings.S and extra.lds.S include this header too). */
#define CFW_STATUSBAR_NONE         0
#define CFW_STATUSBAR_ON           1
#define CFW_STATUSBAR_CONNECTED    2
#define CFW_STATUSBAR_MISSING      3
#define CFW_STATUSBAR_ICONS        4
/* The (Power model, property) the templates' Bluetooth slot reads: glossy
 * sprites on the white bars, flat ones on the near-black bar (About's detail
 * pages, Disk Mode, coloured Now Playing), as the padlock's 0x8c02 / 0x8c01. */
#if defined(OSOS_FIRMWARE_13)
/* 1.3: the main provider's properties
 * (white bars, Now Playing's); an element's ID is signed 16-bit, so below
 * 0x8000. A bound picture fetches again on a notify of its type, 'BMap'. */
#define CFW_STATUSBAR_PROPERTY      0x7b10u
#define CFW_STATUSBAR_DARK_PROPERTY 0x7b11u
#define CFW_STATUSBAR_DRAW         0x424d6170u /* 'BMap' */
#else
#define CFW_STATUSBAR_PROPERTY      0x8c03u
#define CFW_STATUSBAR_DARK_PROPERTY 0x8c04u
#define CFW_STATUSBAR_DRAW         0x44726177u /* 'Draw', as the Hold handler sends */
#endif
/* Disk mode: one word, CFW_DISK_MODE_ACTIVE while
 * OSOS is in disk mode, anything else otherwise. The main payload's call-site
 * shims (src/bt/disk_mode.c) write it around DiskMode_Enter / DiskMode_Exit
 * and clear it at boot (cfw_extra_boot_start), since the page survives a warm
 * reset; the BT worker only reads it. */
/* Right-panel reads: words (uintptr_t) [0] a Settings property bt_menu.c
 * watches (its panel text's Str ID), [1] how many reads of it the main
 * payload's property hook has seen. A model notify makes OSOS re-read a
 * property only while a view shows it, so a notify with no read after it
 * means the panel is gone. The page is not cleared at boot; only changes
 * of [1] count. */
#ifndef CFW_PANEL_READS_ADDR
#define CFW_PANEL_READS_ADDR       (CFW_EXTRA_ABI_ADDR + 0x7d0)
#endif
#ifndef CFW_DISK_MODE_ADDR
#define CFW_DISK_MODE_ADDR         (CFW_EXTRA_ABI_ADDR + 0x7d8)
#endif
#define CFW_DISK_MODE_ACTIVE       0x44534b31u /* 'DSK1' */
/* Preferences record (firmware with
 * OSOS_PREFS_CFW_BYTE): words (uintptr_t) [0] the record OSOS_PREFERENCES_LOAD
 * got, [1] that ^ CFW_PREFS_KEY. The main payload's preferences hook
 * (settings.S) writes them at every boot before CFW_EXTRA loads; the BT
 * worker keeps its settings byte there. */
#ifndef CFW_PREFS_ADDR
#define CFW_PREFS_ADDR             (CFW_EXTRA_ABI_ADDR + 0x7c8)
#endif
#define CFW_PREFS_KEY              0x50524546 /* 'PREF' */
#ifndef CFW_EXTRA_LIMIT
#define CFW_EXTRA_LIMIT            0x08bf0000
#endif

#endif /* CFW_EXTRA_H */
