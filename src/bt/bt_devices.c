/* SPDX-License-Identifier: GPL-3.0-or-later */
/* The device list: paired devices, this search's results and the linked one. */

#include "bt_internal.h"
#include "irq.h"

/* "11:22:33:44:55:66" for a device without a name (MAC_HEX digits in). */
static void format_mac(char *dst, unsigned cap, const char *mac)
{
    unsigned used = 0;
    for (unsigned i = 0; mac[i] && used + 1 < cap; i++) {
        if (i && !(i & 1) && used + 2 < cap)
            dst[used++] = ':';
        dst[used++] = mac[i];
    }
    if (cap)
        dst[used] = 0;
}

/* The name a device is shown with: its name, or its formatted MAC. */
void device_label(char *dst, unsigned cap, const char *name, const char *mac)
{
    if (name[0])
        str_append(dst, 0, cap, name);
    else
        format_mac(dst, cap, mac);
}

/* Devices lists the paired devices and the linked one; Search lists what the
 * current search found. Caller holds the irq lock. */
int on_devices(const struct device_slot *device)
{
    return device->present && (device->paired || str_equal(device->mac, bt.link_mac));
}

int on_search(const struct device_slot *device)
{
    return device->present && device->found;
}

/* Slot of the n-th device a list shows, -1 past its end. */
int list_slot(int (*listed)(const struct device_slot *), unsigned n)
{
    for (unsigned i = 0; i < bt.device_count; i++) {
        if (listed(&bt.devices[i]) && !n--)
            return (int)i;
    }
    return -1;
}

unsigned found_count(void)
{
    unsigned count = 0;
    for (unsigned i = 0; i < bt.device_count; i++)
        count += on_search(&bt.devices[i]);
    return count;
}

int find_device(const char *mac)
{
    if (!mac[0])
        return -1;
    for (unsigned i = 0; i < bt.device_count; i++) {
        if (bt.devices[i].present && str_equal(bt.devices[i].mac, mac))
            return (int)i;
    }
    return -1;
}

/* Full storage reuses a slot no list shows: unpaired, not found by this
 * search, not linked, being connected or open on the Device page.
 * DEVICE_SLOTS if none. */
static unsigned stale_slot(void)
{
    for (unsigned i = 0; i < bt.device_count; i++) {
        const struct device_slot *device = &bt.devices[i];
        if (!device->paired && !device->found && !str_equal(device->mac, bt.link_mac) &&
            !str_equal(device->mac, bt.connect_mac) && !str_equal(device->mac, bt.selected_mac))
            return i;
    }
    return DEVICE_SLOTS;
}

/* Adds or updates a device by MAC. The module can report one device more than
 * once, and a paired device can show up in a scan; keep a single slot. A scan
 * result (`scanned`) not paired yet is listed on Search. */
static void remember_device(const char *mac, const char *name, int paired, int scanned)
{
    if (str_len(mac) != MAC_HEX)
        return;
    unsigned slot = 0;
    while (slot < bt.device_count && !str_equal(bt.devices[slot].mac, mac))
        slot++;
    int fresh = slot == bt.device_count;
    if (slot >= DEVICE_SLOTS)
        slot = stale_slot();
    if (slot >= DEVICE_SLOTS)
        return;
    uint32_t flags = cfw_irq_save();
    struct device_slot *device = &bt.devices[slot];
    str_append(device->mac, 0, sizeof(device->mac), mac);
    if (name[0] || fresh)
        str_append(device->name, 0, sizeof(device->name), name);
    device->present = 1;
    if (fresh) {
        device->paired = 0;
        device->found = 0;
    }
    if (paired)
        device->paired = 1;
    if (scanned && !device->paired)
        device->found = 1;
    if (slot == bt.device_count)
        bt.device_count++;
    cfw_irq_restore(flags);
}

/* Empties the list. Only for Forget All, which first goes back to the
 * Bluetooth screen, so no cursor is left below the removed rows (drop_slot). */
void forget_devices(void)
{
    uint32_t flags = cfw_irq_save();
    for (unsigned i = 0; i < DEVICE_SLOTS; i++) {
        bt.devices[i].present = 0;
        bt.devices[i].paired = 0;
        bt.devices[i].found = 0;
        bt.devices[i].mac[0] = 0;
        bt.devices[i].name[0] = 0;
    }
    bt.device_count = 0;
    cfw_irq_restore(flags);
}

/* Removes slot `i`, moving the rows below it up; caller holds the irq lock.
 * Hiding rows is safe because cfw_ui_show goes through MenuItem_SetVisible:
 * its 'LitE' notification makes the menu model rebuild its visible-row map.
 * The 2026-10-20 reset came from writing the hidden flag directly: the
 * model's stale map then pointed a row draw at a hidden row, and its row
 * getter (2.0.4 0x08194608) calls System_Abort on that.
 * The open question is only a cursor left past the end, so rows are removed
 * when the cursor can't be below them: a list about to open (Devices,
 * Search), Search Again (cursor on the status row, above the results) and
 * Forget This Device (Device page on top, the cursor on the forgotten row;
 * Search stays the last Devices row). */
void drop_slot(unsigned i)
{
    for (; i + 1 < bt.device_count; i++) {
        /* field by field: a struct copy emits memcpy (no libc) */
        struct device_slot *to = &bt.devices[i];
        const struct device_slot *from = &bt.devices[i + 1];
        to->present = from->present;
        to->paired = from->paired;
        to->found = from->found;
        str_append(to->mac, 0, sizeof(to->mac), from->mac);
        str_append(to->name, 0, sizeof(to->name), from->name);
    }
    if (bt.device_count) {
        struct device_slot *last = &bt.devices[--bt.device_count];
        last->present = 0;
        last->paired = 0;
        last->found = 0;
        last->mac[0] = 0;
        last->name[0] = 0;
    }
}

/* Forget This Device succeeded: its Devices row goes (see drop_slot). The
 * row's back="true" has already popped the Device page, so the list is on
 * screen with the cursor on this row and Search below it: in range. A
 * device this search found stays on Search, unpaired: that list has no row
 * below its results to keep the cursor in range. */
void remove_device(const char *mac)
{
    uint32_t flags = cfw_irq_save();
    int slot = find_device(mac);
    if (slot >= 0 && bt.devices[slot].found)
        bt.devices[slot].paired = 0;
    else if (slot >= 0)
        drop_slot((unsigned)slot);
    cfw_irq_restore(flags);
}

/* Drops every device no list keeps outside a search: unpaired, not linked
 * and not being connected. Caller holds the irq lock. */
static void drop_unpaired(void)
{
    unsigned i = 0;
    while (i < bt.device_count) {
        const struct device_slot *device = &bt.devices[i];
        if (!device->paired && !str_equal(device->mac, bt.link_mac) &&
            !str_equal(device->mac, bt.connect_mac))
            drop_slot(i);
        else
            i++;
    }
}

/* UI task, Devices about to open (CFW_BT_Devices_Open): results of an
 * earlier search are dropped, unless a search still runs (Search may be
 * reopened from this list). Devices shows only paired and linked ones. */
void open_devices(void)
{
    uint32_t flags = cfw_irq_save();
    if (bt.search_state != SEARCH_ACTIVE)
        drop_unpaired();
    cfw_irq_restore(flags);
}

/* UI task: entering Search (CFW_BT_Search_Open, before the page shows) or
 * selecting its status row (Search Again; the cursor is on that row, above
 * the results). Starts a fresh search; a running one just keeps going. Not
 * while a connect is queued or paging (the radio would scan and page at
 * once); the earlier results stay listed. A new search forgets a failed
 * connect. */
void start_search(void)
{
    if (bt.power_state != POWER_ON || bt.search_state == SEARCH_ACTIVE || bt.connect_mac[0])
        return;
    uint32_t flags = cfw_irq_save();
    drop_unpaired();
    for (unsigned i = 0; i < bt.device_count; i++)
        bt.devices[i].found = 0;
    bt.failed_mac[0] = 0;
    bt.search_state = SEARCH_ACTIVE;
    cfw_irq_restore(flags);
    request_set(REQ_SEARCH);
}

/* The iPod is an A2DP source: only sinks (headphones, speakers, car audio)
 * can take its audio, so Search hides phones, computers and the like. The
 * last field of a +SCAN line is the Class of Device, 6 hex digits; its major
 * class (bits 12..8) is 0x04, Audio/Video, for every audio sink. A missing or
 * unreadable class keeps the device listed. */
enum { COD_MAJOR_AUDIO_VIDEO = 0x04 };

static int audio_sink_class(const char *line, char sep)
{
    const char *last = 0;
    for (const char *p = line; *p; p++) {
        if (*p == sep)
            last = p;
    }
    if (!last)
        return 1;
    uint32_t cod = 0;
    unsigned digits = 0;
    for (const char *p = last + 1; *p && *p != ' '; p++, digits++) {
        char c = *p;
        int value = c >= '0' && c <= '9' ? c - '0' :
                    c >= 'A' && c <= 'F' ? c - 'A' + 10 :
                    c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1;
        if (value < 0 || digits >= 6)
            return 1;
        cod = cod << 4 | (uint32_t)value;
    }
    if (digits != 6 || !cod)
        return 1;
    return ((cod >> 8) & 0x1f) == COD_MAJOR_AUDIO_VIDEO;
}

/* +SCAN=S starts a scan and +SCAN=E ends it; results are
 * +SCAN=idx,rssi,addrtype,MAC,name,cod. */
void handle_scan(const char *rest)
{
    if ((rest[0] == 'E' || rest[0] == 'S') && !rest[1])
        return;
    char sep = field_separator(rest);
    const char *p = rest;
    char mac[MAC_HEX + 1], name[NAME_LEN + 1];
    if (!skip_fields(&p, sep, 3))
        return;
    while (*p == ' ')
        p++;
    copy_field(mac, sizeof(mac), &p, sep);
    if (*p != sep)
        return;
    copy_tail(name, sizeof(name), p + 1, sep, 1);
    if (!audio_sink_class(rest, sep))
        return;
    remember_device(mac, name, 0, 1);
}

/* +A2DPDEV=MAC{,name}: the remote end of the current A2DP link, sent on
 * connect and in reply to AT+A2DPINFO. The device is bonded, so it lists as
 * paired even when it was not in the AT+PLIST/scan rows yet. */
void handle_a2dp_dev(const char *rest)
{
    char sep = field_separator(rest);
    const char *p = rest;
    char mac[MAC_HEX + 1], name[NAME_LEN + 1];
    while (*p == ' ')
        p++;
    copy_field(mac, sizeof(mac), &p, sep);
    if (str_len(mac) != MAC_HEX)
        return;
    name[0] = 0;
    if (*p == sep)
        copy_tail(name, sizeof(name), p + 1, sep, 0);
    remember_device(mac, name, 1, 0);
    uint32_t flags = cfw_irq_save();
    str_append(bt.link_mac, 0, sizeof(bt.link_mac), mac);
    cfw_irq_restore(flags);
    bt.info_needed = 0;
}

/* +PLIST=idx,profiles,MAC,name per paired device, then +PLIST=E. */
void handle_plist(const char *rest)
{
    if (rest[0] == 'E' && !rest[1])
        return;
    char sep = field_separator(rest);
    const char *p = rest;
    char mac[MAC_HEX + 1], name[NAME_LEN + 1];
    if (!skip_fields(&p, sep, 2))
        return;
    while (*p == ' ')
        p++;
    copy_field(mac, sizeof(mac), &p, sep);
    name[0] = 0;
    if (*p == sep)
        copy_tail(name, sizeof(name), p + 1, sep, 0);
    remember_device(mac, name, 1, 0);
}

/* MACs as the module prints them; compared without regard to case. */
int mac_equal(const char *a, const char *b)
{
    for (;; a++, b++) {
        char x = *a >= 'a' && *a <= 'f' ? (char)(*a - 32) : *a;
        char y = *b >= 'a' && *b <= 'f' ? (char)(*b - 32) : *b;
        if (x != y)
            return 0;
        if (!x)
            return 1;
    }
}

