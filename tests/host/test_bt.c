/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Behaviour tests for the Bluetooth worker (src/bt/bt*.c) on the host, against tests/host/fake.c.
 *
 *   test_bt --list      names, one per line
 *   test_bt NAME        run one test (fresh process: the worker keeps static state)
 *   test_bt             run every test, each in a forked child
 *
 * tests/test_bt_host.py builds this and runs each test as a unittest case. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

#include "bt.h"
#include "fake.h"
#include "bt_uart.h" /* enum cfw_bt_baud */
#include "bluetooth_ui.h" /* CFW_BT_Power_Value */
#include "extra.h"        /* CFW_STATUSBAR_* icons */

enum {
    KEY_PLAYPAUSE = 0x17,
    KEY_NEXT = 0x1a,
    KEY_PREV = 0x1b,
    KEY_PAUSE = 0x25,
    LONG = 60000, /* ticks: covers TICK_REBOOT waits and a scan window */
};

static int failures;

#define CHECK(expr)                                                              \
    do {                                                                         \
        if (!(expr)) {                                                           \
            fprintf(stderr, "%s:%d: CHECK(%s) failed\n", __FILE__, __LINE__, #expr); \
            failures++;                                                          \
        }                                                                        \
    } while (0)
#define CHECK_STR(actual, expected)                                              \
    do {                                                                         \
        const char *a_ = (actual), *e_ = (expected);                             \
        if (strcmp(a_, e_)) {                                                    \
            fprintf(stderr, "%s:%d: %s is \"%s\", expected \"%s\"\n", __FILE__,  \
                    __LINE__, #actual, a_, e_);                                  \
            failures++;                                                          \
        }                                                                        \
    } while (0)
/* Fatal: later checks would only repeat the cause. */
#define REQUIRE(expr)                                                            \
    do {                                                                         \
        if (!(expr)) {                                                           \
            fprintf(stderr, "%s:%d: REQUIRE(%s) failed; status \"%s\"\n",        \
                    __FILE__, __LINE__, #expr, fake_status());                   \
            exit(1);                                                             \
        }                                                                        \
    } while (0)

/* --- scenario helpers --------------------------------------------------- */

/* An action from a Bluetooth page: the forwarder passes its controller. */
static void ui(const char *action)
{
    cfw_bt_action_controller = &fake_controller;
    cfw_bt_action(action, 0);
    cfw_bt_action_controller = 0;
}

static int power_is_on(void) { return !strcmp(fake_power_value(), "On"); }
static int on_state = -1; /* the worker's power_state value for On, read once */
static int worker_on(void) { return fake_power_state() == on_state; }
static int worker_idle_missing(void) { return !strcmp(fake_power_value(), "Not Found"); }
static int power_is_off(void) { return !strcmp(fake_power_value(), "Off"); }
/* The link as the UI shows it: the panel names the device (or says Connected); the row
 * stays On, which is shorter. */
static int linked(void) { return fake_module.a2dp >= 3 && strcmp(fake_panel_value(), "On"); }
static int streaming(void) { return fake_module.a2dp == 5; }
static int scan_done(void)
{
    return !strcmp(fake_status(), "Scan complete") || !strcmp(fake_status(), "No devices found");
}

static void add_device(struct fake_device *list, int *count, const char *mac, const char *name)
{
    struct fake_device *d = &list[(*count)++];
    snprintf(d->mac, sizeof(d->mac), "%s", mac);
    snprintf(d->name, sizeof(d->name), "%s", name);
    d->reachable = 1;
}

static void paired(const char *mac, const char *name)
{
    add_device(fake_module.paired, &fake_module.paired_count, mac, name);
}

static void nearby(const char *mac, const char *name)
{
    add_device(fake_module.nearby, &fake_module.nearby_count, mac, name);
}

static int spkvol_asked(void) { return fake_sent("AT+SPKVOL") > 0; }

static void power_on(void)
{
    ui("CFW_BT_Open");
    ui("CFW_BT_Power_Toggle");
    REQUIRE(fake_run_until(power_is_on, LONG) >= 0);
    on_state = fake_power_state();
}

/* Power on, connect to the first paired device, let it stream. */
static void connect_first(void)
{
    power_on();
    ui("CFW_BT_Devices_Open");
    ui("CFW_BT_Device1"); /* a Devices row connects */
    REQUIRE(fake_run_until(streaming, LONG) >= 0);
    fake_run(20); /* refresh reaches the UI */
}

/* --- power-on and module configuration (F6, F7) ------------------------- */

static void test_power_on_reaches_on(void)
{
    int wakes = fake_uart_wakes();
    power_on();
    CHECK(fake_uart_wakes() > wakes); /* the Power tap ended the worker's wait */
    CHECK(fake_module.radio);
    CHECK(fake_sent("AT+BTEN=1") == 1);
    CHECK(fake_sent_prefix("AT+SSP") == 0); /* needs a restart we never do */
    CHECK(fake_sent_prefix("AT+PROFILE=") == 0); /* module already on 320 */
    CHECK(fake_sent("AT+REBOOT") == 0);
    CHECK_STR(fake_power_value(), "On");
}

static void test_missing_module_reports_missing(void)
{
    fake_module.present = 0;
    ui("CFW_BT_Power_Toggle");
    fake_run(LONG);
    CHECK_STR(fake_power_value(), "Not Found");
    CHECK(!fake_uart_open());
}

static void test_factory_profile_rewritten_to_320(void)
{
    /* Factory 339: A2DP-Src + AVRCP-TG plus SPP, HFP-AG and the GATT server
     * that advertises over BLE and bridges a phone to our UART. */
    fake_module.profile = 339;
    power_on();
    CHECK(fake_sent("AT+PROFILE=320") == 1);
    CHECK(fake_module.profile == 320);
    ui("CFW_BT_Power_Toggle");
    REQUIRE(fake_run_until(power_is_off, LONG) >= 0);
    fake_clear_sent();
    power_on();
    CHECK(fake_sent_prefix("AT+PROFILE=") == 0); /* once only */
}

static void test_profile_without_bits_writes_320(void)
{
    fake_module.profile = 33; /* SPP + A2DP sink */
    power_on();
    CHECK(fake_sent("AT+PROFILE=320") == 1);
    CHECK(fake_sent("AT+PROFILE=339") == 0);
    CHECK(fake_module.profile == 320);
}

static void test_profile_refused_does_not_wait_for_restart(void)
{
    fake_module.profile = 33;
    fake_module.reject_profile = 1;
    ui("CFW_BT_Power_Toggle");
    int used = fake_run_until(power_is_on, LONG);
    REQUIRE(used >= 0);
    CHECK(fake_sent("AT+PROFILE=320") == 1);
    CHECK(used < 1500); /* no TICK_REBOOT restart wait */
}

static void test_name_written_once_with_suffix_off(void)
{
    power_on();
    CHECK(fake_sent("AT+NAME=iPod Classic,0") == 1);
    CHECK_STR(fake_module.name, "iPod Classic");
    ui("CFW_BT_Power_Toggle");
    REQUIRE(fake_run_until(power_is_off, LONG) >= 0);
    fake_clear_sent();
    power_on();
    CHECK(fake_sent("AT+NAME") == 1);
    CHECK(fake_sent_prefix("AT+NAME=") == 0);
}

static void test_name_falls_back_without_suffix_arg(void)
{
    fake_module.name_suffix_arg = 0;
    power_on();
    CHECK(fake_sent("AT+NAME=iPod Classic,0") == 1);
    CHECK(fake_sent("AT+NAME=iPod Classic") == 1);
    CHECK_STR(fake_module.name, "iPod Classic");
}

static const uint16_t ipod_name_utf16[] = {
    'I', 'l', 'y', 'a', 0x2019, 's', ' ', 'i', 'P', 'o', 'd', 0x266b, ',', 'x', ' ',
};
#define IPOD_NAME "Ilya's iPod x"

static void set_ipod_name(void)
{
    fake_set_ipod_name(ipod_name_utf16, sizeof(ipod_name_utf16) / 2);
}

static int name_is_ipod(void) { return !strcmp(fake_module.name, IPOD_NAME); }
static int name_is_classic(void) { return !strcmp(fake_module.name, "iPod Classic"); }

static void test_name_toggle_switches_to_ipod_name_and_back(void)
{
    set_ipod_name();
    power_on();
    CHECK_STR(fake_string(CFW_BT_Name_Value), "iPod Classic");
    ui("CFW_BT_Name_Toggle");
    REQUIRE(fake_run_until(name_is_ipod, LONG) >= 0);
    CHECK(fake_sent("AT+NAME=" IPOD_NAME ",0") == 1);
    fake_run(20); /* refresh reaches the UI */
    CHECK_STR(fake_string(CFW_BT_Name_Value), IPOD_NAME);
    ui("CFW_BT_Name_Toggle");
    REQUIRE(fake_run_until(name_is_classic, LONG) >= 0);
    fake_run(20);
    CHECK_STR(fake_string(CFW_BT_Name_Value), "iPod Classic");
}

static void test_name_toggle_without_database_does_nothing(void)
{
    power_on();
    fake_clear_sent();
    ui("CFW_BT_Name_Toggle");
    fake_run(2000);
    CHECK(fake_sent_prefix("AT+NAME=") == 0);
    CHECK_STR(fake_module.name, "iPod Classic");
}

static void test_name_toggle_needs_bluetooth_on(void)
{
    set_ipod_name();
    ui("CFW_BT_Open");
    ui("CFW_BT_Name_Toggle");
    fake_run(2000);
    CHECK(fake_sent_prefix("AT+NAME") == 0);
}

static void test_renamed_ipod_followed_at_power_on(void)
{
    snprintf(fake_module.name, sizeof(fake_module.name), "Old iPod");
    set_ipod_name();
    power_on();
    CHECK(fake_sent("AT+NAME=" IPOD_NAME ",0") == 1);
    CHECK_STR(fake_module.name, IPOD_NAME);
}

static void test_renamed_ipod_followed_on_menu_open(void)
{
    snprintf(fake_module.name, sizeof(fake_module.name), "Old iPod");
    power_on(); /* no database yet: the name stays */
    CHECK(fake_sent_prefix("AT+NAME=") == 0);
    set_ipod_name();
    ui("CFW_BT_Open");
    REQUIRE(fake_run_until(name_is_ipod, LONG) >= 0);
}

static void test_classic_name_not_replaced_by_ipod_name(void)
{
    snprintf(fake_module.name, sizeof(fake_module.name), "iPod Classic");
    set_ipod_name();
    power_on();
    ui("CFW_BT_Open");
    fake_run(2000);
    CHECK(fake_sent_prefix("AT+NAME=") == 0);
}

static void test_not_discoverable(void)
{
    power_on();
    CHECK(fake_sent("AT+PAIR") == 1); /* read first */
    CHECK(fake_sent("AT+PAIR=0") == 1);
    CHECK(fake_module.pair == 0);
}

static void test_pair_already_off_not_rewritten(void)
{
    fake_module.pair = 0;
    power_on();
    CHECK(fake_sent("AT+PAIR") == 1);
    CHECK(fake_sent_prefix("AT+PAIR=") == 0);
}

static void test_pair_unreadable_is_written(void)
{
    fake_module.pair_unreadable = 1;
    power_on();
    CHECK(fake_sent("AT+PAIR=0") == 1);
    CHECK(fake_module.pair == 0);
}

/* --- settings kept on the iPod (Preferences record) ---------------------- */

enum { P_MAGIC = 0xa0, P_ON = 1, P_I2S = 2, P_BLE = 4, P_AUTOCONN = 8 };

static void test_settings_stored_after_first_power_on(void)
{
    fake_module.autoconn = 320;
    power_on();
    CHECK(fake_prefs_byte() == (P_MAGIC | P_ON | P_I2S | P_AUTOCONN));
    CHECK(fake_prefs_dirty());
}

static void test_nothing_stored_without_record(void)
{
    fake_prefs_detach();
    power_on();
    CHECK(fake_prefs_byte() == 0);
    CHECK(!fake_prefs_dirty());
}

static void test_missing_module_stores_nothing_new(void)
{
    fake_module.present = 0;
    ui("CFW_BT_Open");
    ui("CFW_BT_Power_Toggle");
    REQUIRE(fake_run_until(worker_idle_missing, LONG) >= 0);
    CHECK(fake_prefs_byte() == 0); /* the module's settings were never read */
}

static int line_out_and_on(void) { return fake_module.i2scfg == 0 && worker_on(); }

static void test_toggles_and_power_are_stored(void)
{
    power_on();
    CHECK(fake_prefs_byte() == (P_MAGIC | P_ON | P_I2S));
    fake_prefs_clear_dirty();
    ui("CFW_BT_Input_Toggle");
    REQUIRE(fake_run_until(line_out_and_on, LONG) >= 0);
    CHECK(fake_module.i2scfg == 0);
    CHECK(fake_prefs_byte() == (P_MAGIC | P_ON));
    CHECK(fake_prefs_dirty());
    ui("CFW_BT_AutoConn_Toggle");
    fake_run(500);
    CHECK(fake_module.autoconn == 320);
    CHECK(fake_prefs_byte() == (P_MAGIC | P_ON | P_AUTOCONN));
    ui("CFW_BT_Power_Toggle");
    REQUIRE(fake_run_until(power_is_off, LONG) >= 0);
    CHECK(fake_prefs_byte() == (P_MAGIC | P_AUTOCONN));
}

static void test_unchanged_settings_leave_record_clean(void)
{
    power_on();
    fake_prefs_clear_dirty();
    ui("CFW_BT_Power_Toggle");
    REQUIRE(fake_run_until(power_is_off, LONG) >= 0);
    fake_prefs_clear_dirty();
    ui("CFW_BT_Power_Toggle");
    REQUIRE(fake_run_until(power_is_on, LONG) >= 0);
    CHECK(fake_prefs_dirty()); /* On again */
    fake_prefs_clear_dirty();
    fake_power_mode = 1; /* sleep and wake: nothing the user changed */
    fake_run(100);
    fake_rail_cycle();
    fake_power_mode = 4;
    REQUIRE(fake_run_until(power_is_on, LONG) >= 0);
    CHECK(!fake_prefs_dirty());
}

static void test_stored_off_keeps_bluetooth_off_at_boot(void)
{
    /* Without the stored byte, AUTOCONN 320 would bring Bluetooth up
     * (cold_boot_autoconn_on_brings_up_bt). */
    fake_prefs_set_byte(P_MAGIC | P_I2S | P_AUTOCONN);
    fake_module.autoconn = 320;
    cfw_bt_start();
    fake_run(LONG);
    CHECK_STR(fake_power_value(), "Off");
    CHECK(fake_sent("AT+BTEN=1") == 0);
    CHECK(fake_sent_prefix("AT+I2SCFG") == 0); /* stored values shown as they are */
}

static void test_stored_off_turns_running_module_off(void)
{
    fake_prefs_set_byte(P_MAGIC | P_I2S);
    fake_module.radio = 1; /* the iPod restarted, the module kept running */
    cfw_bt_start();
    fake_run(LONG);
    CHECK_STR(fake_power_value(), "Off");
    CHECK(!fake_module.radio);
}

static void test_stored_on_brings_bluetooth_up_at_boot(void)
{
    fake_prefs_set_byte(P_MAGIC | P_ON | P_I2S); /* Connect to Last Device off */
    fake_module.autoconn = 1;
    cfw_bt_start();
    REQUIRE(fake_run_until(power_is_on, LONG) >= 0);
    CHECK(fake_module.radio);
}

static void test_stored_settings_written_to_module(void)
{
    fake_prefs_set_byte(P_MAGIC | P_ON | P_AUTOCONN); /* Line Out, Connect on */
    cfw_bt_start();
    REQUIRE(fake_run_until(power_is_on, LONG) >= 0);
    fake_run(100);
    CHECK(fake_module.i2scfg == 0);
    CHECK(fake_module.autoconn == 320);
    CHECK(fake_prefs_byte() == (P_MAGIC | P_ON | P_AUTOCONN));
}

static void test_matching_module_not_written(void)
{
    fake_prefs_set_byte(P_MAGIC | P_ON | P_I2S);
    fake_module.pair = 0;
    cfw_bt_start();
    REQUIRE(fake_run_until(power_is_on, LONG) >= 0);
    fake_run(100);
    CHECK(fake_sent_prefix("AT+PROFILE=") == 0);
    CHECK(fake_sent_prefix("AT+I2SCFG=") == 0);
    CHECK(fake_sent_prefix("AT+AUTOCONN=") == 0);
    CHECK(fake_sent_prefix("AT+PAIR=") == 0);
    CHECK(!fake_prefs_dirty());
}

static void test_stored_on_survives_missing_module_at_boot(void)
{
    /* The module answers only after the first check: the re-check still
     * follows the stored On. */
    fake_prefs_set_byte(P_MAGIC | P_ON | P_I2S);
    fake_module.present = 0;
    cfw_bt_start();
    REQUIRE(fake_run_until(power_is_off, LONG) >= 0);
    fake_module.present = 1;
    REQUIRE(fake_run_until(power_is_on, 4 * LONG) >= 0);
}

static void test_power_off_just_before_sleep_is_kept(void)
{
    power_on();
    ui("CFW_BT_Power_Toggle"); /* Off, still queued when the iPod sleeps */
    fake_power_mode = 1;
    fake_run(100);
    fake_rail_cycle(); /* the module comes back with its radio on */
    fake_power_mode = 4;
    fake_run(LONG);
    CHECK_STR(fake_power_value(), "Off");
    CHECK(!fake_module.radio);
    CHECK(fake_prefs_byte() == (P_MAGIC | P_I2S));
}

/* --- link, routing, playback keys (F4) ----------------------------------- */

static void test_connect_streams_and_names_row(void)
{
    paired("112233445566", "Headphones");
    connect_first();
    CHECK(fake_sent("AT+A2DPCONN=112233445566") == 1);
    CHECK(fake_sent("AT+AUDROUTE=1") == 1);
    CHECK_STR(fake_power_value(), "On"); /* the row: On (Connected squeezes its title); the panel names the device */
    CHECK(!strncmp(fake_panel_value(), "Headphones", 10));
    CHECK(fake_key_total() == 0);
}

static void test_missed_link_line_heals(void)
{
    /* The module links on its own but its +A2DPSTAT/+A2DPDEV lines are lost
     * (worker starved through disk mode): no unsolicited line at all. */
    paired("112233445566", "Headphones");
    power_on();
    fake_module.a2dp = 3;
    snprintf(fake_module.link_mac, sizeof(fake_module.link_mac), "112233445566");
    REQUIRE(fake_run_until(linked, LONG) >= 0);
    fake_run(20);
    CHECK_STR(fake_power_value(), "On"); /* the row: On (Connected squeezes its title); the panel names the device */
    CHECK(!strncmp(fake_panel_value(), "Headphones", 10));
}

static void test_resume_on_reconnect_after_drop(void)
{
    fake_player_attach(1); /* playing */
    paired("112233445566", "Headphones");
    connect_first();
    fake_module_say("+A2DPSTAT=1");
    fake_run(50);
    REQUIRE(fake_keys(KEY_PAUSE) == 1);
    REQUIRE(fake_keys(0x24) == 0);
    /* Module auto-reconnects: expect audio.play fired. */
    fake_module_say("+A2DPSTAT=3");
    fake_run(50);
    CHECK(fake_keys(0x24) == 1);
    /* Second drop+reconnect also arms. */
    fake_module_say("+A2DPSTAT=1");
    fake_run(50);
    fake_module_say("+A2DPSTAT=3");
    fake_run(50);
    CHECK(fake_keys(0x24) == 2);
}

/* Resume only what a drop interrupted: paused before, the reconnect after a
 * module restart started playback (device, 2026-11-04, Enable BLE Off). */
static void test_drop_while_paused_does_not_resume(void)
{
    fake_player_attach(2); /* paused */
    paired("112233445566", "Headphones");
    connect_first();
    fake_module_say("+A2DPSTAT=1");
    fake_run(50);
    fake_module_say("+A2DPSTAT=3");
    fake_run(50);
    CHECK(fake_keys(0x24) == 0); /* no audio.play */
}

/* Just booted, nothing played: no player, nothing to resume (device,
 * 2026-11-12: connect, drop, connect started a random track). */
static void test_drop_with_no_player_does_not_resume(void)
{
    paired("112233445566", "Headphones");
    connect_first();
    fake_module_say("+A2DPSTAT=1");
    fake_run(50);
    fake_module_say("+A2DPSTAT=3");
    fake_run(50);
    CHECK(fake_keys(0x24) == 0); /* no audio.play */
}

/* Armed while playing, but stopped by the reconnect: audio.play would start
 * the library, so it isn't pressed. */
static void test_resume_skipped_when_stopped(void)
{
    fake_player_attach(1); /* playing */
    paired("112233445566", "Headphones");
    connect_first();
    fake_module_say("+A2DPSTAT=1");
    fake_run(50);
    fake_player_attach(0); /* stopped meanwhile */
    fake_module_say("+A2DPSTAT=3");
    fake_run(50);
    CHECK(fake_keys(0x24) == 0);
}

static void test_drop_while_playing_resumes(void)
{
    fake_player_attach(1); /* playing */
    paired("112233445566", "Headphones");
    connect_first();
    fake_module_say("+A2DPSTAT=1");
    fake_run(50);
    REQUIRE(fake_keys(KEY_PAUSE) == 1);
    fake_module_say("+A2DPSTAT=3");
    fake_run(50);
    CHECK(fake_keys(0x24) == 1);
}

static void test_no_resume_after_user_power_off(void)
{
    paired("112233445566", "Headphones");
    connect_first();
    ui("CFW_BT_Power_Toggle");
    REQUIRE(fake_run_until(power_is_off, LONG) >= 0);
    REQUIRE(fake_keys(KEY_PAUSE) == 1);
    power_on();
    fake_run(LONG / 10);
    /* The user-initiated off shouldn't arm resume. */
    CHECK(fake_keys(0x24) == 0);
}

static void test_link_drop_pauses_once(void)
{
    paired("112233445566", "Headphones");
    connect_first();
    fake_module.a2dp = 1;
    fake_module_say("+A2DPSTAT=1");
    fake_run(50);
    CHECK(fake_keys(KEY_PAUSE) == 1);
    fake_module_say("+A2DPSTAT=1");
    fake_run(50);
    CHECK(fake_keys(KEY_PAUSE) == 1);
}

static void test_drop_to_connecting_pauses(void)
{
    paired("112233445566", "Headphones");
    connect_first();
    fake_module_say("+A2DPSTAT=2");
    fake_run(50);
    CHECK(fake_keys(KEY_PAUSE) == 1);
}

static void test_headset_pause_state_is_not_a_drop(void)
{
    paired("112233445566", "Headphones");
    connect_first();
    fake_module_say("+A2DPSTAT=4");
    fake_run(50);
    fake_module_say("+A2DPSTAT=5");
    fake_run(50);
    CHECK(fake_key_total() == 0);
}

static void test_failed_connect_does_not_pause(void)
{
    paired("112233445566", "Headphones");
    fake_module.paired[0].reachable = 0;
    power_on();
    ui("CFW_BT_Devices_Open");
    ui("CFW_BT_Device1"); /* a Devices row connects */
    fake_run(3000);
    CHECK(fake_sent("AT+A2DPCONN=112233445566") == 1);
    CHECK(fake_key_total() == 0);
}

static void test_disconnect_pauses(void)
{
    paired("112233445566", "Headphones");
    connect_first();
    ui("CFW_BT_Device1"); /* the connected device's row disconnects */
    fake_run(500);
    CHECK(fake_sent("AT+A2DPDISC") == 1);
    CHECK(fake_keys(KEY_PAUSE) == 1);
}

static void test_power_off_while_linked_pauses_once(void)
{
    paired("112233445566", "Headphones");
    connect_first();
    ui("CFW_BT_Power_Toggle");
    REQUIRE(fake_run_until(power_is_off, LONG) >= 0);
    CHECK(fake_sent("AT+BTEN=0") == 1);
    CHECK(fake_keys(KEY_PAUSE) == 1);
    CHECK(!fake_uart_open());
}

static void test_headset_buttons(void)
{
    paired("112233445566", "Headphones");
    connect_first();
    fake_module_say("+CTPLAY");
    fake_module_say("+CTPAUSE");
    fake_module_say("+CTFWD");
    fake_module_say("+CTBACK");
    fake_module_say("+CTSTOP");
    fake_module_say("+CTPLAYX"); /* must end the line */
    fake_run(50);
    CHECK(fake_keys(KEY_PLAYPAUSE) == 2);
    CHECK(fake_keys(KEY_NEXT) == 1);
    CHECK(fake_keys(KEY_PREV) == 1);
    CHECK(fake_keys(KEY_PAUSE) == 1);
}

static void test_reconnect_to_paired_device(void)
{
    fake_module.autoconn = 320;
    paired("AABBCCDDEEFF", "Speaker");
    paired("112233445566", "Headphones");
    fake_module.paired[0].reachable = 0; /* first in AT+PLIST order is off */
    power_on();
    REQUIRE(fake_run_until(linked, LONG) >= 0);
    CHECK(fake_sent("AT+A2DPCONN=AABBCCDDEEFF") == 1);
    CHECK(fake_sent("AT+A2DPCONN=112233445566") == 1);
    CHECK(fake_key_total() == 0);
}

/* --- sleep and dock accessory holds (F3, F5) ------------------------------ */

static void test_sleep_and_wake_restores_on(void)
{
    paired("112233445566", "Headphones");
    connect_first();
    fake_power_mode = 1;
    fake_run(100);
    CHECK_STR(fake_status(), "Off (iPod asleep)");
    /* OSOS is powering down: no AT traffic (the rail cut turns the module
     * off), UART0 handed back, and no UART access at all from now on. */
    CHECK(fake_sent("AT+BTEN=0") == 0);
    CHECK(!fake_uart_open());
    CHECK(fake_uart_sleep_accesses() == 0);
    CHECK(fake_key_total() == 0);
    fake_rail_cycle();
    fake_power_mode = 4;
    REQUIRE(fake_run_until(power_is_on, LONG) >= 0);
    CHECK(fake_module.radio);
}

/* The right panel's state is a (0x8900, CFW_BT_Power_Value) source: it only
 * repaints when the Settings model is told the property changed. */
static void test_panel_state_repaints(void)
{
    int before = fake_settings_notifies(CFW_BT_Panel_Value);
    ui("CFW_BT_Power_Toggle");
    REQUIRE(fake_run_until(power_is_on, LONG) >= 0);
    CHECK(fake_settings_notifies(CFW_BT_Panel_Value) > before);
}

static void test_panel_notify_waits_for_model(void)
{
    fake_settings_model_detach();
    ui("CFW_BT_Power_Toggle");
    REQUIRE(fake_run_until(power_is_on, LONG) >= 0);
    CHECK(fake_settings_notifies(CFW_BT_Panel_Value) == 0);
}

/* --- signal (Devices rows, right panel) ---------------------------------- */

/* UTF-8 of the meter glyphs: U+2672 + bars (toolkit/glyphs.py). */
#define BARS_5 "\xe2\x99\xb7"
#define BARS_3 "\xe2\x99\xb5"

/* The connected row: one 5-bar glyph in place of "(Connected)" while a
 * reading has a bar; it follows the reading (every 2 s, 200 ticks). */
static void test_signal_glyph_replaces_connected(void)
{
    paired("112233445566", "Headphones");
    fake_module.rssi_reported = 1;
    fake_module.rssi = 0; /* in the module's good range */
    connect_first();
    fake_run(300);
    CHECK_STR(fake_row_name(0), "Headphones " BARS_5);
    fake_module.rssi = -12;
    fake_run(300);
    CHECK_STR(fake_row_name(0), "Headphones " BARS_3);
}

static void test_zero_bars_keeps_connected(void)
{
    paired("112233445566", "Headphones");
    fake_module.rssi_reported = 1;
    fake_module.rssi = -40;
    connect_first();
    fake_run(300);
    CHECK(fake_sent_prefix("AT+RSSI=") > 0);
    CHECK_STR(fake_row_name(0), "Headphones (Connected)");
}

static int speaker_linked(void)
{
    return fake_module.a2dp >= 3 && !strcmp(fake_module.link_mac, "665544332211");
}

/* Switching devices drops the old link first: paged while linked, the module
 * kept the old one and the new row read Connected (device, 2026-11-04).
 * What played pauses on the drop and plays again on the new link. */
static void test_switch_drops_old_link_first(void)
{
    fake_player_attach(1); /* playing */
    paired("112233445566", "Headphones");
    paired("665544332211", "Speaker");
    connect_first();
    ui("CFW_BT_Device2");
    REQUIRE(fake_run_until(speaker_linked, LONG) >= 0);
    fake_run(50);
    CHECK(fake_sent_before("AT+A2DPDISC", "AT+A2DPCONN=665544332211"));
    CHECK(fake_keys(KEY_PAUSE) == 1);
    CHECK(fake_keys(0x24) == 1); /* audio.play on the new link */
    CHECK_STR(fake_power_value(), "On"); /* the row: On (Connected squeezes its title); the panel names the device */
    CHECK(!strncmp(fake_panel_value(), "Speaker", 7));
}

/* A link that won't drop fails the switch instead of paging beside it. */
static void test_switch_fails_when_old_link_stays(void)
{
    paired("112233445566", "Headphones");
    paired("665544332211", "Speaker");
    connect_first();
    fake_module.disc_ignored = 1;
    ui("CFW_BT_Device2");
    fake_run(800); /* past SWITCH_DROP_MS (5 s) */
    CHECK(fake_sent("AT+A2DPDISC") == 1);
    CHECK(fake_sent("AT+A2DPCONN=665544332211") == 0);
    CHECK_STR(fake_row_name(1), "Speaker (Couldn't Connect)");
    CHECK_STR(fake_power_value(), "On"); /* the row: On (Connected squeezes its title); the panel names the device */
    CHECK(!strncmp(fake_panel_value(), "Headphones", 10));
}

/* Resting on Bluetooth in Settings (CFW_BT_Hover): the right panel shows the
 * signal beside the device, polled while the panel is up; polling stops once
 * a poll's repaint is no longer read (the cursor moved on). */
static void hover_with_signal(void)
{
    paired("112233445566", "Headphones");
    fake_module.rssi_reported = 1;
    connect_first();
    ui("CFW_BT_DevicesBack"); /* the Devices list polls on its own */
    fake_run(300);
    ui("CFW_BT_Hover");
    fake_panel_show(1);
    fake_run(300);
}

static void test_panel_signal_while_previewed(void)
{
    hover_with_signal();
    CHECK_STR(fake_string(CFW_BT_Panel_Value), "Headphones " BARS_5);
    int polls = fake_sent_prefix("AT+RSSI=");
    fake_run(400);
    CHECK(fake_sent_prefix("AT+RSSI=") > polls); /* still up: still polled */
    fake_panel_show(0);
    fake_run(600);
    polls = fake_sent_prefix("AT+RSSI=");
    fake_run(600);
    CHECK(fake_sent_prefix("AT+RSSI=") == polls);
    CHECK_STR(fake_string(CFW_BT_Panel_Value), "Headphones");
}

/* Any other of our actions ends it, the Bluetooth page (its own panel) too. */
static void test_panel_signal_ends_on_other_action(void)
{
    hover_with_signal();
    ui("CFW_BT_Open");
    fake_run(300);
    int polls = fake_sent_prefix("AT+RSSI=");
    fake_run(600);
    CHECK(fake_sent_prefix("AT+RSSI=") == polls);
    CHECK_STR(fake_string(CFW_BT_Panel_Value), "Headphones");
}

/* The status-bar icon (src/core/statusbar.c): none while Off, grey while On,
 * blue while connected, crossed when Missing; each change is a 'Draw'
 * notify on the Power provider for both bars' properties, as the Hold
 * padlock gets for its two. */
static void test_statusbar_follows_power_and_link(void)
{
    paired("112233445566", "Headphones");
    power_on();
    fake_run(20);
    CHECK(fake_statusbar_icon() == CFW_STATUSBAR_ON);
    int draws = fake_statusbar_draws();
    CHECK(draws > 0);
    ui("CFW_BT_Devices_Open");
    ui("CFW_BT_Device1"); /* a Devices row connects */
    REQUIRE(fake_run_until(streaming, LONG) >= 0);
    fake_run(20);
    CHECK(fake_statusbar_icon() == CFW_STATUSBAR_CONNECTED);
    CHECK(fake_statusbar_draws() == draws + 1);
    CHECK(fake_statusbar_dark_draws() == fake_statusbar_draws());
    ui("CFW_BT_Power_Toggle");
    REQUIRE(fake_run_until(power_is_off, LONG) >= 0);
    fake_run(20);
    CHECK(fake_statusbar_icon() == CFW_STATUSBAR_NONE);
    CHECK(fake_statusbar_draws() == draws + 2);
    CHECK(fake_statusbar_dark_draws() == fake_statusbar_draws());
}

static void test_statusbar_missing_is_crossed(void)
{
    fake_module.present = 0;
    ui("CFW_BT_Power_Toggle");
    fake_run(LONG);
    CHECK(fake_statusbar_icon() == CFW_STATUSBAR_MISSING);
    CHECK(fake_statusbar_draws() > 0);
}

/* Before the bar has asked for the icon the provider word is boot garbage:
 * publish the icon, but notify nobody. */
static void test_statusbar_waits_for_provider(void)
{
    fake_statusbar_slot[1] = 0x12345678u;
    fake_statusbar_slot[2] = 0;
    power_on();
    fake_run(20);
    CHECK(fake_statusbar_icon() == CFW_STATUSBAR_ON);
    CHECK(fake_statusbar_draws() == 0);
    CHECK(fake_statusbar_dark_draws() == 0);
}

static void test_light_sleep_keeps_link(void)
{
    paired("112233445566", "Headphones");
    connect_first();
    int sent = fake_sent_prefix("AT");
    fake_power_mode = 3; /* hold Play: light sleep */
    fake_run(1000);
    /* Nothing sent: any module traffic after this wakes the iPod, and the
     * dock rail stays on (device, 2026-10-28). */
    CHECK(fake_sent_prefix("AT") == sent);
    CHECK(fake_module.radio && fake_module.a2dp >= 3);
    CHECK(fake_uart_open());
    CHECK(worker_on());
    fake_module_say("+CTPLAY"); /* headset Play wakes the iPod and resumes */
    fake_run(100);
    CHECK(fake_key_total() == 1);
    fake_power_mode = 4;
    fake_run(1000);
    CHECK(fake_sent_prefix("AT") == sent);
    CHECK(worker_on());
}

static int refresh_posts_before;
static int ui_refreshed(void) { return fake_refresh_posts() > refresh_posts_before; }

static void test_no_ui_refresh_while_asleep(void)
{
    paired("112233445566", "Headphones");
    connect_first();
    fake_run(50);
    int posts = fake_refresh_posts();
    fake_power_mode = 1;
    fake_run(2000);
    CHECK(fake_refresh_posts() == posts); /* nothing reaches the UI task */
    fake_rail_cycle();
    fake_power_mode = 4;
    refresh_posts_before = posts;
    REQUIRE(fake_run_until(ui_refreshed, LONG) >= 0); /* the UI hears of the wake */
    CHECK(power_is_on());
}

static void test_dock_ignores_teardown_keys(void)
{
    paired("112233445566", "Headphones");
    connect_first();
    fake_module.ct_on_drop = 1;
    fake_accessory_id = 6;
    fake_run(1000);
    CHECK(fake_sent("AT+BTEN=0") == 1);
    CHECK(fake_key_total() == 0); /* no key press while handing the port over */
    fake_accessory_id = 100;
    REQUIRE(fake_run_until(power_is_on, LONG) >= 0);
}

/* Power-down caught mid-exchange: the mode flips while power-on waits for
 * the module to restart after a profile rewrite (it keeps draining RX). */
static int profile_written(void) { return fake_sent_prefix("AT+PROFILE=") > 0; }

static void test_power_down_mid_exchange_stops_uart(void)
{
    fake_module.profile = 1; /* SPP only: power-on rewrites it and reboots */
    ui("CFW_BT_Power_Toggle");
    REQUIRE(fake_run_until(profile_written, LONG) >= 0);
    fake_power_mode = 2;
    fake_run(2000);
    CHECK(fake_uart_sleep_accesses() == 0);
    CHECK(!fake_uart_open());
    /* Power-on never finished, so BT may wake up Off; only the UART rule
     * matters here. */
}

/* A UART whose status reads back stuck must not keep the task from sleeping:
 * fake_run only returns when the worker ticks. */
static void test_stuck_rx_keeps_ticking(void)
{
    power_on();
    fake_module.rx_flood = 1;
    alarm(20); /* a spinning line_pump never returns: fail instead of hanging */
    fake_run(500);
    alarm(0);
    fake_module.rx_flood = 0;
    CHECK_STR(fake_power_value(), "On");
}

static void test_sleep_with_bluetooth_off_stays_off(void)
{
    ui("CFW_BT_Power_Toggle");
    REQUIRE(fake_run_until(power_is_on, LONG) >= 0);
    ui("CFW_BT_Power_Toggle");
    REQUIRE(fake_run_until(power_is_off, LONG) >= 0);
    fake_power_mode = 2;
    fake_run(100);
    fake_module.radio = 1; /* the rail power-cycled the module; it came up on */
    fake_power_mode = 4;
    fake_run(LONG);
    CHECK_STR(fake_power_value(), "Off");
    CHECK(!fake_module.radio);
    CHECK(!fake_uart_open());
}

static void test_dock_accessory_holds_and_releases(void)
{
    paired("112233445566", "Headphones");
    connect_first();
    fake_accessory_id = 6;
    fake_run(100);
    CHECK_STR(fake_status(), "Off (dock accessory)");
    fake_run(20); /* refresh reaches the UI */
    CHECK_STR(fake_power_value(), "Docked");
    CHECK(!fake_uart_open());
    CHECK(!fake_module.radio);
    CHECK(fake_key_total() == 0);

    int opens = fake_uart_opens();
    ui("CFW_BT_Power_Toggle");
    fake_run(2000);
    CHECK_STR(fake_status(), "Dock accessory in use");
    CHECK_STR(fake_power_value(), "Docked");
    CHECK(fake_uart_opens() == opens);

    fake_accessory_id = 100;
    REQUIRE(fake_run_until(power_is_on, LONG) >= 0);
    CHECK(fake_module.radio);
    fake_run(20);
    CHECK_STR(fake_power_value(), "On");
}

static int headphones_held(void) { return !strcmp(fake_status(), "Off (headphones)"); }

/* A wired plug holds Bluetooth off and the Power row says why; unplugging
 * brings it back. Power tapped while plugged turns it on for that plug. Off
 * by the user's choice, a plug changes nothing. */
static void test_headphones_hold_override_and_release(void)
{
    paired("112233445566", "Headphones");
    connect_first();
    fake_headphone_gpio = OSOS_HEADPHONE_BIT;
    REQUIRE(fake_run_until(headphones_held, LONG) >= 0);
    fake_run(20); /* refresh reaches the UI */
    CHECK_STR(fake_power_value(), "Headphones");
    CHECK(!fake_module.radio);
    CHECK(!fake_uart_open());

    fake_headphone_gpio = 0;
    REQUIRE(fake_run_until(power_is_on, LONG) >= 0);
    CHECK(fake_module.radio);

    fake_headphone_gpio = OSOS_HEADPHONE_BIT;
    REQUIRE(fake_run_until(headphones_held, LONG) >= 0);
    fake_run(20);
    ui("CFW_BT_Power_Toggle");
    REQUIRE(fake_run_until(power_is_on, LONG) >= 0);
    fake_run(1000); /* the plug is still in */
    CHECK(power_is_on());
    CHECK(fake_module.radio);

    ui("CFW_BT_Power_Toggle");
    REQUIRE(fake_run_until(power_is_off, LONG) >= 0);
    fake_headphone_gpio = 0;
    fake_run(100);
    fake_headphone_gpio = OSOS_HEADPHONE_BIT;
    fake_run(1000);
    CHECK_STR(fake_power_value(), "Off");
    fake_headphone_gpio = 0;
    fake_run(1000);
    CHECK_STR(fake_power_value(), "Off");
    CHECK(!fake_module.radio);
}

/* --- headset volume (F10: +SPKVOL) ---------------------------------------- */

/* A press on the headset's volume buttons moves the iPod's volume, on the UI
 * task with notify (the volume bar), and the level isn't sent back. */
static void test_headset_volume_moves_ipod(void)
{
    fake_volume_attach(128, 256);
    paired("112233445566", "Headphones");
    connect_first();
    fake_run(100);
    int absvol = fake_module.absvol;
    fake_module_say("+SPKVOL=10,14");
    fake_run(20);
    CHECK(fake_volume_level() == 171); /* 10 * 256 / 15, rounded */
    CHECK(fake_volume_sets() == 1);
    CHECK(fake_volume_notifies() == 1);
    CHECK(fake_volume_sets_off_ui() == 0);
    fake_run(100);
    CHECK(fake_module.absvol == absvol); /* the headset already has it */

    fake_module_say("+SPKVOL=10,14"); /* the level the iPod shows: nothing */
    fake_run(20);
    CHECK(fake_volume_sets() == 1);

    fake_module_say("+SPKVOL=0,14");
    fake_run(20);
    CHECK(fake_volume_level() == 0);

    fake_volume_turn(128); /* the click wheel still drives the headset */
    fake_run(100);
    CHECK(fake_module.absvol == 64);
}

/* The module reporting our own AT+ABSVOL back as +SPKVOL is not a press:
 * the wheel's level stays, not rounded to the headset's 16 steps. */
static void test_absvol_echo_is_not_a_press(void)
{
    fake_volume_attach(128, 256);
    fake_module.absvol_echo = 1;
    paired("112233445566", "Headphones");
    connect_first();
    fake_run(100);
    fake_volume_turn(200);
    fake_run(100);
    CHECK(fake_module.absvol == 99);
    CHECK(fake_volume_level() == 200);
    CHECK(fake_volume_sets() == 0);
}

/* Without a link a stray +SPKVOL changes nothing. */
static void test_headset_volume_needs_link(void)
{
    fake_volume_attach(128, 256);
    power_on();
    fake_run(100);
    fake_module_say("+SPKVOL=3,14");
    fake_run(20);
    CHECK(fake_volume_sets() == 0);
}

/* The module runs at 115200, its factory rate. One the old firmware left at
 * 9600 doesn't answer: Not Found (the intermediate firmware moves it). */
static void test_module_at_9600_is_not_found(void)
{
    fake_module.baud = CFW_BT_BAUD_9600;
    ui("CFW_BT_Power_Toggle");
    REQUIRE(fake_run_until(worker_idle_missing, LONG) >= 0);
    CHECK(fake_sent("AT+BAUD=9600") == 0);
}

static int dock_held(void) { return !strcmp(fake_status(), "Off (dock accessory)"); }

/* A dock arriving in the middle of a sequence (here a scan that waits its
 * whole window) is held within a few ticks: BTEN=0 goes to the module
 * before iAP can open the port, and the port is handed to iAP. */
static void test_dock_during_scan_holds_at_once(void)
{
    paired("112233445566", "Headphones");
    connect_first();
    fake_module.scan_never_ends = 1;
    ui("CFW_BT_Search_Open");
    fake_run(50);
    int bten = fake_sent("AT+BTEN=0");
    fake_accessory_id = 6;
    REQUIRE(fake_run_until(dock_held, 200) >= 0);
    CHECK(fake_sent("AT+BTEN=0") == bten + 1);
    CHECK(!fake_uart_open());
    CHECK(fake_uart_iap_handovers() == 1);
    CHECK(!fake_module.radio);
    fake_run(100); /* the cut-short scan must not bring "On" back */
    CHECK_STR(fake_status(), "Off (dock accessory)");
    CHECK_STR(fake_power_value(), "Docked");

    fake_module.scan_never_ends = 0;
    fake_accessory_id = 100;
    REQUIRE(fake_run_until(power_is_on, LONG) >= 0);
}

static int shows_headphones(void) { return !strncmp(fake_panel_value(), "Headphones", 10); }

/* F5 race: iAP's open lands before the worker sees the accessory ID. No
 * BTEN=0 into the accessory's port, the port left to iAP, and Bluetooth
 * back once the accessory leaves and iAP lets go. */
static void test_dock_race_leaves_iap_port_alone(void)
{
    paired("112233445566", "Headphones");
    connect_first();
    int bten = fake_sent("AT+BTEN=0");
    fake_uart_taken = 1;
    fake_accessory_id = 6;
    fake_run(100);
    CHECK_STR(fake_status(), "Off (dock accessory)");
    CHECK(fake_sent("AT+BTEN=0") == bten);
    CHECK(fake_uart_taken_writes() == 0);
    CHECK(!fake_uart_open());

    /* The radio stayed on (no BTEN=0 reached it), so the link survives. */
    fake_uart_taken = 0;
    fake_accessory_id = 100;
    REQUIRE(fake_run_until(shows_headphones, LONG) >= 0);
    CHECK(fake_module.a2dp >= 3);
}

static void test_dock_present_at_start_never_opens_uart(void)
{
    fake_accessory_id = 3;
    fake_module.radio = 1;
    cfw_bt_start();
    fake_run(5000);
    CHECK(fake_uart_opens() == 0);
    CHECK_STR(fake_status(), "Off (dock accessory)");
    ui("CFW_BT_Open");
    CHECK_STR(fake_power_value(), "Docked");
}

static void test_sleep_while_docked_keeps_dock_status(void)
{
    power_on();
    fake_accessory_id = 6;
    fake_run(100);
    fake_power_mode = 1;
    fake_run(100);
    fake_power_mode = 4;
    fake_run(2000);
    CHECK_STR(fake_status(), "Off (dock accessory)");
    CHECK(!fake_uart_open());
}

static void test_start_up_check_adopts_running_module(void)
{
    fake_module.radio = 1;
    cfw_bt_start();
    REQUIRE(fake_run_until(power_is_on, LONG) >= 0);
}

static void test_resync_picks_up_module_after_slow_boot(void)
{
    /* Module isn't responding at first probe; shows up a bit later. */
    fake_module.present = 0;
    fake_module.radio = 1;
    cfw_bt_start();
    fake_run(3500); /* first sync fires, probe fails -> Off, no module */
    CHECK_STR(fake_power_value(), "Off");
    fake_module.present = 1; /* module finished booting */
    REQUIRE(fake_run_until(power_is_on, LONG) >= 0);
}

/* A cold boot starts in power mode 1: no probes then (the UART counts as
 * unusable), and Bluetooth comes up once the iPod is running. */
static void test_cold_boot_in_power_mode_1_waits_for_running(void)
{
    fake_module.radio = 0;
    fake_module.autoconn = 320; /* Connect to Last Device on */
    fake_power_mode = 1;
    cfw_bt_start();
    fake_run(5000);
    CHECK(fake_sent_prefix("AT") == 0);
    CHECK(fake_uart_sleep_accesses() == 0);
    fake_power_mode = 4;
    REQUIRE(fake_run_until(power_is_on, LONG) >= 0);
    CHECK(fake_module.radio);
}

/* A boot straight into disk mode (the iPod still on USB after a flash): no
 * media browser until the cable comes out. Nothing touches the module before
 * that (it kept the iPod in disk mode, 2026-11-01); then the boot check. */
static void test_boot_into_disk_mode_waits_for_browser(void)
{
    fake_module.radio = 0;
    fake_module.autoconn = 320;
    fake_browser_ready(0);
    cfw_bt_start();
    fake_run(5000);
    CHECK(fake_sent_prefix("AT") == 0);
    CHECK(!fake_uart_open());
    CHECK_STR(fake_status(), "Off (iPod starting)");
    fake_browser_ready(1); /* cable out, database loaded */
    REQUIRE(fake_run_until(power_is_on, LONG) >= 0);
}

/* A boot on USB: OSOS goes into disk mode (our DiskMode_Enter hook sets the
 * flag) and the power mode comes up meanwhile. The boot check waits for the
 * end of disk mode (device, 2026-11-01: running it in disk mode kept the
 * iPod there after unplugging). */
static void test_boot_check_waits_for_disk_mode_end(void)
{
    fake_module.radio = 0;
    fake_module.autoconn = 320;
    fake_power_mode = 1;
    cfw_bt_start();
    fake_run(50);
    fake_disk_mode = CFW_DISK_MODE_ACTIVE;
    fake_power_mode = 4;
    fake_run(5000);
    CHECK(fake_sent_prefix("AT") == 0);
    CHECK(!fake_uart_open());
    fake_disk_mode = 0; /* unplugged */
    REQUIRE(fake_run_until(power_is_on, LONG) >= 0);
}

/* The status-bar getter links the UI task at boot: the worker's state then
 * reaches the row without a Bluetooth action first. */
static void test_ui_link_from_status_bar(void)
{
    CHECK(cfw_bt_action("CFW_BT_Link", 0xdeadbeef) == 1); /* the support query */
    CHECK(cfw_bt_action("CFW_BT_Link", 0) == 1);
    fake_module.radio = 1; /* the module was left on */
    cfw_bt_start();
    REQUIRE(fake_run_until(power_is_on, LONG) >= 0);
}

/* A dock arriving while a wake settles: the wake's start-up check must not
 * reopen UART0 under iAP; the dock's own release brings Bluetooth back. */
static void test_dock_during_wake_settle_keeps_port_closed(void)
{
    power_on();
    fake_power_mode = 1; /* deep sleep */
    fake_run(50);
    CHECK(!fake_uart_open());
    int opens = fake_uart_opens();
    fake_power_mode = 4; /* wake: the release settles before its check */
    fake_run(20);
    fake_accessory_id = 6; /* docked meanwhile */
    fake_run(500);
    CHECK(fake_uart_opens() == opens);
    CHECK(!fake_uart_open());
    CHECK_STR(fake_status(), "Off (dock accessory)");
    fake_accessory_id = 100;
    REQUIRE(fake_run_until(power_is_on, LONG) >= 0);
}

static void test_resync_gives_up_without_module(void)
{
    fake_module.present = 0;
    cfw_bt_start();
    fake_run(30000); /* > RESYNC_MAX_TRIES * RESYNC_INTERVAL_TICKS */
    CHECK_STR(fake_power_value(), "Off");
    /* module never showed up; shouldn't be busy-looping requests */
    CHECK(fake_sent_prefix("AT") <= 20); /* 5 syncs x 2 probes x ~2 lines, cap generous */
}

static void test_cold_boot_autoconn_on_brings_up_bt(void)
{
    /* Reboot: dock HCLDO power-cycled the module (radio off), but AUTOCONN
     * (Connect to Last Device) persists in the module's flash. */
    fake_module.radio = 0;
    fake_module.autoconn = 320; /* A2DP source bit */
    cfw_bt_start();
    REQUIRE(fake_run_until(power_is_on, LONG) >= 0);
    CHECK(fake_module.radio);
    CHECK(fake_sent("AT+BTEN=1") == 1);
}

static void test_cold_boot_autoconn_off_stays_off(void)
{
    fake_module.radio = 0;
    fake_module.autoconn = 1;  /* SPP only; no A2DP bit */
    cfw_bt_start();
    fake_run(LONG);
    CHECK_STR(fake_power_value(), "Off");
    CHECK(!fake_module.radio);
    CHECK(fake_sent("AT+BTEN=1") == 0);
}

/* --- device list (F8) ----------------------------------------------------- */

static void test_paired_devices_listed(void)
{
    paired("112233445566", "Headphones");
    paired("AABBCCDDEEFF", "Speaker");
    power_on();
    ui("CFW_BT_Devices_Open");
    CHECK(fake_row_visible(0) && fake_row_visible(1) && !fake_row_visible(2));
    CHECK_STR(fake_row_name(0), "Headphones");
    CHECK_STR(fake_row_name(1), "Speaker");
}

/* Enter Search (it starts a scan) and wait for the scan to finish. */
static void search(void)
{
    ui("CFW_BT_Search_Open");
    REQUIRE(fake_run_until(scan_done, LONG) >= 0);
    fake_run(20);
}

static void test_search_page_lists_found_devices(void)
{
    paired("112233445566", "Headphones");
    nearby("000000000001", "Stranger");
    nearby("112233445566", "Headphones"); /* paired and seen: Devices only */
    power_on();
    ui("CFW_BT_Devices_Open");
    search();
    CHECK(fake_search_label() == 0); /* Search Again */
    CHECK_STR(fake_found_name(0), "Stranger");
    CHECK(fake_found_visible(0) && !fake_found_visible(1));
    CHECK_STR(fake_row_name(0), "Headphones");
    CHECK(fake_row_visible(0) && !fake_row_visible(1));
}

static void test_search_lists_only_audio_sinks(void)
{
    nearby("000000000001", "wt-iphone");
    fake_module.nearby[0].cod = "7A020C";     /* phone */
    nearby("000000000002", "LAPTOP");
    fake_module.nearby[1].cod = "120104";     /* computer */
    nearby("000000000003", "Speaker");
    fake_module.nearby[2].cod = "240414";     /* audio/video, loudspeaker */
    nearby("000000000004", "Odd");
    fake_module.nearby[3].cod = "zz";         /* unreadable: kept */
    power_on();
    ui("CFW_BT_Devices_Open");
    search();
    CHECK_STR(fake_found_name(0), "Speaker");
    CHECK_STR(fake_found_name(1), "Odd");
    CHECK(!fake_found_visible(2));
}

static void test_search_again_replaces_results(void)
{
    nearby("000000000001", "Old");
    power_on();
    ui("CFW_BT_Devices_Open");
    search();
    CHECK_STR(fake_found_name(0), "Old");
    fake_module.nearby_count = 0;
    nearby("000000000002", "New");
    ui("CFW_BT_Scan"); /* the status row, cursor above the results */
    REQUIRE(fake_run_until(scan_done, LONG) >= 0);
    fake_run(20);
    CHECK_STR(fake_found_name(0), "New");
    CHECK(!fake_found_visible(1));
}

static void test_search_with_nothing_found(void)
{
    power_on();
    ui("CFW_BT_Devices_Open");
    search();
    CHECK(fake_search_label() == 2); /* No Devices Found */
    CHECK_STR(fake_status(), "No devices found");
    CHECK(!fake_found_visible(0));
}

static void test_connect_from_search_lists_on_devices(void)
{
    nearby("000000000001", "Stranger");
    power_on();
    ui("CFW_BT_Devices_Open");
    search();
    ui("CFW_BT_Found1"); /* connects at once: no Device page */
    REQUIRE(fake_run_until(streaming, LONG) >= 0);
    fake_run(20);
    CHECK_STR(fake_row_name(0), "Stranger (Connected)"); /* Devices, under Search */
    CHECK_STR(fake_found_name(0), "Stranger (Connected)");
    int connects = fake_sent("AT+A2DPCONN=000000000001");
    ui("CFW_BT_Found1"); /* already connected: nothing */
    fake_run(50);
    CHECK(fake_sent("AT+A2DPCONN=000000000001") == connects);
    CHECK(fake_found_visible(0)); /* stays on Search until the next search */
}

/* Enter Search with the module still scanning: no +SCAN=E until AT+SCAN=0. */
static void search_running(void)
{
    fake_module.scan_never_ends = 1;
    ui("CFW_BT_Search_Open");
    fake_run(50);
    REQUIRE(fake_search_label() == 1); /* Searching... */
}

static int any_connect_sent(void) { return fake_sent_prefix("AT+A2DPCONN") > 0; }

/* A tap during a scan shows "Connecting..." at once and goes out after the
 * scan's own end: after AT+SCAN=0 the module never paged (device Logs,
 * 2026-11-03), so it isn't sent. */
static void test_connect_during_search_waits_for_scan_end(void)
{
    nearby("000000000001", "Stranger");
    power_on();
    ui("CFW_BT_Devices_Open");
    search_running();
    ui("CFW_BT_Found1");
    CHECK_STR(fake_found_name(0), "Stranger (Connecting...)"); /* at once, before the task */
    fake_run(100);
    CHECK(!any_connect_sent()); /* the scan still runs */
    fake_module_say("+SCAN=E");
    REQUIRE(fake_run_until(streaming, LONG) >= 0);
    fake_run(20);
    CHECK(fake_sent("AT+SCAN=0") == 0);
    CHECK(fake_sent("AT+A2DPCONN=000000000001") == 1);
    CHECK_STR(fake_found_name(0), "Stranger (Connected)");
}

/* A connect too soon after a scan was answered OK and never paged (0.3 s:
 * nothing; 1.0 and 1.8 s: linked; device Logs, 2026-11-03): every connect
 * keeps SCAN_SETTLE_MS (1.5 s, 150 fake ticks) from the scan's end. */
static void test_connect_keeps_distance_from_scan_end(void)
{
    nearby("000000000001", "Stranger");
    power_on();
    ui("CFW_BT_Devices_Open");
    search(); /* the scan ends, then 20 ticks */
    ui("CFW_BT_Found1");
    int ticks = fake_run_until(any_connect_sent, 1000);
    REQUIRE(ticks >= 0);
    CHECK(ticks >= 120);
}

static void test_repeat_taps_connect_once(void)
{
    nearby("000000000001", "Stranger");
    power_on();
    ui("CFW_BT_Devices_Open");
    search_running();
    ui("CFW_BT_Found1");
    ui("CFW_BT_Found1");
    fake_run(2);
    ui("CFW_BT_Found1");
    fake_module_say("+SCAN=E");
    REQUIRE(fake_run_until(streaming, LONG) >= 0);
    fake_run(50);
    ui("CFW_BT_Found1"); /* connected: nothing */
    fake_run(50);
    CHECK(fake_sent("AT+A2DPCONN=000000000001") == 1);
}

static void test_last_tap_wins_before_connect_goes_out(void)
{
    nearby("000000000001", "First");
    nearby("000000000002", "Second");
    power_on();
    ui("CFW_BT_Devices_Open");
    search_running();
    ui("CFW_BT_Found1");
    ui("CFW_BT_Found2"); /* the task hasn't run: First is still only queued */
    CHECK_STR(fake_found_name(0), "First");
    CHECK_STR(fake_found_name(1), "Second (Connecting...)");
    fake_module_say("+SCAN=E");
    REQUIRE(fake_run_until(streaming, LONG) >= 0);
    fake_run(20);
    CHECK(fake_sent("AT+A2DPCONN=000000000001") == 0);
    CHECK(fake_sent("AT+A2DPCONN=000000000002") == 1);
}

static int first_found_failed(void)
{
    return strstr(fake_found_name(0), "(Couldn't Connect)") != 0;
}

static void test_taps_wait_while_paging(void)
{
    nearby("000000000001", "Asleep");
    nearby("000000000002", "Awake");
    fake_module.nearby[0].silent = 1; /* pages, never answers */
    power_on();
    ui("CFW_BT_Devices_Open");
    search();
    ui("CFW_BT_Found1");
    REQUIRE(fake_run_until(any_connect_sent, 1000) >= 0);
    fake_run(5);
    REQUIRE(fake_sent("AT+A2DPCONN=000000000001") == 1);
    ui("CFW_BT_Found2"); /* waits for the first: not queued, no label */
    ui("CFW_BT_Found1");
    CHECK_STR(fake_found_name(0), "Asleep (Connecting...)");
    CHECK_STR(fake_found_name(1), "Awake");
    int scans = fake_sent_prefix("AT+SCAN=");
    ui("CFW_BT_Scan"); /* Search Again waits too */
    fake_run(100);
    CHECK(fake_sent_prefix("AT+SCAN=") == scans);
    CHECK(fake_sent("AT+A2DPCONN=000000000002") == 0);
    REQUIRE(fake_run_until(first_found_failed, 3000) >= 0); /* CONNECT_MS */
    CHECK(fake_sent("AT+A2DPCONN=000000000001") == 1);
    ui("CFW_BT_Found2");
    REQUIRE(fake_run_until(streaming, LONG) >= 0);
    fake_run(20);
    CHECK_STR(fake_found_name(0), "Asleep"); /* a new connect clears the mark */
    CHECK_STR(fake_found_name(1), "Awake (Connected)");
}

static int first_row_failed(void)
{
    return !strcmp(fake_row_name(0), "Headphones (Couldn't Connect)");
}

static void test_failed_connect_marks_device_row(void)
{
    paired("112233445566", "Headphones");
    fake_module.paired[0].reachable = 0;
    power_on();
    ui("CFW_BT_Devices_Open");
    ui("CFW_BT_Device1");
    CHECK_STR(fake_row_name(0), "Headphones (Connecting...)"); /* at once */
    ui("CFW_BT_Device1"); /* the Connecting... row: nothing more */
    /* +A2DPSTAT=1 is in after a few ticks; it isn't a failure until nothing
     * follows (each idle wait here is IDLE_OPEN_TICKS of heartbeat). */
    fake_run(5);
    CHECK_STR(fake_row_name(0), "Headphones (Connecting...)");
    REQUIRE(fake_run_until(first_row_failed, 1000) >= 0); /* CONNECT_STANDBY_MS */
    CHECK(fake_sent("AT+A2DPCONN=112233445566") == 1);
    CHECK(fake_key_total() == 0);
    fake_module.paired[0].reachable = 1;
    ui("CFW_BT_Device1"); /* selecting it tries again */
    CHECK_STR(fake_row_name(0), "Headphones (Connecting...)");
    REQUIRE(fake_run_until(streaming, LONG) >= 0);
    fake_run(20);
    CHECK_STR(fake_row_name(0), "Headphones (Connected)");
    CHECK(fake_sent("AT+A2DPCONN=112233445566") == 2);
}

/* A new device can report standby on the way to the link and ask to pair:
 * that is no failure, and the pairing request is accepted (device,
 * 2026-11-03: "Couldn't Connect", then connected; a device didn't pair). */
static void test_standby_on_the_way_is_not_a_failure(void)
{
    nearby("FCB3BC8BC4D6", "Laptop");
    fake_module.nearby[0].standby_first = 1;
    fake_module.nearby[0].pair_request = 1;
    power_on();
    ui("CFW_BT_Devices_Open");
    search();
    ui("CFW_BT_Found1");
    REQUIRE(fake_run_until(streaming, LONG) >= 0);
    fake_run(2000); /* past TICK_CONNECT_STANDBY and TICK_CONNECT */
    CHECK(fake_sent("AT+CFM=FCB3BC8BC4D6,1") == 1);
    CHECK(fake_module.pair_refused == 0);
    CHECK_STR(fake_found_name(0), "Laptop (Connected)");
    CHECK(fake_sent("AT+A2DPCONN=FCB3BC8BC4D6") == 1);
}

/* Forget, then pair the device again: its page offers Forget again. */
static void test_repaired_device_page_reads_forget(void)
{
    paired("112233445566", "Headphones");
    nearby("112233445566", "Headphones");
    power_on();
    ui("CFW_BT_Devices_Open");
    ui("CFW_BT_Hold");
    ui("CFW_BT_DevForget");
    fake_run(2000);
    REQUIRE(fake_module.paired_count == 0);
    ui("CFW_BT_Devices_Open");
    search();
    ui("CFW_BT_Found1");
    REQUIRE(fake_run_until(streaming, LONG) >= 0);
    fake_run(20);
    ui("CFW_BT_Devices_Open");
    CHECK_STR(fake_row_name(0), "Headphones (Connected)");
    ui("CFW_BT_Hold");
    CHECK(fake_devforget_label() == 0); /* Forget This Device */
}

static void test_new_search_clears_failed_mark(void)
{
    nearby("000000000001", "Gone");
    fake_module.nearby[0].reachable = 0;
    power_on();
    ui("CFW_BT_Devices_Open");
    search();
    ui("CFW_BT_Found1");
    REQUIRE(fake_run_until(first_found_failed, 1500) >= 0); /* CONNECT_STANDBY_MS */
    ui("CFW_BT_Scan");
    REQUIRE(fake_run_until(scan_done, LONG) >= 0);
    fake_run(20);
    CHECK_STR(fake_found_name(0), "Gone");
}

static void test_power_off_ends_connect(void)
{
    paired("112233445566", "Headphones");
    fake_module.paired[0].silent = 1;
    power_on();
    ui("CFW_BT_Devices_Open");
    ui("CFW_BT_Device1"); /* a Devices row connects */
    fake_run(20);
    ui("CFW_BT_Power_Toggle");
    REQUIRE(fake_run_until(power_is_off, LONG) >= 0);
    fake_module.paired[0].silent = 0;
    ui("CFW_BT_Power_Toggle");
    REQUIRE(fake_run_until(power_is_on, LONG) >= 0);
    fake_run(2000); /* past TICK_CONNECT: no late "Couldn't Connect" */
    CHECK_STR(fake_row_name(0), "Headphones");
    ui("CFW_BT_Device1");
    REQUIRE(fake_run_until(streaming, LONG) >= 0);
    CHECK(fake_sent("AT+A2DPCONN=112233445566") == 2);
}

static int speaker_connected(void)
{
    return !strcmp(fake_found_name(0), "Speaker (Connected)");
}

static void test_switch_device_from_search(void)
{
    paired("112233445566", "Headphones");
    nearby("000000000001", "Speaker");
    connect_first();
    search();
    ui("CFW_BT_Found1");
    REQUIRE(fake_run_until(speaker_connected, LONG) >= 0);
    fake_run(20);
    CHECK_STR(fake_found_name(0), "Speaker (Connected)");
    CHECK_STR(fake_power_value(), "On"); /* the row: On (Connected squeezes its title); the panel names the device */
    CHECK(!strncmp(fake_panel_value(), "Speaker", 7));
    fake_run(2000); /* past CONNECT_MS */
    CHECK(!strstr(fake_found_name(0), "Couldn't"));
}

/* A module that would go from one link straight to the next (no +A2DPSTAT
 * below 3) never gets the chance now: the old link is dropped first
 * (drop_for_switch), so the new one is routed and streams. Before, it stayed
 * "Connected" without audio (device, 2026-11-04). No late "Couldn't
 * Connect" either. */
static void test_switch_without_drop_settles_on_a2dpdev(void)
{
    paired("112233445566", "Headphones");
    nearby("000000000001", "Speaker");
    fake_module.switch_direct = 1;
    connect_first();
    search();
    ui("CFW_BT_Found1");
    fake_run(2000); /* past CONNECT_MS */
    CHECK(fake_sent_before("AT+A2DPDISC", "AT+A2DPCONN=000000000001"));
    CHECK(fake_sent("AT+A2DPCONN=000000000001") == 1);
    CHECK_STR(fake_found_name(0), "Speaker (Connected)");
    CHECK_STR(fake_status(), "Streaming");
}

/* While Search is open it scans again SEARCH_PAUSE_MS (10 s, 1000 fake
 * ticks) after each scan; Menu ends that. */
static void test_search_repeats_while_open(void)
{
    nearby("000000000001", "Stranger");
    power_on();
    ui("CFW_BT_Devices_Open");
    search();
    int scans = fake_sent_prefix("AT+SCAN=1,");
    fake_run(800);
    CHECK(fake_sent_prefix("AT+SCAN=1,") == scans);
    fake_run(400);
    CHECK(fake_sent_prefix("AT+SCAN=1,") == scans + 1);
    CHECK(fake_found_visible(0)); /* results stay */
    ui("CFW_BT_SearchBack"); /* Menu */
    fake_run(3000);
    CHECK(fake_sent_prefix("AT+SCAN=1,") == scans + 1);
}

/* Our own disconnect pauses but doesn't arm resume-on-reconnect (device,
 * 2026-11-03: a forgotten, re-paired headset started playing). */
static void test_user_disconnect_does_not_resume(void)
{
    paired("112233445566", "Headphones");
    connect_first();
    ui("CFW_BT_Device1"); /* disconnect */
    fake_run(200);
    REQUIRE(fake_keys(KEY_PAUSE) == 1);
    ui("CFW_BT_Device1"); /* connect again */
    REQUIRE(fake_run_until(streaming, LONG) >= 0);
    fake_run(50);
    CHECK(fake_keys(0x24) == 0); /* no audio.play */
}

/* AT+ABSVOL refused right after a new link (no AVRCP yet) is sent again
 * when +AVRCPSTAT=3 comes. */
static void test_volume_waits_for_avrcp(void)
{
    paired("112233445566", "Headphones");
    fake_volume_attach(20, 60);
    fake_module.absvol_refuse = 1;
    connect_first();
    fake_run(20);
    fake_volume_turn(30);
    fake_run(20);
    REQUIRE(fake_sent_prefix("AT+ABSVOL=") == 1);
    fake_module_say("+AVRCPSTAT=3");
    fake_run(50);
    CHECK(fake_sent_prefix("AT+ABSVOL=") == 2);
    CHECK(fake_module.absvol == 64); /* 30/60 of 127 */
}

/* --- the volume follows the link ------------------------------------------ */

/* A new link doesn't push the iPod's level: the headset keeps its own. */
static void test_link_keeps_headset_volume(void)
{
    paired("112233445566", "Headphones");
    fake_volume_attach(128, 256);
    connect_first();
    fake_module_say("+AVRCPSTAT=3");
    fake_run(200);
    CHECK(fake_sent_prefix("AT+ABSVOL=") == 0);
    CHECK(fake_volume_sets() == 0);
    fake_volume_turn(200); /* the wheel drives the headset from there */
    fake_run(50);
    CHECK(fake_module.absvol == 99);
}

/* The headset's level at the link moves the iPod; the level from before the
 * link (wired headphones) comes back when the link ends, and isn't sent. */
static void test_wired_volume_returns_after_link(void)
{
    paired("112233445566", "Headphones");
    fake_volume_attach(64, 256);
    connect_first();
    fake_module_say("+AVRCPSTAT=3");
    fake_module_say("+SPKVOL=12,14");
    fake_run(50);
    CHECK(fake_volume_level() == 205); /* 12 * 256 / 15, rounded */
    fake_volume_turn(230);
    fake_run(50);
    CHECK(fake_module.absvol == 114);
    int sent = fake_sent_prefix("AT+ABSVOL=");

    fake_module_say("+A2DPSTAT=1");
    fake_run(50);
    CHECK(fake_volume_level() == 64);
    CHECK(fake_volume_sets_off_ui() == 0);
    CHECK(fake_sent_prefix("AT+ABSVOL=") == sent);

    /* The next link takes the headset's level again, and keeps 64 again. */
    fake_module_say("+A2DPSTAT=3");
    fake_module_say("+SPKVOL=3,14");
    fake_run(50);
    CHECK(fake_volume_level() == 51);
    ui("CFW_BT_Power_Toggle"); /* Bluetooth off ends the link too */
    fake_run(200);
    CHECK(fake_volume_level() == 64);
}

/* No +SPKVOL at the link: the worker asks once, and the answer moves the iPod. */
static void test_headset_volume_asked_when_silent(void)
{
    paired("112233445566", "Headphones");
    fake_volume_attach(64, 256);
    fake_module.spkvol_read = 1;
    fake_module.spkvol = 9;
    connect_first();
    fake_module_say("+AVRCPSTAT=3");
    REQUIRE(fake_run_until(spkvol_asked, LONG) >= 0);
    fake_run(50);
    CHECK(fake_volume_level() == 154); /* 9 * 256 / 15, rounded */
    fake_run(1000);
    CHECK(fake_sent("AT+SPKVOL") == 1);
    CHECK(fake_sent_prefix("AT+ABSVOL=") == 0);
}

/* A headset that told its level isn't asked. */
static void test_headset_volume_not_asked_when_told(void)
{
    paired("112233445566", "Headphones");
    fake_volume_attach(64, 256);
    fake_module.spkvol_read = 1;
    connect_first();
    fake_module_say("+AVRCPSTAT=3");
    fake_module_say("+SPKVOL=12,14");
    fake_run(1000);
    CHECK(fake_sent("AT+SPKVOL") == 0);
    CHECK(fake_volume_level() == 205);
}

/* The module's own reconnect (AUTOCONN) pages for ever: stopped with
 * AT+A2DPDISC MODULE_PAGE_LIMIT_MS (60 s) after it began, once. */
static void test_module_reconnect_stopped(void)
{
    power_on();
    fake_clear_sent();
    fake_module_say("+A2DPSTAT=2"); /* not ours */
    fake_run(5000);
    CHECK(fake_sent("AT+A2DPDISC") == 0);
    fake_run(1200);
    CHECK(fake_sent("AT+A2DPDISC") == 1);
    fake_module_say("+A2DPSTAT=1");
    fake_module_say("+A2DPSTAT=2");
    fake_run(7000);
    CHECK(fake_sent("AT+A2DPDISC") == 1);
}

/* ... and at once when Search opens. */
static void test_module_reconnect_stopped_for_search(void)
{
    power_on();
    fake_clear_sent();
    fake_module_say("+A2DPSTAT=2");
    fake_run(20);
    ui("CFW_BT_Devices_Open");
    ui("CFW_BT_Search_Open");
    fake_run(100);
    CHECK(fake_sent("AT+A2DPDISC") == 1);
}

static void test_reopening_devices_drops_search_results(void)
{
    paired("112233445566", "Headphones");
    nearby("000000000001", "Stranger");
    power_on();
    ui("CFW_BT_Devices_Open");
    search();
    ui("CFW_BT_Devices_Open"); /* back to Bluetooth, into Devices again */
    CHECK(!fake_found_visible(0));
    CHECK_STR(fake_row_name(0), "Headphones");
    CHECK(!fake_row_visible(1));
}

static void test_forget_removes_row_at_once(void)
{
    paired("112233445566", "Headphones");
    paired("665544332211", "Speaker");
    power_on();
    ui("CFW_BT_Devices_Open");
    /* Hold on Headphones; Forget on its Device page (on top of the list). */
    ui("CFW_BT_R1");
    ui("CFW_BT_Hold");
    CHECK_STR(fake_device_title(), "Headphones");
    ui("CFW_BT_DevForget");
    fake_run(2000);
    CHECK(fake_module.paired_count == 1);
    CHECK_STR(fake_row_name(0), "Speaker"); /* the row below moved up */
    CHECK(fake_row_visible(0));
    CHECK(!fake_row_visible(1));
}

static void test_hold_opens_forget_for_rested_row(void)
{
    paired("112233445566", "Headphones");
    paired("665544332211", "Speaker");
    power_on();
    ui("CFW_BT_Devices_Open");
    ui("CFW_BT_R2"); /* the cursor rests on Speaker */
    ui("CFW_BT_Hold");
    CHECK(fake_controller_events() == 1); /* the page opens */
    CHECK_STR(fake_last_controller_event(), "controller.CFW_BT_Device");
    CHECK_STR(fake_device_title(), "Speaker");
    CHECK(fake_devforget_label() == 0); /* Forget This Device */
    ui("CFW_BT_DevBack"); /* Menu */
    fake_run(200);
    CHECK(fake_module.paired_count == 2);
    CHECK(fake_sent_prefix("AT+A2DPCONN") == 0);
    ui("CFW_BT_R2");
    ui("CFW_BT_Hold");
    ui("CFW_BT_DevForget");
    fake_run(2000);
    CHECK(fake_sent("AT+PLIST=665544332211") == 1);
    CHECK_STR(fake_row_name(0), "Headphones");
    CHECK(!fake_row_visible(1));
}

/* If releasing the held Select also chooses the row, that is no connect. */
static void test_hold_release_does_not_connect(void)
{
    paired("112233445566", "Headphones");
    power_on();
    ui("CFW_BT_Devices_Open");
    ui("CFW_BT_R1");
    ui("CFW_BT_Hold");
    ui("CFW_BT_Device1"); /* the release */
    fake_run(200);
    CHECK(fake_sent_prefix("AT+A2DPCONN") == 0);
    CHECK_STR(fake_row_name(0), "Headphones");
    ui("CFW_BT_DevBack"); /* Menu */
    ui("CFW_BT_Device1"); /* a real select */
    REQUIRE(fake_run_until(streaming, LONG) >= 0);
    CHECK(fake_sent("AT+A2DPCONN=112233445566") == 1);
}

/* Without a stray release, leaving the Device page (Menu) leaves
 * the next select a connect. */
static void test_select_after_hold_page_connects(void)
{
    paired("112233445566", "Headphones");
    power_on();
    ui("CFW_BT_Devices_Open");
    ui("CFW_BT_Hold");
    ui("CFW_BT_DevBack"); /* Menu */
    ui("CFW_BT_Device1");
    REQUIRE(fake_run_until(streaming, LONG) >= 0);
    CHECK(fake_sent("AT+A2DPCONN=112233445566") == 1);
}

/* A hold on Search, or back from Search before the cursor rested on a
 * device, opens nothing; a select then still connects. */
static void test_hold_on_search_row_opens_nothing(void)
{
    paired("112233445566", "Headphones");
    power_on();
    ui("CFW_BT_Devices_Open");
    ui("CFW_BT_R7"); /* Search, below the six device rows */
    ui("CFW_BT_Hold");
    CHECK(fake_controller_events() == 0);
    ui("CFW_BT_R1");
    ui("CFW_BT_Hold");
    CHECK(fake_controller_events() == 1);
    CHECK_STR(fake_device_title(), "Headphones");
    ui("CFW_BT_DevBack"); /* Menu */
    ui("CFW_BT_Search_Open");
    fake_run(100);
    ui("CFW_BT_Hold"); /* back on Devices, the cursor on Search */
    CHECK(fake_controller_events() == 1);
    ui("CFW_BT_Device1");
    REQUIRE(fake_run_until(streaming, LONG) >= 0);
    CHECK(fake_sent("AT+A2DPCONN=112233445566") == 1);
}

static void test_select_toggles_connection(void)
{
    paired("112233445566", "Headphones");
    connect_first();
    CHECK_STR(fake_row_name(0), "Headphones (Connected)");
    ui("CFW_BT_Device1");
    fake_run(200);
    CHECK(fake_sent("AT+A2DPDISC") == 1);
    CHECK_STR(fake_row_name(0), "Headphones");
    ui("CFW_BT_Device1");
    REQUIRE(fake_run_until(streaming, LONG) >= 0);
    CHECK(fake_sent("AT+A2DPCONN=112233445566") == 2);
}

static void test_reopening_devices_keeps_linked_device(void)
{
    paired("112233445566", "Headphones");
    connect_first();
    ui("CFW_BT_Devices_Open");
    CHECK(fake_row_visible(0));
    CHECK_STR(fake_row_name(0), "Headphones (Connected)");
}

static void test_nameless_device_shows_formatted_mac(void)
{
    paired("112233445566", "");
    power_on();
    ui("CFW_BT_Devices_Open");
    CHECK_STR(fake_row_name(0), "11:22:33:44:55:66");
    ui("CFW_BT_Hold"); /* the cursor starts on the first row */
    CHECK_STR(fake_device_title(), "11:22:33:44:55:66");
}

static void test_rows_survive_power_off_and_wake(void)
{
    paired("112233445566", "Headphones");
    nearby("000000000001", "Other");
    power_on();
    ui("CFW_BT_Devices_Open");
    search();
    fake_power_mode = 1;
    fake_run(100);
    REQUIRE(!worker_on());
    fake_power_mode = 4;
    REQUIRE(fake_run_until(worker_on, LONG) >= 0); /* the label is frozen while asleep */
    fake_run(20);
    CHECK(fake_row_hides() == 0);
    CHECK(fake_row_visible(0) && fake_found_visible(0));
}

#ifdef CFW_DEBUG_UI
/* --- Bluetooth > Log (debug builds) ---------------------------------------- */

static void test_log_shows_connect_traffic(void)
{
    paired("112233445566", "Headphones");
    connect_first();
    static char page[CFW_BT_LOG_BYTES + 1];
    cfw_bt_log_dump(page);
    page[CFW_BT_LOG_BYTES] = 0;
    if (getenv("DUMP"))
        fprintf(stderr, "%s\n", page);
    /* '=' shows as ':' (the page font has no '='); "SSSS.s " stamps; a long
     * entry wraps onto a row indented by two spaces. */
    CHECK(strstr(page, " AT+A2DPCONN:1122") != 0);
    CHECK(strstr(page, "\n  33445566") != 0);
    CHECK(strstr(page, "+A2DPSTAT:3") != 0 || strstr(page, "+A2DPSTAT:5") != 0);
    /* Newest first: the stream state after the connect command. */
    CHECK(strstr(page, "+A2DPSTAT:5") < strstr(page, " AT+A2DPCONN:1122"));
    CHECK(cfw_bt_debug_clipped == 0);
}
#endif

static void test_pair_request_from_connect_target_accepted(void)
{
    nearby("FCB3BC8BC4D6", "Laptop");
    power_on();
    ui("CFW_BT_Devices_Open");
    search();
    ui("CFW_BT_Found1"); /* connects */
    fake_run(20); /* AT+A2DPCONN sent: link_mac is the laptop */
    fake_module_say("+PAIRREQ=499028,fcb3bc8bc4d6"); /* case differs: still ours */
    fake_run(2000);
    CHECK(fake_sent("AT+CFM=fcb3bc8bc4d6,1") == 1);
    CHECK(fake_module.pair_accepted == 1);
}

static void test_pair_request_from_stranger_refused(void)
{
    power_on();
    fake_clear_sent();
    fake_module_say("+PAIRREQ=499028,FCB3BC8BC4D6");
    fake_run(2000);
    CHECK(fake_sent("AT+CFM=FCB3BC8BC4D6,0") == 1);
    CHECK(fake_module.pair_accepted == 0 && fake_module.pair_refused == 1);
}

static void test_class_of_device_set_once(void)
{
    power_on();
    CHECK(fake_sent("AT+COD=20041C") == 1);
    CHECK_STR(fake_module.cod, "20041C");
    ui("CFW_BT_Power_Toggle");
    REQUIRE(fake_run_until(power_is_off, LONG) >= 0);
    fake_clear_sent();
    power_on();
    CHECK(fake_sent("AT+COD") == 1);
    CHECK(fake_sent_prefix("AT+COD=") == 0);
}

static void test_name_follow_tried_once(void)
{
    snprintf(fake_module.name, sizeof(fake_module.name), "Old iPod");
    fake_module.name_refuse = 1; /* every AT+NAME= -> ERR002 */
    power_on(); /* no database yet */
    set_ipod_name();
    ui("CFW_BT_Open");
    fake_run(2000);
    ui("CFW_BT_Open");
    ui("CFW_BT_Devices_Open");
    fake_run(2000);
    CHECK(fake_sent_prefix("AT+NAME=" IPOD_NAME) == 2); /* one try: ",0" then the plain form */
}

static void test_menu_action_clears_stuck_disk_mode(void)
{
    power_on();
    fake_disk_mode = 0x44534b31u; /* set, and the hooked exit never ran */
    fake_run(200);
    ui("CFW_BT_Open");
    CHECK(fake_disk_mode == 0);
}

/* --- disk mode (F11) ------------------------------------------------------ */

#define DISK_MODE_ACTIVE 0x44534b31u /* CFW_DISK_MODE_ACTIVE */

static void test_disk_mode_leaves_uart_alone(void)
{
    paired("112233445566", "Headphones");
    connect_first();
    fake_clear_sent();
    fake_disk_mode = DISK_MODE_ACTIVE;
    fake_run(20000); /* several link-poll periods */
    CHECK(fake_sent_prefix("AT") == 0);
    CHECK_STR(fake_status(), "Disk mode");
    /* No menu action here: the disk-mode screen has no menu, and any
     * Bluetooth action ends disk mode (menu_action_clears_stuck_disk_mode). */
}

static void test_disk_mode_exit_rereads_link(void)
{
    paired("112233445566", "Headphones");
    connect_first();
    fake_disk_mode = DISK_MODE_ACTIVE;
    fake_run(200);
    /* The module's link lines during disk mode are lost (FIFO overrun):
     * reset what the worker knows, as a lost +A2DPDEV would. */
    fake_clear_sent();
    fake_disk_mode = 0;
    fake_run(2000);
    CHECK(fake_sent("AT+A2DPINFO") == 1);
    CHECK(fake_sent("AT+PLIST") == 1);
    fake_run(20);
    CHECK_STR(fake_power_value(), "On"); /* the row: On (Connected squeezes its title); the panel names the device */
    CHECK(!strncmp(fake_panel_value(), "Headphones", 10));
}

static void test_forget_all_empties_list(void)
{
    paired("112233445566", "Headphones");
    power_on();
    ui("CFW_BT_Devices_Open");
    ui("CFW_BT_ForgetAll");
    fake_run(2000);
    CHECK(fake_sent("AT+PLIST=0") == 1);
    CHECK(fake_module.paired_count == 0);
    CHECK(!fake_row_visible(0));
}

/* --- Bluetooth screen rows ------------------------------------------------- */

static int menus_visible(void) { return fake_menu_visible(0) && fake_menu_visible(1); }

static void test_menus_hidden_until_on(void)
{
    ui("CFW_BT_Open");
    CHECK(!fake_menu_visible(0) && !fake_menu_visible(1));
    power_on();
    CHECK(menus_visible());
    ui("CFW_BT_Power_Toggle");
    REQUIRE(fake_run_until(power_is_off, LONG) >= 0);
    CHECK(!fake_menu_visible(0) && !fake_menu_visible(1));
}

static void test_menus_hidden_when_missing(void)
{
    fake_module.present = 0;
    ui("CFW_BT_Open");
    ui("CFW_BT_Power_Toggle");
    fake_run(LONG);
    CHECK_STR(fake_power_value(), "Not Found");
    CHECK(!fake_menu_visible(0) && !fake_menu_visible(1));
}

static void test_menus_hidden_while_asleep_and_back(void)
{
    /* No UI refresh while asleep (screen off; refresh may wake the iPod), so
     * the rows only need to be right once it's awake and BT is back. */
    power_on();
    fake_power_mode = 1;
    fake_run(100);
    REQUIRE(!worker_on());
    fake_power_mode = 4;
    REQUIRE(fake_run_until(worker_on, LONG) >= 0);
    fake_run(20);
    CHECK(menus_visible());
}

/* --- Debug page ------------------------------------------------------------ */

static void test_debug_lines_fit(void)
{
    paired("112233445566", "A very long headphone name");
    connect_first();
    fake_module_say("+A2DPSTAT=3 and a reply far longer than one Debug line");
    fake_run(10);
    char dump[CFW_BT_DEBUG_BYTES + 1] = {0};
    cfw_bt_debug_clipped = 0;
    cfw_bt_debug_dump(dump);
    CHECK(cfw_bt_debug_clipped == 0); /* no fixed-width field cut off */
    if (getenv("DUMP"))
        fputs(dump, stderr);
    int lines = 1, col = 0;
    for (const char *p = dump; *p; p++) {
        if (*p == '\n') {
            lines++;
            col = 0;
        } else {
            CHECK(++col <= CFW_BT_DEBUG_COLS);
        }
    }
    CHECK(lines <= CFW_BT_DEBUG_LINES);
}

/* --- runner ------------------------------------------------------------------ */

#define T(name) { #name, test_##name }
static const struct { const char *name; void (*run)(void); } tests[] = {
    T(power_on_reaches_on),
    T(missing_module_reports_missing),
    T(factory_profile_rewritten_to_320),
    T(profile_without_bits_writes_320),
    T(profile_refused_does_not_wait_for_restart),
    T(name_written_once_with_suffix_off),
    T(name_falls_back_without_suffix_arg),
    T(name_toggle_switches_to_ipod_name_and_back),
    T(name_toggle_without_database_does_nothing),
    T(name_toggle_needs_bluetooth_on),
    T(renamed_ipod_followed_at_power_on),
    T(renamed_ipod_followed_on_menu_open),
    T(classic_name_not_replaced_by_ipod_name),
    T(not_discoverable),
    T(pair_already_off_not_rewritten),
    T(pair_unreadable_is_written),
    T(settings_stored_after_first_power_on),
    T(nothing_stored_without_record),
    T(missing_module_stores_nothing_new),
    T(toggles_and_power_are_stored),
    T(unchanged_settings_leave_record_clean),
    T(stored_off_keeps_bluetooth_off_at_boot),
    T(stored_off_turns_running_module_off),
    T(stored_on_brings_bluetooth_up_at_boot),
    T(stored_settings_written_to_module),
    T(matching_module_not_written),
    T(stored_on_survives_missing_module_at_boot),
    T(power_off_just_before_sleep_is_kept),
    T(connect_streams_and_names_row),
    T(missed_link_line_heals),
    T(resume_on_reconnect_after_drop),
    T(drop_while_paused_does_not_resume),
    T(drop_while_playing_resumes),
    T(drop_with_no_player_does_not_resume),
    T(resume_skipped_when_stopped),
    T(no_resume_after_user_power_off),
    T(link_drop_pauses_once),
    T(drop_to_connecting_pauses),
    T(headset_pause_state_is_not_a_drop),
    T(failed_connect_does_not_pause),
    T(disconnect_pauses),
    T(power_off_while_linked_pauses_once),
    T(headset_buttons),
    T(reconnect_to_paired_device),
    T(sleep_and_wake_restores_on),
    T(panel_state_repaints),
    T(panel_notify_waits_for_model),
    T(signal_glyph_replaces_connected),
    T(zero_bars_keeps_connected),
    T(switch_drops_old_link_first),
    T(switch_fails_when_old_link_stays),
    T(panel_signal_while_previewed),
    T(panel_signal_ends_on_other_action),
    T(statusbar_follows_power_and_link),
    T(statusbar_missing_is_crossed),
    T(statusbar_waits_for_provider),
    T(light_sleep_keeps_link),
    T(no_ui_refresh_while_asleep),
    T(dock_ignores_teardown_keys),
    T(power_down_mid_exchange_stops_uart),
    T(stuck_rx_keeps_ticking),
    T(sleep_with_bluetooth_off_stays_off),
    T(dock_accessory_holds_and_releases),
    T(headphones_hold_override_and_release),
    T(dock_race_leaves_iap_port_alone),
    T(dock_during_scan_holds_at_once),
    T(module_at_9600_is_not_found),
    T(headset_volume_moves_ipod),
    T(absvol_echo_is_not_a_press),
    T(headset_volume_needs_link),
    T(dock_present_at_start_never_opens_uart),
    T(sleep_while_docked_keeps_dock_status),
    T(start_up_check_adopts_running_module),
    T(resync_picks_up_module_after_slow_boot),
    T(resync_gives_up_without_module),
    T(cold_boot_in_power_mode_1_waits_for_running),
    T(boot_into_disk_mode_waits_for_browser),
    T(boot_check_waits_for_disk_mode_end),
    T(ui_link_from_status_bar),
    T(dock_during_wake_settle_keeps_port_closed),
    T(cold_boot_autoconn_on_brings_up_bt),
    T(cold_boot_autoconn_off_stays_off),
    T(paired_devices_listed),
    T(search_page_lists_found_devices),
    T(search_lists_only_audio_sinks),
    T(search_again_replaces_results),
    T(search_with_nothing_found),
    T(connect_from_search_lists_on_devices),
    T(connect_during_search_waits_for_scan_end),
    T(connect_keeps_distance_from_scan_end),
    T(repeat_taps_connect_once),
    T(last_tap_wins_before_connect_goes_out),
    T(taps_wait_while_paging),
    T(failed_connect_marks_device_row),
    T(standby_on_the_way_is_not_a_failure),
    T(repaired_device_page_reads_forget),
    T(new_search_clears_failed_mark),
    T(power_off_ends_connect),
    T(switch_device_from_search),
    T(switch_without_drop_settles_on_a2dpdev),
    T(search_repeats_while_open),
    T(user_disconnect_does_not_resume),
    T(volume_waits_for_avrcp),
    T(link_keeps_headset_volume),
    T(wired_volume_returns_after_link),
    T(headset_volume_asked_when_silent),
    T(headset_volume_not_asked_when_told),
    T(module_reconnect_stopped),
    T(module_reconnect_stopped_for_search),
    T(reopening_devices_drops_search_results),
    T(forget_removes_row_at_once),
    T(hold_opens_forget_for_rested_row),
    T(hold_release_does_not_connect),
    T(select_after_hold_page_connects),
    T(hold_on_search_row_opens_nothing),
    T(select_toggles_connection),
    T(reopening_devices_keeps_linked_device),
    T(nameless_device_shows_formatted_mac),
    T(rows_survive_power_off_and_wake),
#ifdef CFW_DEBUG_UI
    T(log_shows_connect_traffic),
#endif
    T(pair_request_from_connect_target_accepted),
    T(pair_request_from_stranger_refused),
    T(class_of_device_set_once),
    T(name_follow_tried_once),
    T(menu_action_clears_stuck_disk_mode),
    T(disk_mode_leaves_uart_alone),
    T(disk_mode_exit_rereads_link),
    T(forget_all_empties_list),
    T(menus_hidden_until_on),
    T(menus_hidden_when_missing),
    T(menus_hidden_while_asleep_and_back),
    T(debug_lines_fit),
};
enum { TEST_COUNT = sizeof(tests) / sizeof(tests[0]) };

static int run_one(int i)
{
    fake_reset();
    tests[i].run();
    return failures ? 1 : 0;
}

int main(int argc, char **argv)
{
    if (argc == 2 && !strcmp(argv[1], "--list")) {
        for (int i = 0; i < TEST_COUNT; i++)
            puts(tests[i].name);
        return 0;
    }
    if (argc == 2) {
        for (int i = 0; i < TEST_COUNT; i++) {
            if (!strcmp(argv[1], tests[i].name))
                return run_one(i);
        }
        fprintf(stderr, "no test %s\n", argv[1]);
        return 2;
    }
    int failed = 0;
    for (int i = 0; i < TEST_COUNT; i++) {
        fflush(stdout);
        pid_t pid = fork();
        if (!pid)
            _exit(run_one(i));
        int status = 0;
        waitpid(pid, &status, 0);
        int ok = WIFEXITED(status) && WEXITSTATUS(status) == 0;
        printf("%s %s\n", ok ? "ok  " : "FAIL", tests[i].name);
        failed += !ok;
    }
    printf("%d/%d passed\n", TEST_COUNT - failed, TEST_COUNT);
    return failed != 0;
}
