/* SPDX-License-Identifier: GPL-3.0-or-later */
/* What plugins publish for each other (plugin.h publish / lookup): the ids
 * they publish under, which are their features' bits (build.py PROFILE_BITS;
 * tests/test_plugins.py holds the two together), and the interfaces. A lookup
 * gives 0 while the plugin is not loaded. Append only, like the core's API. */
#ifndef CFW_PLUGIN_INTERFACES_H
#define CFW_PLUGIN_INTERFACES_H

#define CFW_ID_BT       0u
#define CFW_ID_BLE      1u
#define CFW_ID_FORMATS  2u
#define CFW_ID_USBDAC   15u
#define CFW_ID_WAVEFORM 17u

/* Bluetooth. radio_on: the module is powered; output_active: the I2S output
 * feeds it (a link is up), so the output runs at 44.1 kHz. debug: for the
 * plugin's own debug sidecar (struct cfw_bt_debug_interface,
 * src/bt/bt_debug_interface.h). */
struct cfw_bt_interface {
    int (*radio_on)(void);
    int (*output_active)(void);
    const void *debug;
};

#endif
