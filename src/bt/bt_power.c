/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Sleep and dock-accessory holds, disk mode. */

#include "bt_internal.h"
#include "bt_uart.h"
#include "osos.h"
#include "extra.h" /* CFW_DISK_MODE_ADDR */

/* Three things take UART0 and the radio away from us; while any holds,
 * Bluetooth is off and the worker ignores requests that would reopen the
 * port. The first hold turns the radio off and releases UART0; the last
 * release checks the module and restores the state the user left it in
 * (SYNC_ON / SYNC_OFF). All are polled from the worker loop (no patch).
 *
 * HOLD_SLEEP, iPod sleep / power-off: OSOS sets the
 * power-mode byte to 1 or 2 and switches the dock 3.3 V rail off about
 * 100 ms later, so the module may lose power with it.
 *
 * HOLD_DOCK, a dock accessory: the accessory task samples the pin-21 ID
 * resistor into OSOS_ACCESSORY_ID (100 = none; our module has no resistor)
 * and only opens UART0 for iAP on a later event, so the radio can still be
 * turned off cleanly first. After the accessory leaves, iAP closes the port
 * on its own event; DOCK_SETTLE_MS gives it time before we reopen it.
 *
 * HOLD_HEADPHONES, a wired plug in the jack (OSOS_HEADPHONE_GPIO, read for
 * HEADPHONE_STABLE_MS before it counts: a plug going in bounces): the radio
 * off as for a dock, but the rail stays up and nobody else wants UART0, so
 * we just close it, and the release needs no settle. Power tapped while it
 * is the only hold wins until the plug comes out (cfw_bt_headphones_override). */
enum {
    POWER_MODE_SLEEP = 1,  /* code 7 */
    POWER_MODE_OFF = 2,    /* code 8 */
    /* Code 5: light sleep (hold Play). Not a hold: the dock
     * rail stays on, and any module traffic after it (BTEN=0 or A2DPDISC
     * link-drop lines, a headset key) wakes the iPod again (device,
     * 2026-10-28). So the link stays up through it, a headset Play wakes
     * the iPod and resumes, and deep sleep / power-off end the link. */
    POWER_MODE_LIGHT = 3,
    ACCESSORY_NONE = 100,
    HOLD_SLEEP = 1,
    HOLD_DOCK = 2,
    HOLD_BOOT = 4,         /* OSOS still starting (hold_at_start) */
    HOLD_HEADPHONES = 8,
    HEADPHONE_STABLE_MS = 200,
    HOLD_REPLY_MS = 20,    /* don't hold the shutdown for a full reply */
    /* After BTEN=0 the module reports the link going down; hand the port
     * over once it has been quiet this long (or after HOLD_QUIET_MAX), so
     * its lines don't land in iAP's first exchange with the accessory. */
    HOLD_QUIET_TICKS = 5,
    HOLD_QUIET_MAX = 100,
    WAKE_SETTLE_MS = 1000, /* rail back up: give the module time to boot */
    DOCK_SETTLE_MS = 3000,
};

struct bt_holds pm;

static struct {
    uint8_t in;                        /* debounced: a plug is in */
    uint8_t sample;                    /* last read of the pin */
    uint8_t override;                  /* Power tapped for this plug */
    volatile uint8_t override_request; /* UI task -> worker */
    uint32_t since;                    /* when sample last changed */
} jack;

int8_t power_mode(void)
{
    return *(volatile int8_t *)OSOS_POWER_MODE;
}

static int power_mode_down(int8_t mode)
{
    return mode == POWER_MODE_SLEEP || mode == POWER_MODE_OFF;
}

static void set_held_status(void)
{
    set_status(pm.held & HOLD_DOCK       ? "Off (dock accessory)" :
               pm.held & HOLD_SLEEP      ? "Off (iPod asleep)" :
               pm.held & HOLD_HEADPHONES ? "Off (headphones)" : "Off (iPod starting)");
}

/* Set while hold() runs: tick() calls dock_check_early, and hold() waits. */
static uint8_t in_hold;

/* Dock hold: reads the module's lines until HOLD_QUIET_TICKS pass without
 * one, at most HOLD_QUIET_MAX ticks, or iAP opens the port meanwhile. */
static void drain_until_quiet(void)
{
    unsigned quiet = 0;
    for (unsigned i = 0; i < HOLD_QUIET_MAX && quiet < HOLD_QUIET_TICKS; i++) {
        if (cfw_bt_uart_taken())
            return;
        quiet++;
        while (line_pump()) {
            handle_unsolicited(bt.line);
            line_reset();
            quiet = 0;
        }
        tick();
    }
}

/* BTEN=0, then the reply and the link-drop lines that follow it. */
static void radio_off(void)
{
    line_reset();
    at_send("+BTEN=0");
    wait_response(HOLD_REPLY_MS);
    drain_until_quiet();
}

void hold(uint8_t reason)
{
    if (pm.held & reason)
        return;
    log_event("hold", reason, pm.held);
    in_hold = 1;
    if (reason == HOLD_SLEEP)
        pm.sleeps++;
    keys_muted = 1;
    if (reason == HOLD_SLEEP)
        refresh_paused = 1; /* the screen is off; a dock keeps it on */
    if (!pm.held) {
        /* With the settings stored on the iPod the release check follows
         * Power's last choice as it stands then (sync_sequence), also one
         * made while held; otherwise what Bluetooth was doing now. */
        pm.intent = prefs_valid() ? SYNC_FOLLOW
                    : bt.power_state == POWER_ON || bt.power_state == POWER_STARTING
                        ? SYNC_ON
                    : bt.power_state == POWER_CHECKING ? SYNC_FOLLOW : SYNC_OFF;
        step("hold", reason);
        bt.a2dp = 0; /* the link drop this causes is not a reason to pause */
        if (cfw_bt_uart_is_open()) {
            /* A dock wants the port back: radio off, short wait, unless
             * iAP has opened it already (then BTEN=0 would go to the
             * accessory; the module stays on until the rail drops or the
             * dock leaves). Headphones: the radio off the same way, and the
             * port is ours to close. Deep sleep / power-off: OSOS is already
             * powering down and the dock rail cut turns the module off, so no
             * UART traffic at all. */
            if (reason == HOLD_DOCK) {
                if (cfw_bt_uart_taken()) {
                    log_line("# ", "dock: iAP first");
                } else {
                    radio_off();
                    log_line("# ", "dock: radio off");
                }
                cfw_bt_uart_hand_to_iap();
            } else if (reason == HOLD_HEADPHONES) {
                if (!cfw_bt_uart_taken()) {
                    radio_off();
                    log_line("# ", "headphones: radio off");
                }
                cfw_bt_uart_close();
            } else {
                cfw_bt_uart_close(); /* pins and clock gate back to OSOS */
            }
        }
        bt.a2dp = 0;
        bt.routed = 0;
        bt.route_needed = 0;
        bt.autoconn_needed = 0;
        bt.link_mac[0] = 0;
        set_power(POWER_OFF);
        set_search(SEARCH_DISABLED);
    }
    pm.held |= reason;
    set_held_status();
    in_hold = 0;
}

/* tick(): a dock accessory takes effect within a tick, also in the middle
 * of a sequence (a reply wait, a 15 s scan). iAP opens the port soon after
 * the ID changes; waiting for the main loop let it win the race, and the
 * module, never told BTEN=0, kept talking on the line it shares with the
 * accessory (device, 2026-11-01: a hotplugged dock sometimes not working).
 * The waits end once a hold is in place (bt.c), and hold_check keeps the
 * Off state the cut-short sequence may overwrite. */
void dock_check_early(void)
{
#if !defined(CFW_BT_DEMO)
    if (!in_hold && !(pm.held & HOLD_DOCK) &&
        *(volatile int8_t *)OSOS_ACCESSORY_ID != ACCESSORY_NONE)
        hold(HOLD_DOCK);
#endif
}

void release(uint8_t reason)
{
    if (!(pm.held & reason))
        return;
    pm.held &= (uint8_t)~reason;
    log_event("release", reason, pm.held);
    if (pm.held) {
        if (reason == HOLD_SLEEP)
            refresh_paused = 0; /* awake again, still docked: UI live */
        set_held_status();
        return;
    }
    if (reason == HOLD_HEADPHONES && jack.override) {
        /* Power tapped: its own request turns Bluetooth on. */
        keys_muted = 0;
        refresh_paused = 0;
        return;
    }
    set_power(POWER_CHECKING);
    set_status("Checking module");
    step("release", reason);
    uint32_t settle = reason == HOLD_DOCK       ? DOCK_SETTLE_MS :
                      reason == HOLD_HEADPHONES ? 0 : WAKE_SETTLE_MS;
    for (uint32_t start = clock_ms(); clock_ms() - start < settle && !pm.held;)
        tick();
    /* A dock can arrive during the settle (tick() holds at once): then the
     * check must not reopen UART0 under iAP. Its own release runs it. */
    if (pm.held) {
        set_held_status();
        return;
    }
    sync_sequence((enum sync_intent)pm.intent);
    keys_muted = 0;
    refresh_paused = 0;
    log_event("released", bt.power_state, bt.a2dp);
}

static volatile uint32_t resync_ms;
static volatile uint8_t resync_tries;

/* If we're parked at Off because the first sync missed the module, try again
 * every RESYNC_INTERVAL_MS until it answers or we hit RESYNC_MAX_TRIES. */
void resync_check(void)
{
    if (bt.power_state != POWER_OFF || pm.held || dbg.answered)
        return;
    if (resync_tries >= RESYNC_MAX_TRIES)
        return;
    uint32_t now = clock_ms();
    if (now - resync_ms < RESYNC_INTERVAL_MS)
        return;
    resync_ms = now;
    resync_tries++;
    request_set(REQ_SYNC);
}

/* Worker start. Until OSOS is up, Bluetooth waits (HOLD_BOOT): a cold boot
 * starts in power mode 1, where the UART counts as unusable (device,
 * 2026-11-01: the start-up probes went nowhere and used up the resyncs),
 * and the media browser (the database) may not exist yet. hold_check releases
 * it once the mode is up and the browser exists; the release runs the boot
 * check. Disk mode (a boot on USB) is kept out by the worker loop, which
 * does nothing else while it lasts (bt.c cfw_bt_task). */
#ifdef CFW_BT_LOGGING
/* Bluetooth > Log: "# <text> m:<power mode> b:<media browser>". */
static void log_boot(const char *text)
{
    char line[24];
    unsigned used = str_append(line, 0, sizeof(line), text);
    char tail[9];
    str_append(tail, 0, sizeof(tail), " m:? b:?");
    tail[3] = (char)('0' + (power_mode() & 7));
    tail[7] = osos_media_browser_ready() ? '1' : '0';
    str_append(line, used, sizeof(line), tail);
    log_line("# ", line);
}
#else
#define log_boot(text) ((void)0)
#endif

void hold_at_start(void)
{
    log_boot("task");
    pm.seen = power_mode(); /* only changes after this count */
    if (power_mode_down(pm.seen) || !osos_media_browser_ready()) {
        hold(HOLD_BOOT);
        pm.intent = SYNC_FOLLOW; /* the boot check: adopt the module's state */
        log_boot("hold boot");
    }
}

/* The jack, debounced; holds or releases HOLD_HEADPHONES. Power tapped while
 * it is the only hold (cfw_bt_headphones_override) lets this plug through
 * and asks for power on again: a request latched while held is dropped. */
static void headphone_check(void)
{
#if defined(OSOS_HEADPHONE_GPIO)
    uint8_t plugged = (*(volatile uint32_t *)OSOS_HEADPHONE_GPIO & OSOS_HEADPHONE_BIT) != 0;
#else
    uint8_t plugged = 0; /* no jack pin bound for this firmware: never held */
#endif
    uint32_t now = clock_ms();
    if (plugged != jack.sample) {
        jack.sample = plugged;
        jack.since = now;
    } else if (plugged != jack.in && now - jack.since >= HEADPHONE_STABLE_MS) {
        jack.in = plugged;
        log_event("headphones", plugged, LOG_NONE);
        if (!plugged)
            jack.override = 0; /* the next plug holds again */
    }
    if (jack.override_request) {
        jack.override_request = 0;
        if (jack.in && pm.held == HOLD_HEADPHONES) {
            jack.override = 1;
            request_set(REQ_POWER_ON);
        }
    }
    /* Off by the user's choice already: nothing to hold, and the Power row
     * keeps saying plain Off. */
    int wanted = !prefs_valid() || bt.want_on;
    if (jack.in && !jack.override && wanted)
        hold(HOLD_HEADPHONES);
    else
        release(HOLD_HEADPHONES);
}

void hold_check(void)
{
    int8_t mode = power_mode();
    if (mode != pm.seen) {
        log_event("mode", (uint8_t)pm.seen, (uint8_t)mode);
        pm.seen = mode;
        if (power_mode_down(mode))
            hold(HOLD_SLEEP);
        else
            release(HOLD_SLEEP);
    }
#if defined(CFW_BT_DEMO)
    /* The plugin's demo build (build.py --demo): the pretend module is not on
     * the dock connector, so a cable there holds nothing, and the workflow
     * runs with the iPod on its USB cable. */
    release(HOLD_DOCK);
#else
    if (*(volatile int8_t *)OSOS_ACCESSORY_ID != ACCESSORY_NONE)
        hold(HOLD_DOCK);
    else
        release(HOLD_DOCK);
#endif
    headphone_check();
    if ((pm.held & HOLD_BOOT) && !power_mode_down(mode) && osos_media_browser_ready()) {
        log_boot("release boot");
        release(HOLD_BOOT);
    }
    /* A sequence a hold cut short may have set its own end state. */
    if (pm.held &&
        (bt.power_state != POWER_OFF || bt.search_state != SEARCH_DISABLED)) {
        set_power(POWER_OFF);
        set_search(SEARCH_DISABLED);
        set_held_status();
    }
}

/* Disk mode (F11): the main payload's call-site shims (disk_mode.c) set the
 * word around DiskMode_Enter / DiskMode_Exit. USB mass storage starves this
 * task, so the polled RX FIFO would overrun and drop link lines; instead it
 * leaves the UART alone (the link stays up, nothing plays in disk mode
 * anyway) and on the way out drops whatever the FIFO kept, then asks the
 * module for the link and the paired list again. Returns 1 while in disk
 * mode. */
static uint8_t disk_mode_seen;

int disk_mode_check(void)
{
    int active = *(volatile uint32_t *)CFW_DISK_MODE_ADDR == CFW_DISK_MODE_ACTIVE;
    if (active == disk_mode_seen)
        return active;
    disk_mode_seen = (uint8_t)active;
    log_event("disk mode", (uint32_t)active, LOG_NONE);
    if (active) {
        step("disk mode", 0);
        set_status("Disk mode");
        return 1;
    }
    if (bt.power_state == POWER_ON && cfw_bt_uart_is_open()) {
        step("disk mode exit", 0);
        drain_for(SETTLE_MS);
        line_reset();
        info_sequence();
        plist_sequence();
        set_ready_status();
        step("ready", 0);
    }
    return 0;
}

/* UI thread: Power tapped while docked, and render(). */
int cfw_bt_docked(void)
{
    return (pm.held & HOLD_DOCK) != 0;
}

/* UI thread: render() (the Power row says why it is off). */
int cfw_bt_headphones_held(void)
{
    return (pm.held & HOLD_HEADPHONES) != 0;
}

/* UI thread: Power tapped; the worker acts on it only while the plug is the
 * one hold (headphone_check). */
void cfw_bt_headphones_override(void)
{
    jack.override_request = 1;
}

/* The worker's power_state (enum power_state); read by the host tests. */
int cfw_bt_power_state(void)
{
    return bt.power_state;
}

