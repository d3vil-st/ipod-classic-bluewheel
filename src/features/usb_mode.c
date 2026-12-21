/* SPDX-License-Identifier: GPL-3.0-or-later */
/* The usbmode plugin: Settings > USB Mode, what the iPod is for a computer
 * the next time it is plugged in.
 *
 *   Disk            the iPod as Apple made it: a disk
 *   Audio           a USB sound card (the usbdac plugin)
 *   Screen Sharing  a disk that also shows its screen and takes its
 *                   buttons from the computer (the remote plugin)
 *
 * The row is not the plugin's whose mode it shows: it offers the modes of
 * the plugins that are loaded, however many. A plugin with a mode
 * offers it here once the plugins are loaded (cfw_plugin_ready) and asks
 * which is chosen when the computer enumerates the iPod (plugin_interfaces.h
 * struct cfw_usbmode_interface); a mode whose plugin is not loaded is not
 * offered, and if it was the one chosen the iPod is a disk. With no mode but
 * Disk offered (USB DAC and Screen Sharing both switched off, the iPod without
 * either) there is nothing to choose: the row is hidden, and shown again as
 * soon as a plugin offers a mode.
 *
 * The choice is a byte of the Preferences record (OSOS_PREFS_USBDAC_BYTE:
 * alignment padding no stock code touches): 0xc0 | mode, anything else reads
 * Disk; so it survives a restart, and Reset All Settings makes it Disk. It is
 * the byte and the values the USB DAC wrote when the row was its own. */
#include <stdint.h>
#include "bindings.h"
#include "osos.h"
#include "plugin.h"
#include "plugin_interfaces.h"
#include "sites.h"
#include "usb_mode_ui.h"

enum { PREFS_MAGIC = 0xc0, PREFS_MAGIC_MASK = 0xe0, PREFS_MODE_MASK = 0x1f };

static const struct cfw_core_api *core;
static volatile uint8_t *preferences;
static volatile uint32_t offered = 1u << CFW_USB_DISK;
static volatile uint8_t shown; /* the row's value has been written */
static volatile uint8_t stale; /* and a mode was offered since */

/* The Preferences record once OSOS has loaded it, else 0. */
static volatile uint8_t *record(void)
{
    volatile uint8_t *found = preferences;
    if (!found || ((uintptr_t)found & 3) || *(volatile uint32_t *)found != OSOS_PREFS_VERSION)
        return 0;
    return found;
}

static uint32_t chosen(void)
{
    volatile uint8_t *found = record();
    uint8_t value = found ? found[OSOS_PREFS_USBDAC_BYTE] : 0;
    uint32_t mode = (value & PREFS_MAGIC_MASK) == PREFS_MAGIC ? value & PREFS_MODE_MASK : 0;
    return mode < CFW_USB_MODES && (offered >> mode & 1) ? mode : CFW_USB_DISK;
}

static void choose(uint32_t mode)
{
    volatile uint8_t *found = record();
    uint8_t value = (uint8_t)(PREFS_MAGIC | mode);
    if (found && found[OSOS_PREFS_USBDAC_BYTE] != value) {
        found[OSOS_PREFS_USBDAC_BYTE] = value;
        found[OSOS_PREFS_DIRTY] = 1;
    }
}

/* The Settings row only while there is a mode besides Disk to choose. Once
 * the plugins' menus are in (the core registers their rows with OSOS's list
 * of items then), so from cfw_plugin_ready on. */
static volatile uint8_t ready;

static void row_visible(void)
{
    if (ready)
        OSOS_CALL(OSOS_MENU_ITEM_SET_VISIBLE, int (*)(uint32_t, uint32_t))(
            CFW_USB_Mode_Item, (offered & ~(1u << CFW_USB_DISK)) != 0);
}

static void offer(uint32_t mode)
{
    if (mode < CFW_USB_MODES && !(offered >> mode & 1)) {
        offered |= 1u << mode;
        stale = 1;
        row_visible();
    }
}

/* A phrase of usb_mode.ui in the current language, else its English, into
 * the Str `value`. */
static void write_value(uint32_t value, uint32_t phrase, const char *english)
{
    uint32_t length = 0;
    const char *text = osos_localized_string(phrase);
    if (!text)
        text = english;
    while (text[length])
        length++;
    osos_resource_set(osos_resource_bank(), 0x53747220u /* 'Str ' */, value, text, length + 1);
}

/* UI task: the row's blue value and the Settings right panel's, in the
 * current language. The row has the mode's word, short enough to leave the
 * row's title whole; the panel its name ("Screen" / "Screen Sharing"). */
static void render(void)
{
    static const uint32_t words[CFW_USB_MODES] = {CFW_USB_T_Disk, CFW_USB_T_Audio,
                                                  CFW_USB_T_Screen};
    static const uint32_t names[CFW_USB_MODES] = {CFW_USB_T_Disk, CFW_USB_T_Audio,
                                                  CFW_USB_T_ScreenSharing};
    static const char *const english_words[CFW_USB_MODES] = {"Disk", "Audio", "Screen"};
    static const char *const english_names[CFW_USB_MODES] = {"Disk", "Audio", "Screen Sharing"};
    uint32_t mode = chosen();
    write_value(CFW_USB_Mode_Value, words[mode], english_words[mode]);
    write_value(CFW_USB_Panel_Value, names[mode], english_names[mode]);
    osos_menu_item_changed(CFW_USB_Mode_Item);
    if (core->settings_model) {
        osos_model_notify(core->settings_model, OSOS_NOTIFY_ANY, CFW_USB_Mode_Value);
        osos_model_notify(core->settings_model, OSOS_NOTIFY_ANY, CFW_USB_Panel_Value);
    }
}

static int named(const char *action, const char *name)
{
    for (uint32_t i = 0;; i++) {
        if (action[i] != name[i])
            return 0;
        if (!name[i])
            return 1;
    }
}

/* The row chosen: the next mode that is offered, round. */
static int action(void *controller, const char *name, uint32_t argument)
{
    (void)controller;
    if (argument == OSOS_ACTION_SUPPORT_QUERY)
        return 1;
    if (named(name, "CFW_USB_Mode_Toggle")) {
        uint32_t mode = chosen();
        do {
            mode = (mode + 1) % CFW_USB_MODES;
        } while (!(offered >> mode & 1));
        choose(mode);
        shown = 1;
        stale = 0;
        render();
    }
    return 1;
}

/* Every property read of the Settings model comes by (UI task, the resource
 * bank live): the first writes the row's value, as does one after a mode was
 * offered. None is ours to answer. */
static int property(uint32_t type, uint32_t property, uintptr_t *out)
{
    (void)type;
    (void)property;
    (void)out;
    if (!shown || stale) {
        shown = 1;
        stale = 0;
        render();
    }
    return 0;
}

static const struct cfw_usbmode_interface interface = {
    .offer = offer,
    .chosen = chosen,
};

int cfw_plugin_init(const struct cfw_core_api *api)
{
    core = api;
    preferences = api->preferences;
    api->publish(CFW_PLUGIN_ID, &interface);
    api->actions("CFW_USB_", action);
    api->properties(property);
    return 0;
}

/* After every plugin's cfw_plugin_init: the plugins with a mode offer it in
 * their cfw_plugin_ready, before or after this one. */
void cfw_plugin_ready(const struct cfw_core_api *api)
{
    (void)api;
    ready = 1;
    row_visible();
}
