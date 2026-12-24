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
#define CFW_ID_USBMODE  20u
#define CFW_ID_STATUSBAR 21u

/* Bluetooth. radio_on: the module is powered; output_active: the I2S output
 * feeds it (a link is up), so the output runs at 44.1 kHz. debug: for the
 * plugin's own debug sidecar (struct cfw_bt_debug_interface,
 * src/bt/bt_debug_interface.h). */
struct cfw_bt_interface {
    int (*radio_on)(void);
    int (*output_active)(void);
    const void *debug;
};

/* FLAC, Opus and Vorbis (src/formats/). Their sources describe a track to
 * OSOS as AAC; described says what the one with this length and bit rate, as
 * OSOS was told them, really is. 0: none of ours. bits: of a FLAC track's
 * samples, as in the file; bit_rate: the file's. Any task. */
enum { CFW_FORMATS_FLAC = 1, CFW_FORMATS_OPUS, CFW_FORMATS_VORBIS };
struct cfw_formats_track {
    uint32_t kind, bits, bit_rate;
};
struct cfw_formats_interface {
    int (*described)(uint32_t duration_ms, uint32_t bit_rate, struct cfw_formats_track *track);
};

/* USB Mode (src/features/usb_mode.c): what the iPod is for a computer. A
 * plugin with a mode of its own offers it once the plugins are loaded
 * (cfw_plugin_ready), which puts it in the Settings row's round; chosen is
 * the mode set there, Disk when that mode's plugin has not offered it. Ask
 * when the computer enumerates the iPod: the choice may change while it is
 * plugged in and counts from the next time. */
enum { CFW_USB_DISK = 0, CFW_USB_AUDIO, CFW_USB_SCREEN_SHARING, CFW_USB_MODES };
struct cfw_usbmode_interface {
    void (*offer)(uint32_t mode);
    uint32_t (*chosen)(void);
};

/* The status bar's icons (src/features/status_bar.c): a slot for each plugin
 * that has one, from Play leftwards. claim, from cfw_plugin_ready on: `icon`
 * says what the slot shows, a BMap resource of the plugin's (toolkit/
 * statusbar.py icons()), 0 for nothing; dark: the near-black bar's flat one.
 * It is asked on the UI task as a bar is drawn. changed, on any task: ask
 * again. */
enum { CFW_STATUS_BLUETOOTH = 0, CFW_STATUS_SCREEN, CFW_STATUS_SLOTS };
typedef uint32_t (*cfw_status_icon_fn)(uint32_t dark);
struct cfw_statusbar_interface {
    void (*claim)(uint32_t slot, cfw_status_icon_fn icon);
    void (*changed)(void);
};

#endif
