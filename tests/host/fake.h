/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Host-test harness for src/bt/bt*.c: fake OSOS, UART, UI rows and a
 * scripted FSC-BT1036. The test body runs as the UI task; the BT worker
 * runs on its own thread in lock-step, one kernel tick per fake_run step. */
#ifndef CFW_TEST_FAKE_H
#define CFW_TEST_FAKE_H
#include <stdint.h>

#include "bindings.h"

enum { FAKE_MAX_DEVICES = 8 };

struct fake_device {
    char mac[13];
    char name[32];
    int reachable; /* answers A2DPCONN */
    int silent;    /* A2DPCONN: OK and +A2DPSTAT=2, then nothing */
    int standby_first; /* A2DPCONN: +A2DPSTAT=1 before the 2 */
    int pair_request;  /* A2DPCONN: +PAIRREQ after the 2 (SSP yes/no) */
    const char *cod; /* +SCAN Class of Device; 0 = "240404" (headphones) */
};

/* The scripted module. Defaults (fake_reset): present at 9600, radio off,
 * profile 320, I2SCFG 7, AUTOCONN 1 (Connect to Last Device off),
 * name "FSC-BT1036-1A2B". */
struct fake_module {
    int present;
    int baud;            /* enum cfw_bt_baud it answers at */
    int radio;
    int profile;
    int reject_339;      /* AT+PROFILE=339 -> ERR002 (the bench unit) */
    int reject_profile;  /* every AT+PROFILE= write -> ERR002 */
    int i2scfg;
    int autoconn;
    char name[32];
    int name_suffix_arg; /* accepts "AT+NAME=x,0"; else ERR002 */
    int name_refuse;     /* every AT+NAME= -> ERR002 */
    int a2dp;            /* +A2DPSTAT */
    int ct_on_drop;      /* also report +CTPAUSE when BTEN=0 drops a link */
    int rx_flood;        /* RX status stuck "data ready": every read returns 'x' */
    int pair_accepted;   /* well-formed AT+CFM=<MAC>,1 answers */
    int pair_refused;    /* well-formed AT+CFM=<MAC>,0 answers */
    char cod[8];         /* AT+COD; "5A020C" (phone) by default */
    int cod_writes;
    int scan_never_ends; /* no +SCAN=E: the worker waits out the scan window */
    int scanning;        /* a scan runs (scan_never_ends); AT+SCAN=0 ends it */
    int scan_stop_refused; /* AT+SCAN=0 -> ERR001, the scan goes on */
    int switch_direct;   /* A2DPCONN while linked: straight to +A2DPSTAT=3, no 2 */
    int pair;            /* AT+PAIR mode: 3 (discoverable) by default */
    int pair_unreadable; /* AT+PAIR (read) -> ERR001 */
    int disc_ignored;    /* A2DPDISC: OK, and the link stays */
    int rssi_reported;   /* AT+RSSI=<MAC>: OK, then +RSSI=<MAC>,<rssi>; else ERR001 */
    int rssi;
    int absvol;          /* last AT+ABSVOL= value */
    int absvol_echo;     /* answer AT+ABSVOL with +SPKVOL first */
    int absvol_refuse;   /* answer this many AT+ABSVOL with ERR003 (AVRCP not up) */
    int spkvol_read;     /* AT+SPKVOL (read): +SPKVOL=<spkvol>,14 and OK; else ERR001 */
    int spkvol;
    char link_mac[13];
    struct fake_device paired[FAKE_MAX_DEVICES];
    int paired_count;
    struct fake_device nearby[FAKE_MAX_DEVICES]; /* what AT+SCAN reports */
    int nearby_count;
};
extern struct fake_module fake_module;

/* Per-test setup; the test also sets fake_module fields before acting. */
void fake_reset(void);

/* The iPod's name in the media database (UTF-16, `count` units); without a
 * call there is no database, as before the first import. */
void fake_set_ipod_name(const uint16_t *name, unsigned count);
/* The media browser exists (OSOS up); 0 = a boot not done yet / straight into disk mode. */
void fake_browser_ready(int ready);

/* Advance the BT worker `ticks` kernel ticks, delivering UI messages
 * (the 'CFWR' refresh) on this thread between ticks. */
void fake_run(unsigned ticks);
/* Run until `done()` is true or `max` ticks pass; returns ticks used, or -1. */
int fake_run_until(int (*done)(void), unsigned max);

/* Unsolicited module line, e.g. "+A2DPSTAT=1" (CRLF added). */
void fake_module_say(const char *line);

/* Observations. */
int fake_sent(const char *command);       /* times "AT..." was sent, exact */
int fake_sent_prefix(const char *prefix);
int fake_sent_before(const char *first, const char *second); /* first sending of each */
void fake_clear_sent(void);
int fake_uart_sleep_accesses(void); /* UART reads/writes while power mode is 1/2 */
extern int fake_uart_taken;          /* UCON reads iAP's value (F5 race) */
int fake_uart_taken_writes(void);    /* bytes the driver dropped for that */
int fake_uart_iap_handovers(void);   /* dock holds that handed UART0 to iAP */
int fake_uart_wakes(void);           /* cfw_bt_uart_wake calls (UI requests) */
/* The iPod's volume controller, absent unless attached (level 0..max). */
void fake_volume_attach(uint32_t level, uint32_t max);
void fake_volume_turn(uint32_t level);  /* the click wheel moves it */
uint32_t fake_volume_level(void);
int fake_volume_sets(void);             /* Volume_Set calls */
int fake_volume_notifies(void);         /* ... with notify set */
int fake_volume_sets_off_ui(void);      /* ... from a thread other than the UI task */
/* Deep sleep cuts the dock rail: the module powers off (link gone) and comes
 * back with the radio on, since AT+BTEN is not persistent. */
void fake_rail_cycle(void);
int fake_settings_notifies(uint32_t property); /* '****' notifies on the Settings model */
/* The right panel on screen (Settings preview): showing it reads its text
 * once, and while it shows, each notify of the property bt.c watches
 * (CFW_PANEL_READS_ADDR) reads it again, as the payload's hook counts. */
void fake_panel_show(int shown);
void fake_settings_model_detach(void);          /* as before any Settings property read */
/* Status-bar icon bt.c published (CFW_STATUSBAR_* icons), -1 before any;
 * 'Draw' notifies it sent the Power provider for the white bars' and the
 * dark bar's property; attach = after a bar draw. */
int fake_statusbar_icon(void);
int fake_statusbar_draws(void);
int fake_statusbar_dark_draws(void);
void fake_statusbar_attach(void);
int fake_keys(uint32_t key);              /* key-down events for `key` */
void fake_player_attach(int state);       /* OSOS player, state 0 stop 1 play 2 pause */
int fake_key_total(void);
int fake_uart_opens(void);
int fake_uart_open(void);
const char *fake_string(uint32_t id);     /* last Str written, "" if none */
const char *fake_status(void);            /* bt.c status text, no "Status: " */
int fake_power_state(void);               /* worker's power_state (cfw_bt_power_state) */
const char *fake_power_value(void);       /* Bluetooth row's blue value */
/* The right panel's text: the state, or the connected device's name (then the signal). */
const char *fake_panel_value(void);
int fake_row_visible(int slot);           /* device row 0..5 */
const char *fake_row_name(int slot);
int fake_refresh_posts(void);             /* 'CFWR' posts to the UI task */
int fake_row_hides(void);                 /* shown -> hidden transitions */
int fake_search_label(void);              /* Search status row: 0 Search Again, 1 Searching, 2 None Found, 3 Off */
int fake_devforget_label(void);           /* Device page Forget row: enum dev_forget_label */
extern int fake_controller;               /* the controller ui() passes */
int fake_controller_events(void);         /* osos_controller_post_event calls */
const char *fake_last_controller_event(void); /* "controller.<name>" */
const char *fake_device_title(void);      /* Device page title */
int fake_found_visible(int slot);         /* Search result row 0..5 */
const char *fake_found_name(int slot);
int fake_menu_visible(int which);         /* Bluetooth screen: 0 Devices, 1 Settings */
/* OSOS's Preferences record (version 0x3e, the rest 0, as after a first boot)
 * as the preferences hook hands it over; detach = no hook (1.1.2). */
uint8_t fake_prefs_byte(void);            /* the CFW settings byte */
void fake_prefs_set_byte(uint8_t value);  /* as a saved file loaded it */
int fake_prefs_dirty(void);
void fake_prefs_clear_dirty(void);        /* as OSOS's save does */
void fake_prefs_detach(void);

#endif
