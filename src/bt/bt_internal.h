/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef CFW_BT_INTERNAL_H
#define CFW_BT_INTERNAL_H

/* Shared by the Bluetooth worker's files (CFW_EXTRA):
 *   bt.c          worker task, AT protocol, command sequences
 *   bt_menu.c     UI task: refresh messages, render(), cfw_bt_action
 *   bt_devices.c  the device list (paired, found, linked) and its +lines
 *   bt_power.c    sleep / dock holds, disk mode
 *   bt_debug.c    Bluetooth > Debug and > Log (CFW_DEBUG_UI) */

#include <stdint.h>
#include "bt.h"
#include "bluetooth_ui.h" /* generated from src/ui/bluetooth.ui */
#include "cfw.h"

/* Row-label indices follow the "values" lists in bt.ui. */
enum power_state {
    POWER_OFF, POWER_ON, POWER_STARTING, POWER_MISSING, POWER_STOPPING,
    POWER_CHECKING, /* start-up: asking the module what state it is in */
};
/* Device page / Forget All labels; order matches the bluetooth.ui values
 * cfw_bt_devforget_states, cfw_bt_forgetall_states. */
enum dev_forget_label { FORGET_READY, FORGET_BUSY, FORGET_NOT_PAIRED };
enum forget_all_label { FORGET_ALL_READY, FORGET_ALL_BUSY, FORGET_ALL_OFF };
enum search_state { SEARCH_IDLE, SEARCH_ACTIVE, SEARCH_DONE, SEARCH_DISABLED };
enum source_choice { SOURCE_LINEIN = 0, SOURCE_I2S = 1, SOURCE_UNKNOWN = 2 };

#if defined(OSOS_FIRMWARE_13)
#define MODULE_NAME "iPod Video" /* AT+NAME default; see name_sequence */
#else
#define MODULE_NAME "iPod Classic" /* AT+NAME default; see name_sequence */
#endif
#define FACTORY_NAME "FSC-" /* the module's own name, FSC-BT1036-XXXX */

/* AT+PROFILE: A2DP-Src (bit 6) + AVRCP-TG (bit 8), nothing else. The factory
 * 339 adds SPP, HFP-AG and the GATT server, which advertises over BLE even
 * while streaming (FSC-BT1036-LE, service FFF0) and passes anything a phone
 * writes to our UART as +GATTDATA lines; so any other mask is rewritten. The
 * bench unit took 320 and refused 339 with ERR002. The ble profile
 * (CFW_BT_COMPANION) adds the GATT server (bit 1) while Bluetooth > Settings >
 * Enable BLE is on: 322 (device, 2026-11-03). */
#define WANTED_PROFILE_TEXT "320"
#ifdef CFW_BT_COMPANION
#define BLE_PROFILE_TEXT "322"
#endif

enum {
    DEVICE_SLOTS = 12, /* remembered devices: paired ones plus this search's */
    DEVICE_ROWS = 6,   /* rows per list (Devices, Search) in bluetooth.ui */
    MAC_HEX = 12,
    NAME_LEN = 24,
    MODULE_NAME_LEN = 31, /* AT+NAME: 1..31 ASCII bytes */
    LINE_LEN = 160,
    STATUS_LEN = 48,
    STR_TYPE = 0x53747220,  /* 'Str ' */
    SORC_TYPE = 0x534f5243, /* 'SORC' */
    TASK_PRIORITY = 0x20,
    TASK_STACK_BYTES = 0x2000,
    /* Times are milliseconds of clock_ms (the SoC's microsecond timer).
     * Scheduler ticks are not a fixed time, their length follows the CPU
     * clock: one 1.28 s scan counted ~1270 loop ticks, a 27-minute session
     * ~161,000 (device Log, 2026-11-03). The waits that were tick counts keep
     * what their comments meant at 10 ms a tick. */
    RESPONSE_MS = 2000,      /* OK/ERRnnn wait window (replies take tens of ms) */
    SETTLE_MS = 200,         /* short pause after a baud change or disk mode */
    REBOOT_MS = 3000,        /* module restart after AT+REBOOT or a profile change */
    AUTOCONN_LINK_MS = 10000, /* Connect to Last Device: per device, until linked */
    SCAN_UNITS = 4,          /* AT+SCAN=1,<units>: 1.28 s each, 5.12 s */
    SCAN_WINDOW_MS = 12000,  /* +SCAN=E normally ends the scan well before */
    /* After +SCAN=E the module pages again only after a while: AT+A2DPCONN
     * 0.3 s after it was answered OK and never paged, 1.0 and 1.8 s after it
     * linked (device Logs, 2026-11-03). Every connect keeps this distance. */
    SCAN_SETTLE_MS = 1500,
    PAGE_WAIT_MS = 10000,    /* a scan waits this long for a page in progress */
    /* The module's own reconnect (AT+AUTOCONN, after power-on) pages an
     * absent device for ever: ~4 s of +A2DPSTAT=2, 5 s idle, again (device
     * Log, 2026-11-03, 100 s until the device was forgotten). Stopped
     * (AT+A2DPDISC) this long after it began, or when Search opens. */
    MODULE_PAGE_LIMIT_MS = 60000,
    SPKVOL_ASK_MS = 3000,    /* no +SPKVOL this long into a link: AT+SPKVOL (read) */
    ABSVOL_RETRY_MS = 2000,  /* AT+ABSVOL refused (no AVRCP yet): try again after */
    SEARCH_PAUSE_MS = 10000, /* Search open: the next scan this long after the last */
    SEARCH_OPEN_MAX_MS = 600000, /* no repeats this long after Search opened (Menu unseen) */
    /* AT+A2DPCONN, or its last sign of progress (+A2DPSTAT=2, +PAIRREQ,
     * +PAIRED), until the link is up; a new device went through all three
     * (device Log, 2026-11-03). */
    CONNECT_MS = 15000,
    CONNECT_STANDBY_MS = 5000, /* +A2DPSTAT=1 during a connect, then nothing: it failed */
    SWITCH_DROP_MS = 5000,     /* AT+A2DPDISC before paging another device: the old link goes */
    PROBE_RETRIES = 5,
    AUTOCONN_SETTLE_MS = 2000, /* let the radio settle after AT+BTEN=1 before paging */
    SYNC_PROBE_RETRIES = 2, /* start-up check: no module attached is the common case */
    /* Re-sync if the first probe missed the module (it may still be booting on
     * dock rail power-up, especially right after an iPod reboot). We stay Off
     * until the module answers; the module's own AUTOCONN pages the headphones
     * meanwhile, so once we see it the "Module was on" path picks up the link
     * and sends AUDROUTE=1. Gives up after RESYNC_MAX_TRIES tries so a device
     * with no module parks quietly instead of busy-polling forever. */
    RESYNC_INTERVAL_MS = 30000,
    /* While On without a known link (or a link with no device), re-ask
     * AT+A2DPINFO this often: a starved worker (e.g. through OSOS disk mode)
     * can overrun the polled RX FIFO and drop the +A2DPSTAT/+A2DPDEV lines,
     * leaving the menu at "On" while the headphones are connected. */
    LINK_POLL_MS = 50000,
    RESYNC_MAX_TRIES = 5,
    /* AT+AUTOCONN takes AT+PROFILE bits. On = A2DP source + AVRCP target.
     * Off: 0 was ERR002 on the bench unit, so 1 (SPP only, which headphones
     * don't offer) is the fallback; either way bit 6 clear reads as Off. */
    AUTOCONN_A2DP = 64,
    WANTED_PROFILE = 320,
#ifdef CFW_BT_COMPANION
    BLE_PROFILE = 322, /* BLE_PROFILE_TEXT */
#endif
    I2SCFG_LINEIN = 0,      /* analog codec / line-in */
    I2SCFG_I2S = 7,         /* I2S enabled, slave, 44.1 kHz, I2S format, 16-bit */
    A2DP_STANDBY = 1,
    A2DP_CONNECTING = 2,
    A2DP_CONNECTED = 3,
    A2DP_STREAMING = 5,     /* module actively pulling I2S samples */
};

enum request_bit {
    REQ_POWER_ON   = 1u << 0,
    REQ_POWER_OFF  = 1u << 1,
    REQ_SEARCH     = 1u << 2,
    REQ_CONNECT    = 1u << 3,
    REQ_DISCONNECT = 1u << 4,
    REQ_SOURCE     = 1u << 5,
    REQ_FORGET     = 1u << 6,
    REQ_FORGET_ALL = 1u << 7,
    REQ_SYNC       = 1u << 8,
    REQ_AUTOCONN   = 1u << 9,  /* Auto-Connect toggled: write AT+AUTOCONN, connect if now on */
    REQ_NAME       = 1u << 10, /* Name toggled (or the iPod renamed): write bt.wanted_name */
#ifdef CFW_BT_COMPANION
    REQ_BLE        = 1u << 11, /* Enable BLE toggled: write the profile, module restarts */
#endif
};

/* What the start-up / wake check does with a module that answers. */
enum sync_intent {
    SYNC_FOLLOW, /* boot: adopt whatever the module is doing */
    SYNC_ON,     /* wake: Bluetooth was on before the iPod slept */
    SYNC_OFF,    /* wake: it was off; keep the radio off */
};

struct device_slot {
    uint8_t present;
    uint8_t paired;  /* listed by AT+PLIST, or connected this session */
    uint8_t found;   /* listed on Search: this search reported it unpaired */
    char mac[MAC_HEX + 1];
    char name[NAME_LEN + 1];
};

/* The worker task only writes plain state here. Every native UI call (resource bank,
 * menu items) happens in render() on the UI thread, from cfw_bt_action. */
struct bt_state {
    uint8_t initialized;
    uint8_t task_started;
    volatile uint8_t power_state;
    volatile uint8_t search_state;
    volatile uint8_t source;
    volatile uint8_t a2dp;     /* last +A2DPSTAT value; 0 = unknown */
    volatile uint8_t routed;   /* AT+AUDROUTE=1 sent for this connection */
    volatile uint8_t route_needed;
    volatile uint8_t info_needed; /* link up but not one we started: ask AT+A2DPINFO */
    volatile uint8_t info_asked;  /* once per link, so a reply without +A2DPDEV can't loop */
    volatile uint8_t pending_pair_accept;
    volatile uint8_t pair_accept;     /* 1: the request is from the device we connect to */
    volatile uint8_t source_change;   /* Input toggled: write it to the module */
#ifdef CFW_BT_COMPANION
    volatile uint8_t ble;             /* Enable BLE: the module's profile is BLE_PROFILE */
    volatile uint8_t ble_change;      /* Enable BLE toggled: write it to the module */
#endif
    volatile uint8_t autoconn;        /* module's AT+AUTOCONN has the A2DP bit */
    /* Settings kept on the iPod (prefs_*, bt.c): Power's last choice, and the
     * stored byte as last read or written (0 = nothing stored yet). Input,
     * BLE and Connect to Last Device are bt.source / bt.ble / bt.autoconn. */
    volatile uint8_t want_on;
    volatile uint8_t prefs;
    volatile uint8_t settings_known;  /* the module's Input, profile and AUTOCONN were read */
    volatile uint8_t autoconn_needed; /* task: reconnect to a paired device once ready */
    volatile uint8_t user_drop;       /* our AT+A2DPDISC: the drop pauses, no resume */
    volatile uint8_t avrcp;           /* last +AVRCPSTAT, 0 = unknown since the link */
    volatile int8_t rssi;             /* last AT+RSSI of the linked device */
    volatile uint8_t rssi_known;      /* rssi is from this link */
    volatile uint8_t signal_bars;     /* 0..5 from rssi: the Devices row */
    /* UI task: the Devices list is on screen (bt.c reads the signal only then):
     * set by its open, row rests and returns to it, cleared by Menu out of it
     * (CFW_BT_DevicesBack), Search and the Device page; devices_seen_ms is the
     * last of those, for a way out we don't see (DEVICES_OPEN_MAX_MS). */
    volatile uint8_t devices_open;
    volatile uint32_t devices_seen_ms;
    /* Settings rests on the Bluetooth row (CFW_BT_Hover): its preview shows
     * the right panel, which then shows the signal. Over on any other of our
     * actions, or when a poll's repaint is no longer followed by a read of
     * the panel's text (panel_shown). */
    volatile uint8_t panel_hover;
    volatile uint8_t panel_checked;   /* a poll went ahead since the hover */
    volatile uint32_t panel_reads;    /* CFW_PANEL_READS_ADDR[1] at that poll */
    volatile uint32_t rssi_polls;     /* every AT+RSSI: each one repaints the panel */
    uint32_t module_page_ms;          /* the module's own paging began, 0 = none */
    volatile uint8_t module_page_stopped; /* AT+A2DPDISC sent for it this power-on */
    char pair_mac[MAC_HEX + 1];
    uint8_t device_count;
    char link_mac[MAC_HEX + 1]; /* device of the A2DP link we started; "" = none */
    /* Device page: the device a hold on its Devices row opened it for, kept
     * by MAC (slots move when a scan or a forget compacts the list) plus its
     * name, so the page still reads right after the device is forgotten.
     * "" when the hold was on no device. */
    char selected_mac[MAC_HEX + 1];
    char selected_name[NAME_LEN + 1];
    /* The connect the user asked for (a Search row, the Device page), by MAC:
     * its row reads "Connecting..." from the tap on. The UI task sets it
     * (bt_menu.c queue_connect); the task sends it, then clears it when the
     * link comes up, AT+A2DPCONN is refused, it stays in standby for
     * CONNECT_STANDBY_MS or isn't up after CONNECT_MS.
     * A failed one leaves its MAC in failed_mac ("Couldn't Connect") until
     * the next connect or search. "" = none. */
    char connect_mac[MAC_HEX + 1];
    volatile uint8_t connect_sent; /* AT+A2DPCONN went out: other taps wait */
    uint32_t connect_ms;           /* clock_ms when it went out, or of its last progress */
    volatile uint8_t connect_standby; /* +A2DPSTAT=1 since, at connect_standby_ms */
    uint32_t connect_standby_ms;
    char failed_mac[MAC_HEX + 1];
    /* The Search page is open (CFW_BT_Search_Open until its Menu, or
     * Devices / Bluetooth opening): the task scans again SEARCH_PAUSE_MS
     * after each scan (search_repeat_check). */
    volatile uint8_t search_open;
    volatile uint32_t search_open_ms;
    uint32_t search_done_ms;
    char forget_mac[MAC_HEX + 1];
    volatile uint8_t forget_state;     /* enum dev_forget_label: READY or BUSY */
    volatile uint8_t forget_all_busy;
    /* Name: the module's AT+NAME as last read or written (task), the iPod's
     * name (UI task: it alone may read the media database) and the name the
     * UI asked the task to write. ASCII, AT+NAME's limit. */
    char module_name[MODULE_NAME_LEN + 1];
    char ipod_name[MODULE_NAME_LEN + 1];
    char wanted_name[MODULE_NAME_LEN + 1];
    char name_followed[MODULE_NAME_LEN + 1]; /* UI: last iPod name a rename was queued for */
    uint32_t requests;
    struct device_slot devices[DEVICE_SLOTS];
    char line[LINE_LEN];
    unsigned line_len;
    char status[STATUS_LEN];
};
extern struct bt_state bt;

/* Debug readout for the CFW Info page (cfw_bt_debug_dump). Task writes,
 * render task reads; torn reads are fine for an eyeballed status page. */
struct bt_debug {
    const char *volatile step; /* what the task is doing or waiting for */
    volatile uint8_t attempt;  /* probe attempt within the step, 1-based */
    volatile uint8_t answered; /* 1: the module answered "AT" (115200) */
    volatile uint32_t heartbeat; /* ticks slept; stops moving if the task hangs */
    volatile uint8_t idle_ticks; /* the main loop's current sleep (idle()) */
    volatile uint16_t ok, timeouts, write_fails, lines;
    /* Last seen values of the AT queries sync_sequence / configure_module run,
     * so Debug shows what the module actually reported, not just that it did. */
    volatile int16_t last_devstat, last_profile, last_i2scfg, last_autoconn;
    char last[CFW_BT_DEBUG_COLS]; /* last complete RX line, truncated */
};
extern struct bt_debug dbg;

/* iPod volume -> headphones. The I2S PCM is pre-volume, so without this
 * the headphones get full scale. AT+ABSVOL=<0..127> sets the AVRCP absolute
 * volume; it is not in the Feasycom docs and was found on the device by
 * trying candidates.
 * A link starts from the headset's level, not the iPod's: the iPod's level
 * from before the link (wired headphones) is kept in RAM and set again when
 * the link ends (volume_link_check). Nothing is stored on the iPod. */
enum { ABSVOL_MAX = 127 };
/* +SPKVOL: the headset's level in AT+SPKVOL's A2DP range. */
enum { SPKVOL_MAX = 15 };

struct bt_volume {
    volatile uint8_t resend;      /* AVRCP came up after a refusal: send again */
    volatile uint8_t linked;      /* a link is up, as volume_link_check last saw it */
    volatile uint8_t adopt;       /* new link: the headset keeps its own level */
    volatile uint8_t reported;    /* +SPKVOL seen on this link */
    volatile uint8_t asked;       /* AT+SPKVOL (read) sent on this link */
    volatile int32_t wired;       /* iPod level before the link, -1 none (RAM only) */
    volatile uint32_t link_ms;    /* clock_ms of the link, or of AVRCP coming up */
    volatile uint16_t level, max; /* iPod volume last seen */
    volatile int16_t sent;        /* last value sent, -1 none */
    volatile int8_t headset;      /* last +SPKVOL A2DP level (0..SPKVOL_MAX), -1 none */
    volatile int32_t pending;     /* level posted to the UI task, -1 none */
    volatile uint32_t pending_ms; /* clock_ms when it was posted */
    volatile uint8_t absvol_sent; /* an AT+ABSVOL went out since boot */
    volatile uint32_t absvol_ms; /* clock_ms when AT+ABSVOL last went out */
    volatile uint8_t refused;     /* last AT+ABSVOL got ERR: resend (ABSVOL_RETRY_MS) */
};
extern struct bt_volume vol;

/* bt_power.c: sleep and dock holds. */
struct bt_holds {
    int8_t seen;          /* mode byte at the last check */
    uint8_t held;         /* HOLD_* bits */
    uint8_t intent;       /* enum sync_intent for the release check */
    volatile uint16_t sleeps;
};
extern struct bt_holds pm;

enum response { RESP_OK, RESP_ERROR, RESP_TIMEOUT };

/* Signal bars on the linked device's Devices row (and the Settings preview):
 * the worker reads AT+RSSI every couple of seconds while Devices shows. Not
 * on the iPod Video, where those reads and the repaints they bring slowed
 * the UI (device, 2026-11-06) and its font has no bar glyphs. */
#if !defined(OSOS_FIRMWARE_13)
#define CFW_BT_SIGNAL 1
#endif

/* --- tiny freestanding string helpers ------------------------------------ */

static inline unsigned str_len(const char *s)
{
    const char *p = s;
    while (*p)
        p++;
    return (unsigned)(p - s);
}

static inline int str_prefix(const char *s, const char *prefix)
{
    while (*prefix) {
        if (*s++ != *prefix++)
            return 0;
    }
    return 1;
}

static inline int str_equal(const char *a, const char *b)
{
    while (*a && *a == *b) {
        a++;
        b++;
    }
    return *a == *b;
}

static inline unsigned str_append(char *dst, unsigned used, unsigned cap, const char *text)
{
    while (used + 1 < cap && *text)
        dst[used++] = *text++;
    if (cap)
        dst[used < cap ? used : cap - 1] = 0;
    return used;
}

/* The log (Bluetooth > Log): debug builds have it; a plugin always has its
 * producers, which write through a hook that is 0 until the debug sidecar is
 * loaded (bt_debug.c), so the plugin is one build with and without it. */
#if defined(CFW_DEBUG_UI) || defined(CFW_PLUGIN)
#define CFW_BT_LOGGING 1
#endif
#ifdef CFW_BT_LOGGING
#define LOG_NONE 0xffffffffu
void log_line(const char *prefix, const char *text);
void log_event(const char *text, uint32_t a, uint32_t b); /* "# text a b" */
#else
#define log_line(prefix, text) ((void)0)
#define log_event(text, a, b) ((void)0)
#endif

/* bt.c */
uint32_t clock_ms(void);
void step(const char *name, unsigned attempt);
void tick(void);
void request_set(uint32_t bits);
int at_send(const char *suffix);
void set_status(const char *text);
void set_power(enum power_state state);
void set_search(enum search_state state);
void line_reset(void);
int line_pump(void);
unsigned copy_field(char *dst, unsigned cap, const char **p, char stop);
char field_separator(const char *line);
int skip_fields(const char **p, char sep, unsigned count);
void copy_tail(char *dst, unsigned cap, const char *p, char sep, int to_last);
void handle_unsolicited(const char *line);
enum response wait_response(uint32_t ticks);
void drain_for(uint32_t ticks);
void name_sequence(void);
void info_sequence(void);
void plist_sequence(void);
void set_ready_status(void);
void sync_sequence(enum sync_intent intent);
void power_off_sequence(void);
void prefs_load(void);
int prefs_valid(void);
extern volatile uint16_t remote_presses;
extern volatile uint8_t keys_muted;

/* bt_menu.c */
uint32_t hash_bytes(uint32_t hash, const void *data, unsigned size);
void refresh_check(void);
void set_resource_string(uint32_t resource, const char *text);
int panel_shown(void);
uint32_t label_string(uint32_t source);
void render(void);
int post_volume(uint32_t level);
int post_key(uint32_t key); /* bt_menu.c: audio_key on the UI task; 1 when queued */
void audio_key(uint32_t key);
#ifdef CFW_BT_COMPANION
/* Companion Now Playing (bt.c "M?"; firmware with OSOS_PLAYER_INSTANCE): the BT task asks with post_metadata(),
 * the UI task fills the strings (database reads) and sets `ready`. UTF-8,
 * no control characters, cut on a character boundary. */
enum { META_TEXT = 160 };
struct now_playing_meta {
    volatile uint8_t ready;
    char title[META_TEXT + 1], artist[META_TEXT + 1], album[META_TEXT + 1];
};
extern struct now_playing_meta np_meta;
int post_metadata(void);
int post_seek(uint32_t ms);
int post_play_mode(uint32_t repeat, uint32_t mode); /* repeat 0: shuffle */
#endif
int ensure_task(void);
extern volatile uint8_t refresh_paused;

/* bt_devices.c */
void device_label(char *dst, unsigned cap, const char *name, const char *mac);
int on_devices(const struct device_slot *device);
int on_search(const struct device_slot *device);
int list_slot(int (*listed)(const struct device_slot *), unsigned n);
unsigned found_count(void);
int find_device(const char *mac);
void forget_devices(void);
void drop_slot(unsigned i);
void remove_device(const char *mac);
void open_devices(void);
void start_search(void);
void handle_scan(const char *rest);
void handle_a2dp_dev(const char *rest);
void handle_plist(const char *rest);
int mac_equal(const char *a, const char *b);

/* bt_power.c */
int8_t power_mode(void);
void hold(uint8_t reason);
void release(uint8_t reason);
void resync_check(void);
void hold_check(void);
void hold_at_start(void);
void dock_check_early(void);
int disk_mode_check(void);
int cfw_bt_docked(void);
int cfw_bt_headphones_held(void);
void cfw_bt_headphones_override(void);

#endif
