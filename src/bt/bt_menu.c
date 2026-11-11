/* SPDX-License-Identifier: GPL-3.0-only */
/* UI task side: the 'CFWR' refresh message, render() and the menu actions. */

#include "bt_internal.h"
#include "osos.h"
#include "irq.h"
#include "extra.h" /* CFW_SETTINGS_MODEL_ADDR, CFW_STATUSBAR_ADDR, CFW_DISK_MODE_ADDR */
#include "sites.h" /* OSOS_FONT_PREFLIGHT_SCREEN_NEXT_CALL: our glyphs are drawn */

/* Live menu refresh. Menu redraws must run on the UI task (the notify path
 * reads the calling task's UI context), so the BT task posts a private
 * 'CFWR' message to the UI task's loop when the visible state changes, and
 * the handler cfw_bt_action registered there calls render(). */
#define CFW_MESSAGE_REFRESH 0x43465752u /* 'CFWR' */
enum { REFRESH_CHECK_TICKS = 5 };

static void *ui_port;              /* UI task's message port, set on the UI task */
static volatile uint8_t refresh_queued;
/* Set from hold() until release() is done: no 'CFWR' posts (and so no
 * render(): Str rewrites, menu notifications, row show/hide) reach the UI
 * task while the iPod is asleep, in case UI activity is what wakes it. */
volatile uint8_t refresh_paused;
static uint32_t posted_signature;

static int refresh_handler(uint32_t *message, void *arg)
{
    (void)message;
    (void)arg;
    refresh_queued = 0;
    render();
    return 1;
}

/* UI task only: remember its port and hook the refresh message. Called from
 * every Bluetooth action (always the UI task) as well as at CFW_EXTRA start,
 * which may run on another task if CFW_EXTRA loaded early from the
 * preferences hook: a different port here means the earlier link was wrong. */
/* Headset volume (+SPKVOL, bt.c handle_spkvol): Volume_Set with notify on
 * the UI task, as the iAP remote's Volume_StepUp does, so the volume bar
 * shows the change. msg[1] = the iPod level. */
#define CFW_MESSAGE_VOLUME 0x43465756u /* 'CFWV' */

static int volume_handler(uint32_t *message, void *arg)
{
    (void)arg;
    void *volume = osos_volume_peek();
    log_event("vol set", message[1], volume != 0);
    if (volume)
        osos_volume_set(volume, message[1], 1);
    vol.pending = -1;
    return 1;
}

#if defined(OSOS_HANDLE_AUDIO_NEXT) && defined(OSOS_PLAYER_INSTANCE)
/* Headset and companion play / pause / next / prev (bt.c press_key):
 * the audio handlers on the UI task, no key event. msg[1] = the audio key. */
#define CFW_MESSAGE_KEY 0x4346574bu /* 'CFWK' */

static int key_handler(uint32_t *message, void *arg)
{
    (void)arg;
    audio_key(message[1]);
    return 1;
}

int post_key(uint32_t key)
{
    if (!ui_port)
        return 0;
    uint32_t message[7] = {CFW_MESSAGE_KEY, key, 0, 0, 0, 0, 0};
    return osos_message_post(ui_port, ui_port, message);
}
#endif

/* BT task: 1 when queued on the UI task. */
int post_volume(uint32_t level)
{
    if (!ui_port)
        return 0;
    uint32_t message[7];
    message[0] = CFW_MESSAGE_VOLUME;
    message[1] = level;
    for (unsigned i = 2; i < 7; i++)
        message[i] = 0;
    return osos_message_post(ui_port, ui_port, message);
}

#if defined(CFW_BT_COMPANION) && defined(OSOS_PLAYER_INSTANCE)
/* Companion Now Playing (bt.c): the track's strings are database reads and
 * seeking notifies the player's listeners, so both run here. msg[1] = the
 * seek position, ms. */
#define CFW_MESSAGE_METADATA 0x4346574du /* 'CFWM' */
#define CFW_MESSAGE_SEEK     0x43465753u /* 'CFWS' */
#define CFW_MESSAGE_PLAY_MODE 0x43465750u /* 'CFWP': msg[1] 1 repeat / 0 shuffle, msg[2] mode */

struct now_playing_meta np_meta;

/* UTF-16 to UTF-8, whole characters up to META_TEXT bytes. Control
 * characters become spaces (the text goes out in one AT line), unpaired
 * surrogates U+FFFD. */
static void utf8_from_utf16(char *out, const uint16_t *text, unsigned units)
{
    unsigned used = 0;
    for (unsigned i = 0; i < units; i++) {
        uint32_t c = text[i];
        if (c >= 0xd800 && c < 0xdc00 && i + 1 < units && text[i + 1] >= 0xdc00 &&
            text[i + 1] < 0xe000)
            c = 0x10000 + ((c - 0xd800) << 10) + (text[++i] - 0xdc00);
        else if (c >= 0xd800 && c < 0xe000)
            c = 0xfffd;
        if (c < 0x20 || c == 0x7f)
            c = ' ';
        unsigned n = c < 0x80 ? 1 : c < 0x800 ? 2 : c < 0x10000 ? 3 : 4;
        if (used + n > META_TEXT)
            break;
        if (n == 1) {
            out[used++] = (char)c;
            continue;
        }
        out[used++] = (char)((n == 2 ? 0xc0 : n == 3 ? 0xe0 : 0xf0) | (c >> (6 * (n - 1))));
        for (unsigned k = n - 1; k > 0; k--)
            out[used++] = (char)(0x80 | ((c >> (6 * (k - 1))) & 0x3f));
    }
    out[used] = 0;
}

static int metadata_handler(uint32_t *message, void *arg)
{
    (void)message;
    (void)arg;
    static const uintptr_t readers[3] = {
        OSOS_RECORD_TITLE_NAME, OSOS_RECORD_ARTIST_NAME, OSOS_RECORD_ALBUM_NAME,
    };
    char *const fields[3] = { np_meta.title, np_meta.artist, np_meta.album };
    struct osos_media_item_value item;
    uint16_t text[256];
    void *player = osos_player_peek();
    void *record = 0;
    if (player && osos_media_browser_ready() && osos_player_current_item(player, &item))
        record = (void *)(uintptr_t)item.word[2];
    for (unsigned i = 0; i < 3; i++) {
        fields[i][0] = 0;
        if (record) {
            unsigned units = osos_record_text(readers[i], record, text);
            utf8_from_utf16(fields[i], text + 1, units);
        }
    }
    np_meta.ready = 1;
    return 1;
}

static int seek_handler(uint32_t *message, void *arg)
{
    (void)arg;
    void *player = osos_player_peek();
    log_event("seek", message[1], player != 0);
    if (player)
        osos_player_seek(player, message[1]);
    return 1;
}

static int play_mode_handler(uint32_t *message, void *arg)
{
    (void)arg;
    void *player = osos_player_peek();
    log_event(message[1] ? "repeat" : "shuffle", message[2], player != 0);
    if (player && message[2] <= 2) {
        if (message[1])
            osos_player_set_repeat(player, message[2]);
        else
            osos_player_set_shuffle(player, message[2]);
    }
    return 1;
}

static int post_companion(uint32_t type, uint32_t value, uint32_t extra)
{
    if (!ui_port)
        return 0;
    uint32_t message[7];
    message[0] = type;
    message[1] = value;
    message[2] = extra;
    for (unsigned i = 3; i < 7; i++)
        message[i] = 0;
    return osos_message_post(ui_port, ui_port, message);
}

/* BT task: 1 when queued; np_meta.ready says when the strings are in. */
int post_metadata(void)
{
    np_meta.ready = 0;
    return post_companion(CFW_MESSAGE_METADATA, 0, 0);
}

int post_seek(uint32_t ms)
{
    return post_companion(CFW_MESSAGE_SEEK, ms, 0);
}

int post_play_mode(uint32_t repeat, uint32_t mode)
{
    return post_companion(CFW_MESSAGE_PLAY_MODE, repeat, mode);
}
#endif

static void link_ui_task(void)
{
    void *port = osos_task_port();
    if (!port || port == ui_port)
        return;
    osos_message_add_handler(CFW_MESSAGE_REFRESH, refresh_handler, 0);
    osos_message_add_handler(CFW_MESSAGE_VOLUME, volume_handler, 0);
#if defined(OSOS_HANDLE_AUDIO_NEXT) && defined(OSOS_PLAYER_INSTANCE)
    osos_message_add_handler(CFW_MESSAGE_KEY, key_handler, 0);
#endif
#if defined(CFW_BT_COMPANION) && defined(OSOS_PLAYER_INSTANCE)
    osos_message_add_handler(CFW_MESSAGE_METADATA, metadata_handler, 0);
    osos_message_add_handler(CFW_MESSAGE_SEEK, seek_handler, 0);
    osos_message_add_handler(CFW_MESSAGE_PLAY_MODE, play_mode_handler, 0);
#endif
    ui_port = port;
    refresh_queued = 0;
}

uint32_t hash_bytes(uint32_t hash, const void *data, unsigned size)
{
    const uint8_t *bytes = (const uint8_t *)data;
    while (size--)
        hash = (hash ^ *bytes++) * 16777619u;
    return hash;
}

/* Everything render() shows. Torn reads only cause one extra redraw. */
static uint32_t visible_signature(void)
{
    uint8_t flags[7] = {
        bt.power_state, bt.search_state, bt.a2dp, bt.device_count,
        bt.forget_state, bt.forget_all_busy,
        (uint8_t)(bt.rssi_known ? bt.signal_bars + 1 : 0),
    };
    uint32_t hash = hash_bytes(2166136261u, flags, sizeof(flags));
    /* While the Settings preview shows the panel, every poll repaints it:
     * panel_shown learns from the read that follows whether it is up. */
    uint32_t polls = bt.panel_hover ? bt.rssi_polls : 0;
    hash = hash_bytes(hash, &polls, sizeof(polls));
    hash = hash_bytes(hash, bt.link_mac, sizeof(bt.link_mac));
    hash = hash_bytes(hash, bt.connect_mac, sizeof(bt.connect_mac));
    hash = hash_bytes(hash, bt.failed_mac, sizeof(bt.failed_mac));
    hash = hash_bytes(hash, bt.module_name, sizeof(bt.module_name));
    hash = hash_bytes(hash, bt.devices, sizeof(bt.devices));
    return hash_bytes(hash, bt.status, sizeof(bt.status));
}

/* BT task, when a signal read is due for the Settings preview: whether its
 * right panel is still up. A model notify makes OSOS re-read the panel's text
 * only while a view shows it (the main payload counts the reads,
 * CFW_PANEL_READS_ADDR), and every poll repaints it (visible_signature): no
 * read since the last poll, the cursor has left the row. The first poll after
 * the hover goes ahead. */
int panel_shown(void)
{
    volatile uintptr_t *reads = (volatile uintptr_t *)CFW_PANEL_READS_ADDR;
    if (!bt.panel_hover)
        return 0;
    uint32_t count = (uint32_t)reads[1];
    if (bt.panel_checked && count == bt.panel_reads) {
        bt.panel_hover = 0;
        log_event("panel gone", count, LOG_NONE);
        return 0;
    }
    bt.panel_checked = 1;
    bt.panel_reads = count;
    return 1;
}

/* BT task: post at most one refresh at a time, only on a change. */
static uint32_t refresh_tick;

void refresh_check(void)
{
    if (!ui_port || refresh_queued || refresh_paused ||
        dbg.heartbeat - refresh_tick < REFRESH_CHECK_TICKS)
        return;
    refresh_tick = dbg.heartbeat;
    uint32_t signature = visible_signature();
    if (signature == posted_signature)
        return;
    /* Element by element: an aggregate initializer emits memset (no libc). */
    uint32_t message[7];
    message[0] = CFW_MESSAGE_REFRESH;
    for (unsigned i = 1; i < 7; i++)
        message[i] = 0;
    refresh_queued = 1;
    if (osos_message_post(ui_port, ui_port, message))
        posted_signature = signature;
    else
        refresh_queued = 0;
}

static const struct cfw_ui_action *const device_rows[DEVICE_ROWS] = {
    &cfw_bt_device1, &cfw_bt_device2, &cfw_bt_device3,
    &cfw_bt_device4, &cfw_bt_device5, &cfw_bt_device6,
};
static const struct cfw_ui_action *const found_rows[DEVICE_ROWS] = {
    &cfw_bt_found1, &cfw_bt_found2, &cfw_bt_found3,
    &cfw_bt_found4, &cfw_bt_found5, &cfw_bt_found6,
};

/* --- resource / UI helpers ----------------------------------------------- */

/* UI thread only. */

void set_resource_string(uint32_t resource, const char *text)
{
    if (!resource)
        return;
    osos_resource_set(osos_resource_bank(), STR_TYPE, resource, text,
                      str_len(text) + 1);
}

/* Tell the Settings model that `property` changed, as OSOS's own setting
 * toggles do (ToggleSetting_Shuffle: model vtable +0x58, '****', 0x89xx).
 * Views bound to a (0x8900, property) source re-read it: the right panel's
 * state is bound to (0x8900, CFW_BT_Power_Value). The model is the one the
 * main payload's property hook last saw; nothing happens before that. */
static void settings_notify(uint32_t property)
{
    const volatile uintptr_t *slot = (const volatile uintptr_t *)CFW_SETTINGS_MODEL_ADDR;
    if (slot[0] == CFW_SETTINGS_MODEL_MAGIC && slot[1])
        osos_model_notify((void *)slot[1], OSOS_NOTIFY_ANY, property);
}

/* Action labels are SORC (text source) IDs. A generated SORC holds one block,
 * {0x80, string id, 1}, after the count/size/kind header; return that string id. */
uint32_t label_string(uint32_t source)
{
    uint32_t size = 0;
    const uint32_t *words = osos_resource_get(osos_resource_bank(), SORC_TYPE, source,
                                              &size);
    if (!words || size < 20 || words[0] != 1 || words[2] != SORC_TYPE ||
        words[3] != 0x80)
        return 0;
    return words[4];
}

/* UI task: a <phrase> of bluetooth.ui in the current language (OSOS's
 * language bank, else the main bank), or `english` without one. */
static const char *tr(uint32_t id, const char *english)
{
    const char *text = id ? osos_localized_string(id) : 0;
    return text && text[0] ? text : english;
}

/* Search's status row; order matches cfw_bt_scan_states in bluetooth.ui. */
enum scan_label { SCAN_AGAIN, SCAN_ACTIVE, SCAN_NONE_FOUND, SCAN_OFF };

static unsigned scan_label(void)
{
    if (bt.power_state != POWER_ON)
        return SCAN_OFF;
    if (bt.search_state == SEARCH_ACTIVE)
        return SCAN_ACTIVE;
    if (bt.search_state == SEARCH_DONE && !found_count())
        return SCAN_NONE_FOUND;
    return SCAN_AGAIN;
}

/* Caller holds the irq lock. The device is being connected: the user's
 * connect from the tap on, or one the module or autoconnect started. */
static int connecting_to(const char *mac)
{
    return str_equal(mac, bt.connect_mac) ||
           (str_equal(mac, bt.link_mac) && bt.a2dp == A2DP_CONNECTING);
}

/* One device row: the device's label (connected/connecting/failed marked),
 * hidden past the end of its list. Rows stay listed while Bluetooth is off
 * (selecting one then does nothing): going off can happen with a list open
 * (sleep, Missing). */
static void render_row(const struct cfw_ui_action *row, int (*listed)(const struct device_slot *),
                       unsigned n)
{
    /* count==0 marks a zero stub; skip without touching row->labels. */
    if (!row || row->count == 0 || !row->labels)
        return;
    char text[NAME_LEN + 48];
    /* Looked up before the lock: a resource lookup with interrupts off. */
    const char *connected = tr(CFW_BT_T_Connected, "Connected");
    const char *connecting = tr(CFW_BT_T_Connecting, "Connecting...");
    const char *failed = tr(CFW_BT_T_CouldntConnect, "Couldn't Connect");
    uint32_t flags = cfw_irq_save();
    int slot = list_slot(listed, n);
    if (slot >= 0) {
        const struct device_slot *device = &bt.devices[slot];
        device_label(text, sizeof(text), device->name, device->mac);
        unsigned used = str_len(text);
        /* Connecting first: switching devices, link_mac names the new one
         * while the old link is still up. */
        const char *state =
            connecting_to(device->mac)                                        ? connecting :
            str_equal(device->mac, bt.link_mac) && bt.a2dp >= A2DP_CONNECTED ? connected :
            str_equal(device->mac, bt.failed_mac)                             ? failed : 0;
#ifdef OSOS_FONT_PREFLIGHT_SCREEN_NEXT_CALL
        if (state == connected && bt.rssi_known && bt.signal_bars) {
            /* Signal in place of "(Connected)" while there is one (no
             * reading yet, or zero bars, keeps the text): one phone-style
             * glyph, 5 bars with signal_bars lit. toolkit/glyphs.py draws
             * them over CJK16's U+2673..U+2677 (the row's fallback font);
             * the hidden CFW_BT_Glyphs row gets them baked (UI.md
             * "Characters OSOS draws"). */
            char glyph[4] = { (char)0xe2, (char)0x99, (char)(0xb2 + bt.signal_bars), 0 };
            used = str_append(text, used, sizeof(text), " ");
            str_append(text, used, sizeof(text), glyph);
        } else
#endif
        if (state) {
            used = str_append(text, used, sizeof(text), " (");
            used = str_append(text, used, sizeof(text), state);
            str_append(text, used, sizeof(text), ")");
        }
    } else {
        str_append(text, 0, sizeof(text), "(empty)");
    }
    cfw_irq_restore(flags);
    set_resource_string(label_string(row->labels[0]), text);
    cfw_ui_status(row, 0);
    cfw_ui_show(row, slot >= 0);
}

/* Power state the menu last showed. The task changes power_state on its own
 * (Starting -> On/Missing), but only the UI thread can redraw, so the menu
 * lags until the next action. A Power tap on a stale label must only redraw,
 * never toggle: "Starting..." tapped after the task reached On would
 * otherwise switch Bluetooth off. */
static uint8_t rendered_power = POWER_OFF;

#if defined(OSOS_FIRMWARE_13)
/* The iPod Video's Device page opens from each device row (it has no hold)
 * and starts with Connect, or Disconnect for the connected device
 * (bluetooth.ui video="true"). */
enum { DEV_CONNECT, DEV_DISCONNECT };

/* Under cfw_irq_save: device `slot` is the connected one (it reads
 * "Connected", not one being connected to), as for a Devices row. */
static int is_linked(int slot)
{
    return bt.power_state == POWER_ON && slot >= 0 && bt.a2dp >= A2DP_CONNECTED &&
           str_equal(bt.devices[slot].mac, bt.link_mac) &&
           !str_equal(bt.devices[slot].mac, bt.connect_mac);
}
#endif

/* Device page, opened by a hold on a Devices row: the device as its title,
 * Cancel, Forget This Device. */
static void render_device_page(void)
{
    char name[NAME_LEN + 8]; /* a formatted MAC is 17 characters */
    uint32_t flags = cfw_irq_save();
    int slot = find_device(bt.selected_mac);
    int paired = slot >= 0 && bt.devices[slot].paired;
#if defined(OSOS_FIRMWARE_13)
    int linked = is_linked(slot);
#endif
    device_label(name, sizeof(name), bt.selected_name, bt.selected_mac);
    cfw_irq_restore(flags);

    /* The page's title is the device (bluetooth.ui dynamic-title). */
    set_resource_string(CFW_BT_Device_Title, name);
    cfw_ui_status(&cfw_bt_devforget,
                  bt.forget_state != FORGET_READY &&
                          str_equal(bt.forget_mac, bt.selected_mac)
                      ? bt.forget_state
                      : paired ? FORGET_READY : FORGET_NOT_PAIRED);
#if defined(OSOS_FIRMWARE_13)
    cfw_ui_status(&cfw_bt_devconnect, linked ? DEV_DISCONNECT : DEV_CONNECT);
#endif
}

/* Status-bar icon (src/core/statusbar.c): none while Off, grey while On,
 * blue while connected, crossed when the module is missing. While starting,
 * stopping or checking, the last settled icon stays, so it doesn't flicker. */
static uint8_t statusbar_icon = CFW_STATUSBAR_NONE;

static void render_statusbar(void)
{
    uint8_t icon = statusbar_icon;
    switch (bt.power_state) {
    case POWER_OFF:     icon = CFW_STATUSBAR_NONE; break;
    case POWER_MISSING: icon = CFW_STATUSBAR_MISSING; break;
    case POWER_ON:
        icon = bt.a2dp >= A2DP_CONNECTED ? CFW_STATUSBAR_CONNECTED : CFW_STATUSBAR_ON;
        break;
    default:            break;
    }
    volatile uintptr_t *slot = (volatile uintptr_t *)CFW_STATUSBAR_ADDR;
    uintptr_t word = CFW_STATUSBAR_MAGIC | icon;
    if (slot[0] == word)
        return;
    statusbar_icon = icon;
    slot[0] = word;
    /* Repaint the slot as the Hold handler repaints the padlock. Nothing to
     * tell before the getter has run: the bar then reads the new word. */
    uintptr_t provider = slot[1];
    log_event("icon", icon, LOG_NONE);
    if (provider && slot[2] == (provider ^ CFW_STATUSBAR_PROVIDER_KEY)) {
        osos_model_notify((void *)provider, CFW_STATUSBAR_DRAW, CFW_STATUSBAR_PROPERTY);
        osos_model_notify((void *)provider, CFW_STATUSBAR_DRAW, CFW_STATUSBAR_DARK_PROPERTY);
    }
}

void render(void)
{
    uint32_t flags;
    rendered_power = bt.power_state;
    render_statusbar();
    cfw_ui_status(&cfw_bt_scan, scan_label());
    /* 2.0.4 Power is a Clicker-style inline <toggle>; the row shows
     * the current state as a blue label on the right. CFW_BT_Power_Value
     * is the Str the generator allocated for that label -- rewrite
     * it on every render so On/Starting/Off/Missing stay in sync.
     * set_resource_string short-circuits on resource==0 so a stub
     * build (no toggle emitted) is a safe no-op. The matching
     * osos_menu_item_changed call tells the Settings view to re-fetch
     * the row's SORC and repaint; without it the view keeps the cached
     * blue value from the first render and Power taps appear to do
     * nothing even though the Str updated. */
    /* While connected the value shows the device instead of "On", like the
     * iOS status line. A link the module raised on its own gets its
     * link_mac from AT+A2DPINFO; until that reply lands it reads "Connected".
     * A dock accessory holds Bluetooth off and Power is refused until it
     * leaves; "Docked" says why (the status line isn't on the menu). Wired
     * headphones hold it off too, "Headphones", but Power still turns it on
     * (bt_power.c). */
    char power_value[NAME_LEN + 32], linked_label[NAME_LEN + 8];
    const char *word =
        bt.power_state == POWER_STARTING ? tr(CFW_BT_T_Starting, "Starting...") :
        bt.power_state == POWER_STOPPING ? tr(CFW_BT_T_TurningOff, "Turning off...") :
        bt.power_state == POWER_CHECKING ? tr(CFW_BT_T_Checking, "Checking...") :
        bt.power_state == POWER_MISSING  ? tr(CFW_BT_T_NotFound, "Not Found") :
        cfw_bt_docked()                  ? tr(CFW_BT_T_Docked, "Docked") :
        cfw_bt_headphones_held()         ? tr(CFW_BT_T_Headphones, "Headphones") :
        bt.power_state != POWER_ON       ? tr(CFW_BT_T_Off, "Off") :
        bt.a2dp < A2DP_CONNECTED         ? tr(CFW_BT_T_On, "On") :
                                           tr(CFW_BT_T_Connected, "Connected");
    flags = cfw_irq_save();
    int linked = find_device(bt.link_mac);
    if (linked >= 0)
        device_label(linked_label, sizeof(linked_label), bt.devices[linked].name,
                     bt.devices[linked].mac);
    /* Linked to a known device: its name instead of "Connected". */
    str_append(power_value, 0, sizeof(power_value),
               bt.power_state == POWER_ON && bt.a2dp >= A2DP_CONNECTED && !cfw_bt_docked() &&
               linked >= 0 ? linked_label : word);
    cfw_irq_restore(flags);
    set_resource_string(CFW_BT_Power_Value, power_value);
    osos_menu_item_changed(CFW_BT_Power_Item);
    /* The right panel (Bluetooth page, Settings hover preview): the Power
     * row's value, then, while the Settings preview polls it, the signal
     * glyph after it, as on a Devices row ("\n" puts it on a line of its
     * own, device 2026-11-04; the user wanted it beside the name). Its own
     * Str through a (0x8900, id) source: a UI-resources notify on the ID
     * didn't repaint it (device, 2026-10-28); the Settings model's does. */
    char panel[sizeof(power_value) + 8];
    unsigned used = str_append(panel, 0, sizeof(panel), power_value);
#ifdef OSOS_FONT_PREFLIGHT_SCREEN_NEXT_CALL
    if (bt.panel_hover && bt.rssi_known && bt.signal_bars) {
        char glyph[5] = { ' ', (char)0xe2, (char)0x99, (char)(0xb2 + bt.signal_bars), 0 };
        used = str_append(panel, used, sizeof(panel), glyph);
    }
#endif
    (void)used;
    set_resource_string(CFW_BT_Panel_Value, panel);
    settings_notify(CFW_BT_Panel_Value);
    /* Devices and Settings only while the module is on; bluetooth.ui starts
     * them hidden. They sit below the Power row, where the cursor is when
     * this changes. */
    cfw_ui_show(&cfw_bt_devices_row, bt.power_state == POWER_ON);
    cfw_ui_show(&cfw_bt_settings_row, bt.power_state == POWER_ON);
    /* Devices and Search: render_row hides rows past the end of a list. */
    for (unsigned i = 0; i < DEVICE_ROWS; i++) {
        render_row(device_rows[i], on_devices, i);
        render_row(found_rows[i], on_search, i);
    }
    cfw_ui_status(&cfw_bt_forgetall,
                  bt.power_state != POWER_ON ? FORGET_ALL_OFF :
                  bt.forget_all_busy         ? FORGET_ALL_BUSY : FORGET_ALL_READY);
    render_device_page();
    /* Bluetooth > Settings: inline toggles, blue value on the right. */
    char name[MODULE_NAME_LEN + 1];
    flags = cfw_irq_save();
    str_append(name, 0, sizeof(name), bt.module_name[0] ? bt.module_name : "-");
    cfw_irq_restore(flags);
    set_resource_string(CFW_BT_Name_Value, name);
    osos_menu_item_changed(CFW_BT_Name_Item);
    set_resource_string(CFW_BT_AutoConn_Value,
                        bt.autoconn ? tr(CFW_BT_T_On, "On") : tr(CFW_BT_T_Off, "Off"));
    osos_menu_item_changed(CFW_BT_AutoConn_Item);
    set_resource_string(CFW_BT_Input_Value,
                        bt.source == SOURCE_I2S    ? tr(CFW_BT_T_Digital, "Digital") :
                        bt.source == SOURCE_LINEIN ? tr(CFW_BT_T_LineOut, "Line Out") : "-");
    osos_menu_item_changed(CFW_BT_Input_Item);
#ifdef CFW_BT_COMPANION
    set_resource_string(CFW_BT_Ble_Value,
                        bt.ble ? tr(CFW_BT_T_On, "On") : tr(CFW_BT_T_Off, "Off"));
    osos_menu_item_changed(CFW_BT_Ble_Item);
#endif
}

/* --- entry points -------------------------------------------------------- */

void cfw_bt_load(void)
{
    if (bt.initialized)
        return;
    bt.initialized = 1;
    bt.source = SOURCE_UNKNOWN; /* read from the module (AT+I2SCFG) */
    bt.power_state = POWER_OFF;
    bt.search_state = SEARCH_DISABLED;
    prefs_load(); /* stored settings, if any, replace those */
}

/* UI thread. Returns 0 if the worker could not be started. */
int ensure_task(void)
{
    if (bt.task_started)
        return 1;
    if (!osos_task_spawn("CFW BT", cfw_bt_task, TASK_PRIORITY, TASK_STACK_BYTES))
        return 0;
    bt.task_started = 1;
    return 1;
}

/* CFW_EXTRA start (the "CFW Boot" task at boot, or the UI task on the first
 * Settings open if that load failed): start the worker and have it ask the
 * module for its state; see sync_sequence. */
void cfw_bt_start(void)
{
    cfw_bt_load();
    log_line("# ", bt.task_started ? "start (again)" : "start");
    link_ui_task();
    if (bt.power_state != POWER_OFF)
        return;
    /* Before the spawn: the worker can run at once (higher priority) and
     * must already see the check pending (bt_power.c hold_at_start). */
    set_power(POWER_CHECKING);
    set_status("Checking module");
    request_set(REQ_SYNC);
    if (!ensure_task()) {
        set_power(POWER_OFF);
        set_status("Task start failed");
    }
}

/* Settings > Name shows the module's name; any name but MODULE_NAME and the
 * factory one is the iPod's (see name_sequence). */
static int module_has_ipod_name(void)
{
    return bt.module_name[0] && !str_equal(bt.module_name, MODULE_NAME) &&
           !str_prefix(bt.module_name, FACTORY_NAME);
}

/* UI task: the iPod's iTunes name as AT+NAME takes it (ASCII, no comma: the
 * module would read one as its suffix parameter). Curly quotes become ASCII
 * ones; other characters outside ASCII are dropped. With the module on the
 * iPod's name, a rename in iTunes is written to the module. */
static void read_ipod_name(void)
{
    uint16_t utf16[MODULE_NAME_LEN * 2];
    unsigned count = osos_ipod_name(utf16, sizeof(utf16) / sizeof(utf16[0]));
    char name[MODULE_NAME_LEN + 1];
    unsigned used = 0;
    for (unsigned i = 0; i < count && used < MODULE_NAME_LEN; i++) {
        uint16_t c = utf16[i];
        if (c == 0x2018 || c == 0x2019)
            c = '\'';
        else if (c == 0x201c || c == 0x201d)
            c = '"';
        else if (c == ',')
            c = ' ';
        if (c < 0x20 || c > 0x7e || (c == ' ' && !used))
            continue;
        name[used++] = (char)c;
    }
    while (used && name[used - 1] == ' ')
        used--;
    name[used] = 0;
    uint32_t flags = cfw_irq_save();
    str_append(bt.ipod_name, 0, sizeof(bt.ipod_name), name);
    /* Once per name: a module that refuses or alters it would otherwise get
     * an AT+NAME= write (flash) on every menu open. */
    int renamed = bt.power_state == POWER_ON && name[0] && module_has_ipod_name() &&
                  !str_equal(bt.module_name, name) && !str_equal(bt.name_followed, name);
    if (renamed) {
        str_append(bt.wanted_name, 0, sizeof(bt.wanted_name), name);
        str_append(bt.name_followed, 0, sizeof(bt.name_followed), name);
    }
    cfw_irq_restore(flags);
    if (renamed)
        request_set(REQ_NAME);
}

/* UI task, irq lock held: Connect on device `slot` (a Search row, the Device
 * page). Its row reads "Connecting..." at once. Until the task sends
 * AT+A2DPCONN the last tap wins; after that, taps wait for it to settle, so
 * one device is paged at a time. A tap on the device already connected or
 * being connected does nothing. Returns 1 if REQ_CONNECT is to be set. */
static int queue_connect(int slot)
{
    if (bt.power_state != POWER_ON || slot < 0 || bt.connect_sent)
        return 0;
    const char *mac = bt.devices[slot].mac;
    if (str_equal(mac, bt.link_mac) && bt.a2dp >= A2DP_CONNECTING)
        return 0;
    str_append(bt.connect_mac, 0, sizeof(bt.connect_mac), mac);
    bt.failed_mac[0] = 0;
    return 1;
}

void *cfw_bt_action_controller;

/* Devices: the row the cursor rests on (its rest event, CFW_BT_R<n>), -1 on
 * none or on Search. A hold is a layout event that doesn't say the row. */
static int8_t hover_row = -1;
/* A hold opened the Device page and nothing has closed it yet. A Devices
 * row's chosen meanwhile can only be the hold's release reaching the list:
 * it is dropped (once), not taken as a connect. */
static uint8_t hold_open;

/* The Devices list came on screen (1) or went (0): bt.c reads the signal
 * of the linked device only while it shows. */
static void devices_shown(int shown)
{
    bt.devices_seen_ms = clock_ms();
    bt.devices_open = (uint8_t)shown;
}

/* "CFW_BT_R<n>" (refresh-per-row on Devices): the rest event of row n. */
static int match_rest_action(const char *action, int *hover)
{
    if (!str_prefix(action, "CFW_BT_R"))
        return 0;
    char digit = action[8];
    if (digit < '1' || digit > '9' || action[9])
        return 0;
    *hover = digit - '1' < DEVICE_ROWS ? digit - '1' : -1;
    return 1;
}

/* "<prefix>1".."<prefix>6": the row index on its list. */
static int match_row_action(const char *action, const char *prefix, unsigned *row)
{
    while (*prefix) {
        if (*action++ != *prefix++)
            return 0;
    }
    if (action[0] < '1' || action[0] > '0' + DEVICE_ROWS || action[1])
        return 0;
    *row = (unsigned)(action[0] - '1');
    return 1;
}

int cfw_bt_action(const char *action, uint32_t argument)
{
    /* From the main payload's status-bar getter, on the UI task from the
     * first bar drawn at boot (src/core/statusbar.c): link the refresh
     * message, so the row and the icon follow the worker before anyone
     * opens Settings (device, 2026-11-01: they read "Off" until the
     * Bluetooth row was selected, the first link before). No render here:
     * the caller is in the middle of a draw; the next refresh posts it. */
    if (cfw_string_equal(action, "CFW_BT_Link")) {
        if (argument != OSOS_ACTION_SUPPORT_QUERY) {
            cfw_bt_load();
            log_line("# ", "ui link");
            link_ui_task();
            posted_signature = 0;
        }
        return 1;
    }
    unsigned row = 0;
    int hover = -1;
    /* Refresh; short: it is on every row. */
    /* Resting on Bluetooth in Settings: its preview shows the right panel. */
    int preview = cfw_string_equal(action, "CFW_BT_Hover");
    int rest = cfw_string_equal(action, "CFW_BT_R") || match_rest_action(action, &hover) ||
               preview;
    int open = cfw_string_equal(action, "CFW_BT_Open")
            || cfw_string_equal(action, "CFW_BT_Devices_Open") || rest;
    int hold = cfw_string_equal(action, "CFW_BT_Hold");
    int dev_cancel = cfw_string_equal(action, "CFW_BT_DevCancel")
                  || cfw_string_equal(action, "CFW_BT_DevBack");
    int search_back = cfw_string_equal(action, "CFW_BT_SearchBack");
    int devices_back = cfw_string_equal(action, "CFW_BT_DevicesBack");
    int dev_forget = cfw_string_equal(action, "CFW_BT_DevForget");
#if defined(OSOS_FIRMWARE_13)
    int dev_connect = cfw_string_equal(action, "CFW_BT_DevConnect");
#else
    const int dev_connect = 0;
#endif
    int forget_all = cfw_string_equal(action, "CFW_BT_ForgetAll");
    int autoconn = cfw_string_equal(action, "CFW_BT_AutoConn_Toggle");
    int input = cfw_string_equal(action, "CFW_BT_Input_Toggle");
    int name = cfw_string_equal(action, "CFW_BT_Name_Toggle");
#ifdef CFW_BT_COMPANION
    int ble = cfw_string_equal(action, "CFW_BT_Ble_Toggle");
#endif
    int power = cfw_string_equal(action, "CFW_BT_Power_Toggle");
    int search = cfw_string_equal(action, "CFW_BT_Search_Open")
              || cfw_string_equal(action, "CFW_BT_Scan");
    int paired_row = match_row_action(action, "CFW_BT_Device", &row);
    int found_row = !paired_row && match_row_action(action, "CFW_BT_Found", &row);
    int device = paired_row || found_row;

    if (!(open || power || search || device || hold || dev_cancel || search_back || dev_forget ||
          dev_connect || devices_back ||
          forget_all || autoconn || input || name
#ifdef CFW_BT_COMPANION
          || ble
#endif
          ))
        return 0;
    if (argument == OSOS_ACTION_SUPPORT_QUERY)
        return 1;
    cfw_bt_load();
    link_ui_task();
    /* The preview's panel gets the signal (panel_shown); any other of our
     * actions ends it, the Bluetooth page's own panel included. */
    if (preview) {
        ((volatile uintptr_t *)CFW_PANEL_READS_ADDR)[0] = CFW_BT_Panel_Value;
        bt.panel_checked = 0;
    }
    bt.panel_hover = (uint8_t)preview;
    /* Page opens and the Name toggle, not CFW_BT_R (resting on any row). */
    if ((open && !rest) || name)
        read_ipod_name();
    /* A Bluetooth menu action means disk mode is over (its screen has no
     * menu): fallback in case it ended without the hooked DiskMode_Exit. */
    if (*(volatile uint32_t *)CFW_DISK_MODE_ADDR == CFW_DISK_MODE_ACTIVE)
        *(volatile uint32_t *)CFW_DISK_MODE_ADDR = 0;
    /* Search's repeated scans run while its page is open: from its open
     * until its Menu, or Devices / Bluetooth (or a Devices row) showing. */
    if (cfw_string_equal(action, "CFW_BT_Devices_Open")) {
        open_devices();
        hover_row = 0; /* a list opens with the cursor on its first row */
        hold_open = 0;
        bt.search_open = 0;
        devices_shown(1);
    } else if (cfw_string_equal(action, "CFW_BT_Search_Open")) {
        hover_row = -1; /* back from Search, the cursor is on its row */
        bt.search_open_ms = clock_ms();
        bt.search_open = 1;
        devices_shown(0);
    } else if (match_rest_action(action, &hover)) {
        hover_row = (int8_t)hover;
        bt.search_open = 0;
        devices_shown(1);
    } else if (search_back || cfw_string_equal(action, "CFW_BT_Open")) {
        bt.search_open = 0;
        devices_shown(search_back); /* Search goes back to Devices */
    } else if (devices_back) {
        devices_shown(0);
    }

    if (power) {
        if (bt.power_state != rendered_power) {
            /* Stale label: the render() below shows the real state. */
        } else if (bt.power_state == POWER_ON) {
            /* Show the transition now; power_off_sequence sets Off. */
            set_power(POWER_STOPPING);
            request_set(REQ_POWER_OFF);
        } else if (bt.power_state != POWER_STARTING &&
                   bt.power_state != POWER_STOPPING &&
                   bt.power_state != POWER_CHECKING) {
            if (cfw_bt_docked()) {
                set_status("Dock accessory in use");
            } else if (ensure_task()) {
                /* First: hold_check puts a held Starting back to Off. */
                cfw_bt_headphones_override();
                set_power(POWER_STARTING);
                set_status("Starting module");
                request_set(REQ_POWER_ON);
            } else {
                set_power(POWER_MISSING);
                set_status("Task start failed");
            }
        }
    } else if (search) {
        start_search();
    } else if (found_row) {
        /* A Search result connects at once (no hold page: there is nothing
         * else to do with a device that isn't paired yet). Its row reads
         * "Connecting...", then "Connected" and it joins Devices. During a
         * scan it goes out when the scan ends (search_sequence). */
        uint32_t flags = cfw_irq_save();
        int queued = queue_connect(list_slot(on_search, row));
        cfw_irq_restore(flags);
        if (queued)
            request_set(REQ_CONNECT);
    } else if (paired_row && hold_open) {
        hold_open = 0;
        log_event("hold up", row, LOG_NONE);
    } else if (paired_row) {
        /* A Devices row connects, or disconnects the connected device (one
         * that reads "Connected", not one being connected to). */
        hover_row = (int8_t)row;
        uint32_t flags = cfw_irq_save();
        int slot = list_slot(on_devices, row);
        int disconnect = bt.power_state == POWER_ON && slot >= 0 &&
                         bt.a2dp >= A2DP_CONNECTED &&
                         str_equal(bt.devices[slot].mac, bt.link_mac) &&
                         !str_equal(bt.devices[slot].mac, bt.connect_mac);
        int queued = !disconnect && queue_connect(slot);
        cfw_irq_restore(flags);
        if (disconnect)
            request_set(REQ_DISCONNECT);
        else if (queued)
            request_set(REQ_CONNECT);
    } else if (hold) {
        /* Select held on Devices: the Device page for the device under the
         * cursor, nothing on Search. The hold event can't skip its own
         * navigator step, so the page comes from controller.CFW_BT_Device
         * (hold-opens), posted only for a device: it runs once this returns,
         * after render() below has written the title. */
        uint32_t flags = cfw_irq_save();
        int slot = hover_row >= 0 ? list_slot(on_devices, (unsigned)hover_row) : -1;
        if (slot >= 0) {
            str_append(bt.selected_mac, 0, sizeof(bt.selected_mac), bt.devices[slot].mac);
            str_append(bt.selected_name, 0, sizeof(bt.selected_name), bt.devices[slot].name);
        }
        cfw_irq_restore(flags);
        log_event("hold", (uint32_t)hover_row, (uint32_t)slot);
        if (slot >= 0 && cfw_bt_action_controller) {
            hold_open = 1;
            devices_shown(0); /* the Device page covers it */
            osos_controller_post_event(cfw_bt_action_controller, "CFW_BT_Device");
        }
    } else if (dev_cancel) {
        hold_open = 0;
        devices_shown(1); /* both go back to Devices */
    } else if (dev_connect) {
#if defined(OSOS_FIRMWARE_13)
        /* The Device page's Connect: as a Devices row on the Classic. */
        uint32_t flags = cfw_irq_save();
        int slot = find_device(bt.selected_mac);
        int disconnect = is_linked(slot);
        int queued = !disconnect && queue_connect(slot);
        cfw_irq_restore(flags);
        log_event("dev connect", (uint32_t)slot, (uint32_t)disconnect);
        if (disconnect)
            request_set(REQ_DISCONNECT);
        else if (queued)
            request_set(REQ_CONNECT);
#endif
    } else if (dev_forget) {
        hold_open = 0;
        devices_shown(1);
        hover_row = -1; /* the row goes; the cursor then rests on another */
        int selected = find_device(bt.selected_mac);
        if (bt.power_state == POWER_ON && selected >= 0 && bt.devices[selected].paired &&
            bt.forget_state != FORGET_BUSY) {
            str_append(bt.forget_mac, 0, sizeof(bt.forget_mac), bt.selected_mac);
            bt.forget_state = FORGET_BUSY;
            request_set(REQ_FORGET);
        }
    } else if (forget_all) {
        if (bt.power_state == POWER_ON && !bt.forget_all_busy) {
            bt.forget_all_busy = 1;
            request_set(REQ_FORGET_ALL);
        }
    } else if (input) {
        /* Line-out (module line-in, I2SCFG=0) <-> I2S (I2SCFG=7). The module
         * stores it, so it can only change while Bluetooth is on; the task
         * writes it and reboots the module. */
        if (bt.power_state == POWER_ON) {
            bt.source = bt.source == SOURCE_I2S ? SOURCE_LINEIN : SOURCE_I2S;
            request_set(REQ_SOURCE);
        }
    } else if (name) {
        /* iPod Classic <-> the iPod's name. Only while Bluetooth is on: the
         * module stores it; the task writes it and the row follows. */
        if (bt.power_state == POWER_ON) {
            uint32_t flags = cfw_irq_save();
            str_append(bt.wanted_name, 0, sizeof(bt.wanted_name),
                       module_has_ipod_name() ? MODULE_NAME : bt.ipod_name);
            cfw_irq_restore(flags);
            if (bt.wanted_name[0])
                request_set(REQ_NAME);
        }
    } else if (autoconn) {
        /* Shown at once; the task writes AT+AUTOCONN and reads it back. */
        if (bt.power_state == POWER_ON) {
            bt.autoconn = !bt.autoconn;
            request_set(REQ_AUTOCONN);
        }
#ifdef CFW_BT_COMPANION
    } else if (ble) {
        /* The module stores it (its profile): only while Bluetooth is on;
         * the task writes it and restarts the module. */
        if (bt.power_state == POWER_ON) {
            bt.ble = !bt.ble;
            request_set(REQ_BLE);
        }
#endif
    }
    /* open, and every action: redraw from the current state on this thread. */
    render();
    return 1;
}

