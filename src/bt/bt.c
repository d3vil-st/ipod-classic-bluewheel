/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Bluetooth worker: talks to the FSC-BT1036 module over AT commands on the
 * dock UART0 (bt_uart.c). The UI thread records requests (bt_menu.c) and the
 * CFW BT task applies them so the Settings dispatcher never blocks on serial.
 * The other bt_*.c files are listed in bt_internal.h.
 * The user's settings (Bluetooth On/Off, Input, Enable BLE, Connect to Last
 * Device) are kept in one byte of OSOS's Preferences record (prefs_*, 2.0.4);
 * the module is configured to match them, each value read first. Until
 * something is stored (or on 1.1.2) they are read back from the module: the
 * radio state (AT+DEVSTAT), the audio input (AT+I2SCFG), the profile and
 * Connect to Last Device (AT+AUTOCONN). */

#include "bt_internal.h"
#include "bt_uart.h"
#include "irq.h"
#include "osos.h"
#include "extra.h" /* CFW_PREFS_ADDR */

struct bt_state bt;

struct bt_debug dbg = { .step = "idle", .last_devstat = -1, .last_profile = -1, .last_i2scfg = -1,
        .last_autoconn = -1 };

struct bt_volume vol = { .sent = -1, .headset = -1, .pending = -1, .wired = -1 };

/* Headset buttons (AVRCP target): the module reports +CTPLAY, +CTPAUSE,
 * +CTFWD, +CTBACK (seen on the device) and +CTSTOP (BT1035 guide). They are
 * pressed as OSOS's context-free `audio` keys, like an iAP audio accessory.
 * PLAY and PAUSE both toggle: the headset tracks play state on its own and
 * drifts after a click-wheel pause, so a press must always do something. */
static const struct remote_key {
    const char *event; /* after "+CT" */
    uint8_t key;
} remote_keys[] = {
    {"PLAY", 0x17},  /* audio.playpause */
    {"PAUSE", 0x17},
    {"FWD", 0x1a},   /* audio.next */
    {"BACK", 0x1b},  /* audio.prev: restarts the track after 3 s */
    {"STOP", 0x25},  /* audio.pause */
};
volatile uint16_t remote_presses;

/* Milliseconds since boot, from the SoC's free-running microsecond counter
 * (timer E count): OSOS's own delays read it as microseconds (2.0.4
 * Kernel_HasElapsedMs 0x07ff702c, set up at 0x083600b8, 12 MHz / 12). Real
 * time whatever the CPU clock, unlike dbg.heartbeat. The counter wraps every
 * ~71 minutes; each call carries the remainder, so callers must come at least
 * that often (the worker's loop does). Any task. */
uint32_t clock_ms(void)
{
    static uint32_t last_us, rest_us, ms;
    uint32_t flags = cfw_irq_save();
    uint32_t now = osos_usec();
    rest_us += now - last_us;
    last_us = now;
    ms += rest_us / 1000;
    rest_us %= 1000;
    cfw_irq_restore(flags);
    return ms;
}

void step(const char *name, unsigned attempt)
{
    dbg.step = name;
    dbg.attempt = (uint8_t)attempt;
}

/* Yields one scheduler tick between polls; how long that is varies with the
 * CPU clock, so the wait loops time out on clock_ms instead. */
void tick(void)
{
    dock_check_early();
    dbg.heartbeat++;
    refresh_check();
    osos_task_sleep(1);
}

/* The main loop's wait between passes (cfw_bt_uart_wait). Bytes from the
 * module (UART0 interrupt) and requests from the UI end it at once, so the
 * timeout only paces what the worker polls:
 * - linked: IDLE_LINKED_TICKS, the iPod volume (volume_forward);
 * - port open, receive buffered: IDLE_OPEN_TICKS, the link poll, power mode
 *   and dock checks;
 * - port open, receive polled (no UART0 interrupt bindings): 1 tick, or long
 *   replies overrun the 16-byte FIFO (1.4 ms at 115200);
 * - port closed (Off, Not Found, held for sleep or a dock): IDLE_CLOSED_TICKS.
 * An early wake counts as one tick: the waits paced by dbg.heartbeat (link
 * poll, the +SPKVOL echo window) only ever get longer. */
enum { IDLE_LINKED_TICKS = 5, IDLE_OPEN_TICKS = 25, IDLE_CLOSED_TICKS = 25 };

static void idle(void)
{
    uint32_t ticks = !cfw_bt_uart_is_open()      ? IDLE_CLOSED_TICKS :
                     !cfw_bt_uart_rx_buffered()  ? 1 :
                     bt.a2dp >= A2DP_CONNECTED   ? IDLE_LINKED_TICKS : IDLE_OPEN_TICKS;
    if (bt.requests)
        ticks = 1;
    dbg.idle_ticks = (uint8_t)ticks;
    refresh_check();
    dbg.heartbeat += cfw_bt_uart_wait(ticks) ? ticks : 1;
#ifdef CFW_BT_LOGGING
    static uint32_t spurious_logged;
    uint32_t spurious = cfw_bt_uart_stats.spurious;
    if (spurious != spurious_logged && (!spurious_logged || spurious - spurious_logged >= 1000)) {
        spurious_logged = spurious;
        log_event("spur", spurious, LOG_NONE);
    }
#endif
}

/* --- shared-state helpers ------------------------------------------------ */

void request_set(uint32_t bits)
{
    uint32_t flags = cfw_irq_save();
    bt.requests |= bits;
    cfw_irq_restore(flags);
    cfw_bt_uart_wake(); /* the worker handles it now, not after its wait */
}

static uint32_t request_latch(void)
{
    uint32_t flags = cfw_irq_save();
    uint32_t pending = bt.requests;
    bt.requests = 0;
    cfw_irq_restore(flags);
    return pending;
}

/* --- UART I/O helpers ---------------------------------------------------- */

/* False from the moment OSOS starts powering down (mode 1 sleep, 2 off) until
 * it is back up: no UART traffic then. bt_uart.c refuses too; checking here
 * also ends a long exchange early instead of retrying into the shutdown. */
static int uart_allowed(void)
{
    int8_t mode = *(volatile int8_t *)OSOS_POWER_MODE;
    return mode != 1 && mode != 2;
}

enum { UART_WRITE_MS = 500 }; /* TX FIFO stuck this long: give up on the byte */

static int uart_write_byte(uint8_t byte)
{
    uint32_t start = clock_ms();
    while (clock_ms() - start < UART_WRITE_MS) {
        if (!uart_allowed())
            return 0;
        if (cfw_bt_uart_write(byte))
            return 1;
        tick();
    }
    dbg.write_fails++; /* TX FIFO never drained: UART clock or pins are wrong */
    return 0;
}

static int uart_write_str(const char *text)
{
    while (*text) {
        if (!uart_write_byte((uint8_t)*text++))
            return 0;
    }
    return 1;
}

int at_send(const char *suffix)
{
    log_line("AT", suffix);
    return uart_write_str("AT") && uart_write_str(suffix) &&
           uart_write_byte('\r') && uart_write_byte('\n');
}

/* --- task-side state (bt_menu.c draws it) --------------------------------- */

void set_status(const char *text)
{
    uint32_t flags = cfw_irq_save();
    unsigned used = str_append(bt.status, 0, STATUS_LEN, "Status: ");
    str_append(bt.status, used, STATUS_LEN, text);
    cfw_irq_restore(flags);
}

/* Leaving On ends the user's connect and forgets a failed one. */
void set_power(enum power_state state)
{
    bt.power_state = (uint8_t)state;
    if (state != POWER_ON) {
        uint32_t flags = cfw_irq_save();
        bt.connect_mac[0] = 0;
        bt.connect_sent = 0;
        bt.failed_mac[0] = 0;
        cfw_irq_restore(flags);
    }
}

void set_search(enum search_state state)
{
    bt.search_state = (uint8_t)state;
}

/* --- line parser --------------------------------------------------------- */

#ifdef CFW_BT_COMPANION
/* Bytes of the line so far, also those LINE_LEN dropped (companion). */
static unsigned line_raw;

/* Inside the data of a +GATTDATA=<len>,<data> line, by its length: a CR or
 * LF there is a phone's byte, not the end of the module's line. */
static int gatt_payload_open(void)
{
    static const char prefix[] = "+GATTDATA=";
    unsigned i = 0, declared = 0;
    for (; prefix[i]; i++) {
        if (i >= bt.line_len || bt.line[i] != prefix[i])
            return 0;
    }
    unsigned digits = i;
    while (i < bt.line_len && bt.line[i] >= '0' && bt.line[i] <= '9')
        declared = declared * 10 + (unsigned)(bt.line[i++] - '0');
    if (i == digits || i >= bt.line_len || bt.line[i] != ',')
        return 0;
    return line_raw - (i + 1) <= declared; /* line_raw counts the byte in hand */
}
#endif

void line_reset(void)
{
    bt.line_len = 0;
    bt.line[0] = 0;
#ifdef CFW_BT_COMPANION
    line_raw = 0;
#endif
}

/* Bytes one call may read: the RX FIFO holds 16, so only a UART whose status
 * reads back stuck gets near this. Then the caller sleeps a tick instead of
 * spinning here with the task's priority (a dead battery, 2026-10-28). */
enum { LINE_PUMP_BUDGET = 64 };

int line_pump(void)
{
    if (!uart_allowed())
        return 0;
    for (unsigned budget = LINE_PUMP_BUDGET; budget; budget--) {
        int byte = cfw_bt_uart_read();
        if (byte < 0)
            return 0;
#ifdef CFW_BT_COMPANION
        line_raw++;
        if ((byte == '\r' || byte == '\n') && gatt_payload_open()) {
            if (bt.line_len + 1 < LINE_LEN)
                bt.line[bt.line_len++] = (char)byte;
            continue;
        }
#endif
        if (byte == '\r')
            continue;
        if (byte == '\n') {
            bt.line[bt.line_len] = 0;
            dbg.lines++;
            str_append(dbg.last, 0, sizeof(dbg.last), bt.line);
            log_line("", bt.line);
            return 1;
        }
        if (bt.line_len + 1 < LINE_LEN)
            bt.line[bt.line_len++] = (char)byte;
    }
    return 0;
}

static int parse_decimal(const char **p, int *out)
{
    const char *s = *p;
    int sign = 1, value = 0, digits = 0;
    if (*s == '-') {
        sign = -1;
        s++;
    }
    while (*s >= '0' && *s <= '9') {
        value = value * 10 + (*s - '0');
        s++;
        digits++;
    }
    if (!digits)
        return 0;
    *p = s;
    *out = value * sign;
    return 1;
}

static int skip_comma(const char **p)
{
    if (**p != ',')
        return 0;
    (*p)++;
    return 1;
}

unsigned copy_field(char *dst, unsigned cap, const char **p, char stop)
{
    unsigned i = 0;
    const char *s = *p;
    while (*s && *s != stop && i + 1 < cap)
        dst[i++] = *s++;
    while (*s && *s != stop)
        s++;
    if (cap)
        dst[i] = 0;
    *p = s;
    return i;
}

/* Result fields are ',' separated, or 0xFF separated on firmware that keeps
 * commas inside device names (AT command set, AT+PLIST examples). */
char field_separator(const char *line)
{
    for (; *line; line++) {
        if ((uint8_t)*line == 0xff)
            return (char)0xff;
    }
    return ',';
}

/* Skips `count` fields and their separators; 0 if the line ends first. */
int skip_fields(const char **p, char sep, unsigned count)
{
    const char *s = *p;
    while (count--) {
        while (*s && *s != sep)
            s++;
        if (!*s)
            return 0;
        s++;
    }
    *p = s;
    return 1;
}

/* Copies a field without leading spaces. With `to_last`, the field runs to the
 * last separator on the line (a scan name may contain commas; the class of
 * device follows it); otherwise to the end of the line. */
void copy_tail(char *dst, unsigned cap, const char *p, char sep, int to_last)
{
    while (*p == ' ')
        p++;
    const char *end = p + str_len(p);
    if (to_last) {
        const char *last = 0;
        for (const char *s = p; *s; s++) {
            if (*s == sep)
                last = s;
        }
        if (last)
            end = last;
    }
    unsigned i = 0;
    while (p < end && i + 1 < cap)
        dst[i++] = *p++;
    dst[i] = 0;
}

/* Losing the link (out of range, headphones off, Disconnect, Power, module
 * gone) pauses like unplugging wired headphones. audio.pause does nothing
 * unless playing. `arm_resume` records that this pause came from a drop, so
 * the link coming back later presses play; drops from user actions (Power
 * off, Disconnect) leave the flag clear so no auto-resume happens. Callers
 * clear bt.a2dp afterwards; hold() clears it first, so going to sleep
 * doesn't press it. */
static volatile uint8_t resume_on_reconnect; /* paused on a drop; press play on link back */

/* Every key the worker injects (Bluetooth > Log "# key"). Where the audio
 * handlers are bound they run on the UI task instead (audio_key), so the
 * screen stays dark as with Mikey's clicks; the key press is the fallback. */
static void press_key(uint32_t key)
{
    log_event("key", key, LOG_NONE);
#if defined(OSOS_HANDLE_AUDIO_NEXT) && defined(OSOS_PLAYER_INSTANCE)
    if (post_key(key))
        return;
#endif
    osos_input_press(key);
}

#if defined(OSOS_HANDLE_AUDIO_NEXT) && defined(OSOS_PLAYER_INSTANCE)
/* UI task: what audio.<key> would do, without the key event. Play, pause
 * and play/pause call HandleAudioPlayPause only for loaded audio (it opens
 * Now Playing through the controller otherwise); a stopped queue or video
 * gets the key press, which lights the screen as it always did. */
void audio_key(uint32_t key)
{
    if (key == 0x1a || key == 0x1b) { /* audio.next / audio.prev */
        OSOS_CALL(key == 0x1a ? OSOS_HANDLE_AUDIO_NEXT : OSOS_HANDLE_AUDIO_PREVIOUS,
                  void (*)(void))();
        log_event("key run", key, LOG_NONE);
        return;
    }
    void *player = osos_player_peek();
    uint32_t state = player ? osos_player_state(player) : 0;
    int audio = state && ((uint32_t (*)(void *))osos_method(player, OSOS_PLAYER_VT_MEDIA_KIND))(
                             player) == 0;
    if (audio && (key == 0x17 || key == 0x24 || key == 0x25)) {
        /* playpause toggles; play only from paused, pause only from playing */
        if (key == 0x17 || (key == 0x24 && state == 2) || (key == 0x25 && state == 1))
            OSOS_CALL(OSOS_HANDLE_AUDIO_PLAYPAUSE, void (*)(void *))(0);
        log_event("key run", key, state);
        return;
    }
    log_event("key press", key, state);
    osos_input_press(key);
}
#endif

static void pause_if_linked(int arm_resume)
{
    if (bt.a2dp >= A2DP_CONNECTED) {
#ifdef OSOS_PLAYER_INSTANCE
        /* Resume only what the drop interrupted: armed while paused, the
         * reconnect after a module restart (Enable BLE, Audio Source) started
         * playback (device, 2026-11-04). The worker can read the byte; nobody
         * else pauses on a drop, so it still says playing here. No player
         * yet (nothing played since boot) is nothing to resume: armed, the
         * reconnect's audio.play started a random track (device,
         * 2026-11-12). */
        void *player = osos_player_peek();
        if (!player || osos_player_state(player) != 1)
            arm_resume = 0;
#endif
        press_key(0x25); /* audio.pause */
        if (arm_resume)
            resume_on_reconnect = 1;
    }
}

/* audio.play on a stopped queue starts playback from the library, so the
 * reconnect presses it only while something is loaded (not stopped). */
static void resume_if_armed(void)
{
    if (resume_on_reconnect) {
        resume_on_reconnect = 0;
#ifdef OSOS_PLAYER_INSTANCE
        void *player = osos_player_peek();
        if (!player || osos_player_state(player) == 0) {
            log_event("resume skipped", player ? 0 : 1, LOG_NONE);
            return;
        }
#endif
        press_key(0x24); /* audio.play */
    }
}

/* The user's connect (bt.connect_mac) is over once sent; a failed one marks
 * its row "Couldn't Connect". */
static void connect_done(int linked)
{
    uint32_t flags = cfw_irq_save();
    if (bt.connect_sent) {
        if (!linked)
            str_append(bt.failed_mac, 0, sizeof(bt.failed_mac), bt.connect_mac);
        bt.connect_mac[0] = 0;
        bt.connect_sent = 0;
        bt.connect_standby = 0;
    }
    cfw_irq_restore(flags);
}

/* Paging or pairing goes on: the user's connect gets its full CONNECT_MS
 * again and a standby before this no longer counts. */
static void connect_progress(void)
{
    if (bt.connect_sent) {
        bt.connect_ms = clock_ms();
        bt.connect_standby = 0;
    }
}

static void volume_link_check(void);

static void handle_a2dp_stat(const char *rest)
{
    int code;
    if (!parse_decimal(&rest, &code) || code < 0 || code > 5)
        return;
    uint8_t before = bt.a2dp;
    /* A dropped link pauses; resume-on-reconnect is armed only for a drop we
     * didn't ask for (out of range, headset off), not for our AT+A2DPDISC
     * (Disconnect, Forget): on the device a forgotten and re-paired headset
     * started playing (2026-11-03). */
    if (code < A2DP_CONNECTED) {
        bt.rssi_known = 0;
        pause_if_linked(!bt.user_drop);
        if (before >= A2DP_CONNECTED)
            bt.user_drop = 0;
    }
    bt.a2dp = (uint8_t)code;
    if (code >= A2DP_CONNECTED) {
        bt.user_drop = 0;
        resume_if_armed();
    }
    /* A new link: AVRCP comes up after it (+AVRCPSTAT=3). The iPod's level
     * is kept now, before a +SPKVOL of this link moves it. The module's own
     * paging is over. */
    if (code >= A2DP_CONNECTED && before < A2DP_CONNECTED) {
        bt.avrcp = 0;
        vol.refused = 0;
        volume_link_check();
        bt.module_page_ms = 0;
    } else if (code == A2DP_CONNECTING && !bt.connect_sent && !bt.module_page_ms) {
        bt.module_page_ms = clock_ms(); /* not ours: the module reconnecting */
    }
    /* A link coming up ends the user's connect; 2 is progress (paging,
     * pairing). Standby while not linked fails it only if nothing follows
     * (connect_check): on the device a connect showed "Couldn't Connect" and
     * then came up (2026-11-03), and the device must stay the connect target
     * meanwhile or its +PAIRREQ is refused. Standby from a link is the old
     * link dropping, and 4/5 are that link's play state. */
    if (code >= A2DP_CONNECTED && before < A2DP_CONNECTED) {
        connect_done(1);
    } else if (code == A2DP_CONNECTING) {
        connect_progress();
    } else if (code == A2DP_STANDBY && before < A2DP_CONNECTED && bt.connect_sent) {
        bt.connect_standby_ms = clock_ms();
        bt.connect_standby = 1;
    }
    switch (code) {
    case A2DP_STANDBY:
        bt.routed = 0;
        bt.link_mac[0] = 0;
        bt.info_asked = 0;
        set_status("Not connected");
        break;
    case A2DP_CONNECTING:
        bt.routed = 0;
        set_status("Connecting...");
        break;
    case A2DP_CONNECTED:
        /* The module reconnected on its own: find out to which device. */
        if (!bt.link_mac[0] && !bt.info_asked)
            bt.info_needed = 1;
        /* A device we connected to is bonded now; show it as paired. */
        for (unsigned i = 0; i < bt.device_count; i++) {
            if (bt.link_mac[0] && str_equal(bt.devices[i].mac, bt.link_mac))
                bt.devices[i].paired = 1;
        }
        /* Source mode only streams after AT+AUDROUTE=1; the task sends it. */
        if (!bt.routed)
            bt.route_needed = 1;
        set_status("Connected");
        break;
    case 4:
        set_status("Paused");
        break;
    case A2DP_STREAMING:
        set_status("Streaming");
        break;
    default:
        set_status("A2DP unsupported");
        break;
    }
}

/* +AVRCPSTAT=<n>: 3 and up, AVRCP is connected and absolute volume works:
 * a level refused before that goes out now. */
static void handle_avrcp_stat(const char *rest)
{
    int code;
    if (!parse_decimal(&rest, &code) || code < 0 || code > 9)
        return;
    if (code >= 3 && bt.avrcp < 3) {
        vol.resend = vol.refused;
        vol.refused = 0;
        vol.link_ms = clock_ms(); /* the headset's level is due from here */
    }
    bt.avrcp = (uint8_t)code;
}

static void handle_pair_request(const char *rest)
{
    /* +PAIRREQ=passkey,MAC{,name}. There is no UI to show the passkey, so
     * only the device we are connecting to (link_mac, set before
     * AT+A2DPCONN, or the user's connect_mac) is accepted; a request from
     * anyone else is refused, or any device knowing the module's address
     * could bond with it. */
    const char *p = rest;
    int passkey;
    char mac[MAC_HEX + 1];
    if (!parse_decimal(&p, &passkey) || !skip_comma(&p))
        return;
    copy_field(mac, sizeof(mac), &p, ',');
    (void)passkey;
    bt.pair_accept = (uint8_t)((bt.link_mac[0] && mac_equal(mac, bt.link_mac)) ||
                               (bt.connect_mac[0] && mac_equal(mac, bt.connect_mac)));
    if (bt.pair_accept)
        connect_progress();
    bt.pending_pair_accept = 1;
    str_append(bt.pair_mac, 0, sizeof(bt.pair_mac), mac);
}

/* `rest` follows "+CT"; the event name must end the line (trailing spaces ok). */
/* Set from hold() until release() has brought BT back: turning the radio
 * off can make the module report +CTPAUSE/+CTSTOP, which must not become a
 * key press on the way into sleep. */
volatile uint8_t keys_muted;

static void handle_remote_key(const char *rest)
{
    for (unsigned i = 0; i < sizeof(remote_keys) / sizeof(remote_keys[0]); i++) {
        if (!str_prefix(rest, remote_keys[i].event))
            continue;
        const char *tail = rest + str_len(remote_keys[i].event);
        while (*tail == ' ')
            tail++;
        if (*tail)
            continue;
        if (keys_muted)
            return;
        press_key(remote_keys[i].key);
        remote_presses++;
        return;
    }
}

/* Lines this long after an AT+ABSVOL are the module reporting our own
 * change back, not a headset button. */
enum { SPKVOL_ECHO_MS = 500, VOLUME_PENDING_MS = 1000 };

/* The iPod's level follows the link. Up: the level so far (wired headphones)
 * is kept, and the headset keeps its own (adopt): its +SPKVOL moves the iPod.
 * Down: the kept level is set again, on the UI task. Called where the link
 * comes up and on every pass of the worker loop, which sees every way a
 * link ends (drop, Power off, holds, a missing module). */
static void volume_link_check(void)
{
    uint8_t linked = bt.a2dp >= A2DP_CONNECTED;
    if (linked == vol.linked)
        return;
    vol.linked = linked;
    void *volume = osos_volume_peek();
    if (linked) {
        vol.wired = volume ? (int32_t)osos_volume_level(volume) : -1;
        vol.adopt = 1;
        vol.resend = 0;
        vol.reported = 0;
        vol.asked = 0;
        vol.headset = -1;
        vol.link_ms = clock_ms();
        log_event("vol wired", (uint32_t)vol.wired, LOG_NONE);
        return;
    }
    vol.pending = -1;
    if (vol.wired >= 0 && volume && osos_volume_level(volume) != (uint32_t)vol.wired) {
        log_event("vol restore", (uint32_t)vol.wired, LOG_NONE);
        post_volume((uint32_t)vol.wired);
    }
    vol.wired = -1;
}

/* +SPKVOL=<a2dp>,<hfp>: the headset's level, at the start of a link and on
 * its volume buttons. A speaker's presses
 * report its A2DP level in AT+SPKVOL's range 0..15 (device, 2026-11-01);
 * the HFP field doesn't move. The iPod follows: the level goes to the UI
 * task (Volume_Set fires the volume bar's listeners on the caller), unless
 * the iPod already shows it or the line answers our own AT+ABSVOL. The
 * headset is at that level already, so volume_forward doesn't send it back. */
static void handle_spkvol(const char *rest)
{
    int level;
    if (!parse_decimal(&rest, &level) || level < 0 || level > SPKVOL_MAX)
        return;
    vol.headset = (int8_t)level;
    if (bt.a2dp < A2DP_CONNECTED ||
        (vol.absvol_sent && clock_ms() - vol.absvol_ms < SPKVOL_ECHO_MS))
        return;
    vol.reported = 1;
    void *volume = osos_volume_peek();
    uint32_t max = volume ? osos_volume_max(volume) : 0;
    if (!max)
        return;
    uint32_t current = osos_volume_level(volume);
    if ((current * SPKVOL_MAX + max / 2) / max == (uint32_t)level)
        return;
    uint32_t target = ((uint32_t)level * max + SPKVOL_MAX / 2) / SPKVOL_MAX;
    vol.sent = (int16_t)((target * ABSVOL_MAX + max / 2) / max);
    vol.pending = (int32_t)target;
    vol.pending_ms = clock_ms();
    log_event("vol post", target, (uint32_t)level);
    if (!post_volume(target))
        vol.pending = -1; /* no UI task yet: volume_forward resyncs the headset */
}

#ifdef CFW_BT_COMPANION
/* The ble profile (Enable BLE on): the module's BLE GATT server (User Instructions 3.3:
 * service FFF0, the phone writes FFF2, the module notifies FFF1) as the
 * companion app's pipe. A write arrives as +GATTDATA=<len>,<data>; line_pump
 * reads it by that length, so a CR or LF in it stays data instead of ending
 * the line and passing the rest off as a module line. Replies queue here and
 * go out with AT+GATTSEND from the worker loop (gatt_service). Commands
 * (companion_ble.py):
 *   ?          link state: a2dp= avrcp= vol=<level>/<max> writes= drops= ms=
 *              bat=<0..100> pwr=<0 battery, 1 external, 2 charging, 3 charged>
 *              sig=<AT+RSSI> bars=<0..5> (the headphones' signal, once read)
 *              dev=<headphones' name, last: it may hold spaces; while linked>
 *   N?         player: N <state> <elapsed ms> <duration ms> <volume %> <index>
 *              <shuffle> <repeat>; state 0 stopped, 1 playing, 2 paused;
 *              shuffle 0 off, 1 songs, 2 albums; repeat 0 off, 1 one, 2 all
 *   M?         the track: T <title>, A <artist>, L <album> (read on the UI task)
 *   K <key>    pp, play, pause, next, prev (OSOS audio keys, as the headset's)
 *   V <0..100> volume (UI task; the headphones follow through AT+ABSVOL)
 *   S <ms>     seek (UI task)
 *   SH <0..2>  shuffle, RP <0..2> repeat (UI task)
 * Anything else comes back as sent (printable ASCII, GATT_ECHO_MAX bytes).
 * Events (gatt_push_check): once the phone has written after connecting (so
 * it has subscribed to FFF1), the worker also sends an N line by itself when
 * the play state, track, shuffle, repeat or volume changes or the position
 * jumps, T/A/L after a track change, a "?" line when the link, battery or
 * headphones change, and N every PUSH_RESYNC_MS while playing. The phone asks
 * ?, N? and M? once when it connects; replies set what the events compare to.
 * Anyone in range can connect: test builds only. */
enum { GATT_ECHO_MAX = 100, GATT_REPLY_MAX = 176, GATT_REPLIES = 4, META_WAIT_MS = 2000 };
/* Back-to-back AT+GATTSENDs lost notifications: of "M?"'s T, A and L lines
 * (~10 ms apart) only T reached the phone (device, 2026-11-04), while single
 * replies spaced by a round trip all arrived. Keep this gap between sends
 * and try a refused one again. */
enum { GATT_SEND_GAP_MS = 80, GATT_SEND_TRIES = 3 };
static uint32_t gatt_sent_ms;
static char gatt_replies[GATT_REPLIES][GATT_REPLY_MAX + 1];
static uint8_t gatt_reply_head, gatt_reply_count;
/* Events: a phone wrote since it connected (+GATTSTAT resets it). */
enum { PUSH_CHECK_MS = 250, PUSH_STATUS_MS = 1000, PUSH_RESYNC_MS = 15000, PUSH_JUMP_MS = 1500 };
static uint8_t gatt_client;
static uint32_t push_check_ms, status_check_ms;
static uint8_t status_known; /* a "?" line went out: status_sent is its signature */
static uint32_t status_sent;
static uint16_t gatt_writes, gatt_drops, gatt_drops_logged;

static unsigned append_number(char *dst, unsigned used, unsigned cap, uint32_t value)
{
    char digits[10];
    unsigned n = 0;
    do {
        digits[n++] = (char)('0' + value % 10);
        value /= 10;
    } while (value);
    while (n && used + 1 < cap)
        dst[used++] = digits[--n];
    dst[used] = 0;
    return used;
}

static unsigned append_field(char *dst, unsigned used, const char *name, uint32_t value)
{
    used = str_append(dst, used, GATT_REPLY_MAX + 1, name);
    return append_number(dst, used, GATT_REPLY_MAX + 1, value);
}

/* The next free reply, or 0 when the queue is full (a drop). */
static char *gatt_reply_slot(void)
{
    if (gatt_reply_count == GATT_REPLIES) {
        gatt_drops++;
        return 0;
    }
    char *slot = gatt_replies[(gatt_reply_head + gatt_reply_count++) % GATT_REPLIES];
    slot[0] = 0;
    return slot;
}

#ifdef OSOS_PLAYER_INSTANCE
static void gatt_reply_text(const char *prefix, const char *text)
{
    char *slot = gatt_reply_slot();
    if (slot)
        str_append(slot, str_append(slot, 0, GATT_REPLY_MAX + 1, prefix), GATT_REPLY_MAX + 1,
                   text);
}

static uint8_t meta_waiting;
static uint32_t meta_asked_ms;

static const struct companion_key {
    const char *name;
    uint8_t key;
} companion_keys[] = {
    {"pp", 0x17},    /* audio.playpause */
    {"play", 0x24},  /* audio.play: also starts a stopped queue */
    {"pause", 0x25}, /* audio.pause */
    {"next", 0x1a},  /* audio.next */
    {"prev", 0x1b},  /* audio.prev: restarts the track after 3 s */
};

/* What an N line carries. */
struct player_view {
    uint32_t state, elapsed, duration, volume, index, shuffle, repeat;
};
static struct player_view player_sent; /* the last N line, events compare to it */
static uint32_t player_sent_ms;
static uint8_t player_known;

/* Getters only (the elapsed and remaining ones take the player lock). */
static void player_read(struct player_view *v)
{
    void *player = osos_player_peek();
    v->state = v->elapsed = v->duration = v->index = v->shuffle = v->repeat = 0;
    if (player) {
        v->state = osos_player_state(player);
        v->elapsed = osos_player_elapsed_ms(player);
        v->duration = v->elapsed + osos_player_remaining_ms(player);
        v->index = *(volatile uint32_t *)((uint8_t *)player + OSOS_PLAYER_INDEX);
        v->shuffle = osos_player_shuffle(player); /* iAP reads both off the UI task too */
        v->repeat = osos_player_repeat(player);
    }
    void *volume = osos_volume_peek();
    uint32_t max = volume ? osos_volume_max(volume) : 0;
    uint32_t level = volume ? osos_volume_level(volume) : 0;
    uint32_t percent = max ? (level * 100 + max / 2) / max : 0;
    v->volume = percent > 100 ? 100 : percent;
}

static void send_player(const struct player_view *v)
{
    char *slot = gatt_reply_slot();
    if (!slot)
        return;
    unsigned used = append_field(slot, 0, "N ", v->state);
    used = append_field(slot, used, " ", v->elapsed);
    used = append_field(slot, used, " ", v->duration);
    used = append_field(slot, used, " ", v->volume);
    used = append_field(slot, used, " ", v->index);
    used = append_field(slot, used, " ", v->shuffle);
    append_field(slot, used, " ", v->repeat);
    player_sent = *v;
    player_sent_ms = clock_ms();
    player_known = 1;
}

static void reply_player(void)
{
    struct player_view v;
    player_read(&v);
    send_player(&v);
}

/* 1 when `p` was a player command. */
static int handle_player_command(const char *p)
{
    const char *arg = p + 2;
    int value;
    if (str_equal(p, "N?")) {
        reply_player();
    } else if (str_equal(p, "M?")) {
        if (!meta_waiting) {
            meta_waiting = (uint8_t)post_metadata();
            meta_asked_ms = clock_ms();
            if (!meta_waiting)
                gatt_reply_text("E ", "ui");
        }
    } else if (str_prefix(p, "K ")) {
        for (unsigned i = 0; i < sizeof(companion_keys) / sizeof(companion_keys[0]); i++) {
            if (str_equal(arg, companion_keys[i].name)) {
                if (!keys_muted)
                    press_key(companion_keys[i].key);
                break;
            }
        }
    } else if (str_prefix(p, "V ") && parse_decimal(&arg, &value) && value >= 0 &&
               value <= 100) {
        void *volume = osos_volume_peek();
        uint32_t max = volume ? osos_volume_max(volume) : 0;
        if (max)
            post_volume(((uint32_t)value * max + 50) / 100);
    } else if (str_prefix(p, "S ") && parse_decimal(&arg, &value) && value >= 0) {
        post_seek((uint32_t)value);
    } else if ((str_prefix(p, "SH ") || str_prefix(p, "RP ")) && (arg = p + 3) &&
               parse_decimal(&arg, &value) && value >= 0 && value <= 2) {
        post_play_mode(p[0] == 'R', (uint32_t)value);
    } else {
        return 0;
    }
    return 1;
}
#endif

#ifdef OSOS_HW_SERVICES_INSTANCE
/* For "?": percent and power (0 battery, 1 external, 2 charging, 3 charged),
 * decided as iAP's IapState_AppendPowerBattery does, but with the level also
 * on external power (iAP sends 0 there). The level is an ADC read: at most
 * every BATTERY_READ_MS. */
enum { BATTERY_READ_MS = 10000, BATTERY_UNKNOWN = 255 };
static uint8_t battery_percent = BATTERY_UNKNOWN, battery_power;
static uint32_t battery_read_ms;

static void battery_read(void)
{
    if (battery_percent != BATTERY_UNKNOWN && clock_ms() - battery_read_ms < BATTERY_READ_MS)
        return;
    void *hw = osos_hw_services_peek();
    if (!hw)
        return;
    battery_read_ms = clock_ms();
    uint32_t max = osos_hw_get(hw, OSOS_HW_BATTERY_MAX);
    uint32_t level = osos_hw_get(hw, OSOS_HW_BATTERY_LEVEL);
    battery_percent = (uint8_t)(!max ? 0 : level >= max ? 100 : (level * 100 + max / 2) / max);
    uint8_t power = 0;
    if (osos_hw_get(hw, OSOS_HW_EXTERNAL_POWER)) {
        power = 1;
        if (!osos_hw_get(hw, OSOS_HW_POWER_FLAG)) {
            uint32_t status = osos_hw_get(hw, OSOS_HW_CHARGE_STATUS);
            power = status == 1 || status == 2 ? 2 : status == 3 ? 3 : 1;
        }
    }
    battery_power = power;
}
#endif

/* The headphones' name while linked, else 0. */
static const char *linked_name(void)
{
    int device = bt.a2dp >= A2DP_CONNECTED ? find_device(bt.link_mac) : -1;
    return device >= 0 && bt.devices[device].name[0] ? bt.devices[device].name : 0;
}

/* What a "?" line shows that can change on its own (not the counters). */
static uint32_t status_signature(void)
{
    uint8_t fields[5] = { bt.a2dp, bt.avrcp, 0, 0,
                          (uint8_t)(bt.rssi_known ? bt.signal_bars + 1 : 0) };
#ifdef OSOS_HW_SERVICES_INSTANCE
    fields[2] = battery_percent;
    fields[3] = battery_power;
#endif
    uint32_t hash = hash_bytes(2166136261u, fields, sizeof(fields));
    const char *name = linked_name();
    return name ? hash_bytes(hash, name, str_len(name)) : hash;
}

static void reply_status(void)
{
#ifdef OSOS_HW_SERVICES_INSTANCE
    battery_read();
#endif
    char *slot = gatt_reply_slot();
    if (!slot)
        return;
    unsigned used = append_field(slot, 0, "a2dp=", bt.a2dp);
    used = append_field(slot, used, " avrcp=", bt.avrcp);
    used = append_field(slot, used, " vol=", vol.level);
    used = append_field(slot, used, "/", vol.max);
    used = append_field(slot, used, " writes=", gatt_writes);
    used = append_field(slot, used, " drops=", gatt_drops);
    used = append_field(slot, used, " ms=", clock_ms());
#ifdef OSOS_HW_SERVICES_INSTANCE
    if (battery_percent != BATTERY_UNKNOWN) {
        used = append_field(slot, used, " bat=", battery_percent);
        used = append_field(slot, used, " pwr=", battery_power);
    }
#endif
    if (bt.rssi_known) {
        used = str_append(slot, used, GATT_REPLY_MAX + 1, " sig=-");
        used = append_number(slot, used, GATT_REPLY_MAX + 1, (uint32_t)-bt.rssi);
        used = append_field(slot, used, " bars=", bt.signal_bars);
    }
    /* Last: a name may hold spaces. */
    const char *name = linked_name();
    if (name) {
        used = str_append(slot, used, GATT_REPLY_MAX + 1, " dev=");
        str_append(slot, used, GATT_REPLY_MAX + 1, name);
    }
    status_sent = status_signature();
    status_known = 1;
}

/* +GATTSTAT: a phone connected or left. Either way nobody listens until the
 * next write; replies still queued were for the last one. */
static void handle_gatt_stat(void)
{
    gatt_client = 0;
    status_known = 0;
#ifdef OSOS_PLAYER_INSTANCE
    player_known = 0;
    meta_waiting = 0;
#endif
    gatt_reply_count = 0;
}

/* Worker loop: the events (see the protocol comment above). */
static void gatt_push_check(void)
{
    uint32_t now = clock_ms();
    if (!gatt_client || now - push_check_ms < PUSH_CHECK_MS)
        return;
    push_check_ms = now;
#ifdef OSOS_PLAYER_INSTANCE
    if (player_known) {
        struct player_view v;
        player_read(&v);
        const struct player_view *was = &player_sent;
        int track = v.index != was->index || v.duration != was->duration;
        uint32_t expected = was->elapsed + (was->state == 1 ? now - player_sent_ms : 0);
        uint32_t drift = v.elapsed > expected ? v.elapsed - expected : expected - v.elapsed;
        if (track || v.state != was->state || v.shuffle != was->shuffle ||
            v.repeat != was->repeat || v.volume != was->volume || drift > PUSH_JUMP_MS ||
            (v.state == 1 && now - player_sent_ms >= PUSH_RESYNC_MS)) {
            send_player(&v);
            if (track && v.duration && !meta_waiting) {
                meta_waiting = (uint8_t)post_metadata();
                meta_asked_ms = now;
            }
        }
    }
#endif
    if (status_known && now - status_check_ms >= PUSH_STATUS_MS) {
        status_check_ms = now;
#ifdef OSOS_HW_SERVICES_INSTANCE
        battery_read(); /* cached: an ADC read at most every BATTERY_READ_MS */
#endif
        if (status_signature() != status_sent)
            reply_status();
    }
}

static void handle_gatt_data(const char *rest)
{
    const char *p = rest;
    int declared;
    if (!parse_decimal(&p, &declared) || !skip_comma(&p))
        return;
    gatt_client = 1; /* it writes, so it has subscribed: events may go out */
    /* By the line length: the data may hold NUL, CR or LF bytes. */
    unsigned received = p >= bt.line && p <= bt.line + bt.line_len ?
                        bt.line_len - (unsigned)(p - bt.line) : str_len(p);
    gatt_writes++;
    if (received != (unsigned)declared)
        log_event("gatt len", (uint32_t)declared, received);
    if (str_equal(p, "?")) {
        reply_status();
        return;
    }
#ifdef OSOS_PLAYER_INSTANCE
    if (handle_player_command(p))
        return;
#endif
    if (!received)
        return;
    char *slot = gatt_reply_slot();
    if (!slot)
        return;
    unsigned used = 0;
    for (unsigned i = 0; i < received && used < GATT_ECHO_MAX; i++) {
        uint8_t c = (uint8_t)p[i];
        slot[used++] = c >= 0x20 && c < 0x7f ? (char)c : '?';
    }
    slot[used] = 0;
}

/* Worker loop: the track's strings once the UI task has them, then every
 * queued reply. A write that lands during an AT+GATTSEND queues behind it. */
static void gatt_service(void)
{
#ifdef OSOS_PLAYER_INSTANCE
    if (meta_waiting && (np_meta.ready || clock_ms() - meta_asked_ms > META_WAIT_MS)) {
        meta_waiting = 0;
        if (np_meta.ready) {
            gatt_reply_text("T ", np_meta.title);
            gatt_reply_text("A ", np_meta.artist);
            gatt_reply_text("L ", np_meta.album);
        } else {
            gatt_reply_text("E ", "meta");
        }
    }
#endif
    while (gatt_reply_count) {
        const char *reply = gatt_replies[gatt_reply_head];
        char command[GATT_REPLY_MAX + 24];
        unsigned used = str_append(command, 0, sizeof(command), "+GATTSEND=");
        used = append_number(command, used, sizeof(command), str_len(reply));
        used = str_append(command, used, sizeof(command), ",");
        str_append(command, used, sizeof(command), reply);
        gatt_reply_head = (uint8_t)((gatt_reply_head + 1) % GATT_REPLIES);
        gatt_reply_count--;
        if (gatt_drops != gatt_drops_logged) {
            gatt_drops_logged = gatt_drops;
            log_event("gatt drops", gatt_drops, gatt_writes);
        }
        for (unsigned attempt = 1;; attempt++) {
            uint32_t since = clock_ms() - gatt_sent_ms;
            if (since < GATT_SEND_GAP_MS)
                drain_for(GATT_SEND_GAP_MS - since);
            line_reset();
            enum response result = at_send(command) ? wait_response(RESPONSE_MS) : RESP_TIMEOUT;
            gatt_sent_ms = clock_ms();
            if (result == RESP_OK)
                break;
            log_event("gatt send", (uint32_t)result, attempt);
            if (attempt == GATT_SEND_TRIES || pm.held)
                break;
        }
    }
}

/* The BLE name (what a phone's device picker shows) is separate from the
 * Classic AT+NAME (factory: FSC-BT1036-LE). It follows the Classic name:
 * AT+LENAME takes 1..25 ASCII bytes (AT ref 3.1.19, cut here), ",0" drops
 * the -XXXX suffix, firmware without that parameter gets the plain form. It
 * is read first, and each name is written at most once per boot, so a
 * module that alters it can't make us rewrite its flash in a loop. */
enum { LE_NAME_LEN = 25 };
static char le_name_written[LE_NAME_LEN + 1];

static void le_name_sync(void)
{
    char wanted[LE_NAME_LEN + 1], current[LE_NAME_LEN + 1];
    uint32_t flags = cfw_irq_save();
    str_append(wanted, 0, sizeof(wanted), bt.module_name);
    cfw_irq_restore(flags);
    if (!wanted[0] || str_equal(wanted, le_name_written))
        return;
    step("LENAME?", 0);
    current[0] = 0;
    line_reset();
    at_send("+LENAME");
    for (uint32_t start = clock_ms(); clock_ms() - start < RESPONSE_MS && !pm.held;) {
        if (!line_pump()) {
            tick();
            continue;
        }
        if (str_equal(bt.line, "OK") || str_prefix(bt.line, "ERR"))
            break;
        if (str_prefix(bt.line, "+LENAME="))
            str_append(current, 0, sizeof(current), bt.line + 8);
        else
            handle_unsolicited(bt.line);
        line_reset();
    }
    if (str_equal(current, wanted))
        return;
    str_append(le_name_written, 0, sizeof(le_name_written), wanted);
    char command[LE_NAME_LEN + 12];
    unsigned used = str_append(command, 0, sizeof(command), "+LENAME=");
    used = str_append(command, used, sizeof(command), wanted);
    str_append(command, used, sizeof(command), ",0");
    step("LENAME=", 0);
    line_reset();
    at_send(command);
    if (wait_response(RESPONSE_MS) == RESP_ERROR) {
        command[used] = 0;
        line_reset();
        at_send(command);
        wait_response(RESPONSE_MS);
    }
}

/* Read-only, into the Log: the BLE address the companion looks for, the
 * GATT link, and throughput mode (1 would stop AT commands while a phone is
 * connected). Then the BLE name. */
static void companion_info_sequence(void)
{
    static const char *const queries[] = {"+LEADDR", "+GATTSTAT", "+TPMODE"};
    for (unsigned i = 0; i < sizeof(queries) / sizeof(queries[0]); i++) {
        line_reset();
        at_send(queries[i]);
        wait_response(RESPONSE_MS);
    }
    le_name_sync();
}
#endif

void handle_unsolicited(const char *line)
{
    if (str_prefix(line, "+SCAN="))
        handle_scan(line + 6);
    else if (str_prefix(line, "+PLIST="))
        handle_plist(line + 7);
    else if (str_prefix(line, "+A2DPDEV=")) {
        handle_a2dp_dev(line + 9);
        /* Linked to the user's target: done, also if +A2DPSTAT never went
         * below 3 on the way (switching from another device). */
        if (bt.a2dp >= A2DP_CONNECTED && mac_equal(bt.link_mac, bt.connect_mac))
            connect_done(1);
    }
    else if (str_prefix(line, "+A2DPSTAT="))
        handle_a2dp_stat(line + 10);
    else if (str_prefix(line, "+PAIRREQ="))
        handle_pair_request(line + 9);
    else if (str_prefix(line, "+PAIRED="))
        connect_progress();
    else if (str_prefix(line, "+AVRCPSTAT="))
        handle_avrcp_stat(line + 11);
    else if (str_prefix(line, "+SPKVOL="))
        handle_spkvol(line + 8);
    else if (str_prefix(line, "+CT"))
        handle_remote_key(line + 3);
#ifdef CFW_BT_COMPANION
    else if (str_prefix(line, "+GATTDATA="))
        handle_gatt_data(line + 10);
    else if (str_prefix(line, "+GATTSTAT="))
        handle_gatt_stat();
#endif
}

/* Waits for OK or ERRnnn, handling unsolicited lines meanwhile. When `capture` is
 * set, a line "<capture><number>" stores the number in *value (query replies). */
static enum response wait_reply(uint32_t ms, const char *capture, int *value)
{
    uint32_t start = clock_ms();
    while (clock_ms() - start < ms) {
        while (line_pump()) {
            enum response result = RESP_TIMEOUT;
            if (str_equal(bt.line, "OK"))
                result = RESP_OK;
            else if (str_prefix(bt.line, "ERR"))
                result = RESP_ERROR;
            else if (capture && str_prefix(bt.line, capture)) {
                const char *p = bt.line + str_len(capture);
                parse_decimal(&p, value);
            } else
                handle_unsolicited(bt.line);
            line_reset();
            if (result == RESP_OK)
                dbg.ok++;
            if (result != RESP_TIMEOUT)
                return result;
        }
        if (pm.held) /* a hold closed the port: nothing will answer */
            return RESP_TIMEOUT;
        tick();
    }
    dbg.timeouts++;
    return RESP_TIMEOUT;
}

enum response wait_response(uint32_t ms)
{
    return wait_reply(ms, 0, 0);
}

/* Sleeps `ms` while still draining the RX FIFO, so events are not lost. */
void drain_for(uint32_t ms)
{
    uint32_t start = clock_ms();
    while (!pm.held && clock_ms() - start < ms) {
        while (line_pump()) {
            handle_unsolicited(bt.line);
            line_reset();
        }
        tick();
    }
}

/* Sends AT<command> and returns the number from a "<reply><number>" line, or -1. */
static int query(const char *command, const char *reply)
{
    int value = -1;
    line_reset();
    if (!at_send(command) || wait_reply(RESPONSE_MS, reply, &value) != RESP_OK)
        return -1;
    /* Mirror the common ones onto Debug (ds:/pf:/i2:/ac: line). */
    if (str_prefix(reply, "+DEVSTAT=")) dbg.last_devstat = (int16_t)value;
    else if (str_prefix(reply, "+PROFILE=")) dbg.last_profile = (int16_t)value;
    else if (str_prefix(reply, "+I2SCFG=")) dbg.last_i2scfg = (int16_t)value;
    else if (str_prefix(reply, "+AUTOCONN=")) dbg.last_autoconn = (int16_t)value;
    return value;
}

/* --- command sequences --------------------------------------------------- */

#ifdef CFW_BT_LOGGING
/* Bluetooth > Log: "# <text> m:<power mode> u:<UCON> o:<port open>". */
static void log_uart_state(const char *text)
{
    static const char hex[] = "0123456789ABCDEF";
    uint32_t ucon, pcon0, ufstat;
    cfw_bt_uart_regs(&ucon, &pcon0, &ufstat);
    char line[CFW_BT_DEBUG_COLS + 1];
    unsigned used = str_append(line, 0, sizeof(line), text);
    char tail[17];
    str_append(tail, 0, sizeof(tail), " m:? u:????? o:?"); /* no memcpy (no libc) */
    tail[3] = (char)('0' + (*(volatile int8_t *)OSOS_POWER_MODE & 7));
    for (unsigned i = 0; i < 5; i++)
        tail[7 + i] = hex[(ucon >> (16 - 4 * i)) & 0xf];
    tail[15] = cfw_bt_uart_is_open() ? '1' : '0';
    str_append(line, used, sizeof(line), tail);
    log_line("# ", line);
}
#else
#define log_uart_state(text) ((void)0)
#endif

static int probe_module(unsigned tries)
{
    for (unsigned attempt = 0; attempt < tries; attempt++) {
        dbg.attempt = (uint8_t)(attempt + 1);
        line_reset();
        if (!at_send("")) {
            log_line("# ", "probe nosend");
            continue;
        }
        enum response r = wait_response(RESPONSE_MS);
        log_line("# ", r == RESP_OK ? "probe ok" : pm.held ? "probe held" :
                       r == RESP_ERROR ? "probe err" : "probe to");
        if (r == RESP_OK)
            return 1;
    }
    return 0;
}

/* After AT+REBOOT or a profile change: wait for the module, then probe again. */
static int await_restart(void)
{
    step("restart wait", 0);
    drain_for(REBOOT_MS);
    return probe_module(PROBE_RETRIES);
}

static void report_missing(void)
{
    cfw_bt_uart_close();
    pause_if_linked(1); /* module stopped answering; try again on reconnect */
    bt.a2dp = 0;
    step("missing", 0);
    set_status("Module not responding");
    set_power(POWER_MISSING);
}

/* AT+I2SCFG value -> Input. 0 is analog line-in; any value with the enable
 * bit is I2S (configure_module normalises it to I2SCFG_I2S). */
static uint8_t source_from_i2scfg(int value)
{
    return value == I2SCFG_LINEIN ? SOURCE_LINEIN :
           value > 0 && (value & 1) ? SOURCE_I2S : SOURCE_UNKNOWN;
}

static void read_autoconn(void)
{
    step("AUTOCONN?", 0);
    int value = query("+AUTOCONN", "+AUTOCONN=");
    if (value >= 0)
        bt.autoconn = (value & AUTOCONN_A2DP) != 0;
}

/* --- settings kept on the iPod ------------------------------------------ */

/* One byte of OSOS's Preferences record: alignment
 * padding no OSOS code touches. OSOS writes the record to
 * iPod_Control\Device\Preferences at sleep and disk-mode entry if it is
 * marked dirty; Reset All Settings zero-fills it. Top three bits PREFS_MAGIC,
 * or nothing is stored: then the start-up check follows the module as before
 * and the byte is stored once the module's settings were read. Stored, it is
 * what the user chose: the start-up check turns Bluetooth on or off by it and
 * configure_module writes the module only where it differs. */
#if defined(OSOS_PREFS_CFW_BYTE) && defined(CFW_PREFS_ADDR)
enum {
    PREFS_MAGIC = 0xa0,
    PREFS_MAGIC_MASK = 0xe0,
    PREFS_ON = 1,
    PREFS_I2S = 2,
    PREFS_BLE = 4,
    PREFS_AUTOCONN = 8,
};

/* The record the main payload's preferences hook saw, or 0. */
static volatile uint8_t *prefs_record(void)
{
    const volatile uintptr_t *slot = (const volatile uintptr_t *)CFW_PREFS_ADDR;
    uintptr_t record = slot[0];
    if (!record || (record & 3) || (record ^ (uintptr_t)CFW_PREFS_KEY) != slot[1] ||
        *(volatile uint32_t *)record != OSOS_PREFS_VERSION)
        return 0;
    return (volatile uint8_t *)record;
}

int prefs_valid(void)
{
    return (bt.prefs & PREFS_MAGIC_MASK) == PREFS_MAGIC;
}

/* CFW_EXTRA start, before the worker runs: the stored choices, if any. */
void prefs_load(void)
{
    volatile uint8_t *record = prefs_record();
    uint8_t value = record ? record[OSOS_PREFS_CFW_BYTE] : 0;
    if ((value & PREFS_MAGIC_MASK) != PREFS_MAGIC)
        return;
    bt.prefs = value;
    bt.want_on = (value & PREFS_ON) != 0;
    bt.source = value & PREFS_I2S ? SOURCE_I2S : SOURCE_LINEIN;
#ifdef CFW_BT_COMPANION
    bt.ble = (value & PREFS_BLE) != 0;
#endif
    bt.autoconn = (value & PREFS_AUTOCONN) != 0;
    bt.settings_known = 1;
    log_event("prefs load", value, LOG_NONE);
}

/* Worker: store the current choices once they are known. Only a change marks
 * the record dirty, so an unchanged byte costs OSOS no disk write. */
static void prefs_store(void)
{
    volatile uint8_t *record = prefs_record();
    if (!record || !bt.settings_known || bt.source == SOURCE_UNKNOWN)
        return;
    uint8_t value = PREFS_MAGIC | (bt.want_on ? PREFS_ON : 0) |
                    (bt.source == SOURCE_I2S ? PREFS_I2S : 0) |
                    (bt.autoconn ? PREFS_AUTOCONN : 0);
#ifdef CFW_BT_COMPANION
    value |= bt.ble ? PREFS_BLE : 0;
#else
    value |= bt.prefs & PREFS_BLE; /* kept for the ble profile */
#endif
    bt.prefs = value;
    if (record[OSOS_PREFS_CFW_BYTE] == value)
        return;
    record[OSOS_PREFS_CFW_BYTE] = value;
    record[OSOS_PREFS_DIRTY] = 1;
    log_event("prefs store", value, LOG_NONE);
}
#else
int prefs_valid(void) { return 0; }
void prefs_load(void) {}
static void prefs_store(void) {}
#endif

/* The settings the menu shows, read from the module (it stores them). */
static void read_module_settings(void)
{
    step("I2SCFG?", 0);
    bt.source = source_from_i2scfg(query("+I2SCFG", "+I2SCFG="));
    read_autoconn();
}

/* Connect to Last Device toggled: bt.autoconn holds the wanted value. */
static void autoconn_write_sequence(void)
{
    step("AUTOCONN=", 0);
    line_reset();
    at_send(bt.autoconn ? "+AUTOCONN=320" : "+AUTOCONN=0");
    if (wait_response(RESPONSE_MS) == RESP_ERROR && !bt.autoconn) {
        line_reset();
        at_send("+AUTOCONN=1");
        wait_response(RESPONSE_MS);
    }
    read_autoconn(); /* show what the module actually took */
    step("ready", 0);
}

/* Task: copy `name` into bt.module_name under the lock the UI reads it with. */
static void set_module_name(const char *name)
{
    uint32_t flags = cfw_irq_save();
    str_append(bt.module_name, 0, sizeof(bt.module_name), name);
    cfw_irq_restore(flags);
}

/* Writes the Classic name headphones show for their source (their app or
 * link list); the module keeps it in its flash. ",0" drops the -XXXX suffix
 * (AT ref 3.1.18); firmware without that parameter gets the plain form. */
static void name_write(const char *name)
{
    char command[MODULE_NAME_LEN + 10];
    step("NAME=", 0);
    unsigned used = str_append(command, 0, sizeof(command), "+NAME=");
    used = str_append(command, used, sizeof(command), name);
    str_append(command, used, sizeof(command), ",0");
    line_reset();
    at_send(command);
    enum response response = wait_response(RESPONSE_MS);
    if (response == RESP_ERROR) {
        command[used] = 0;
        line_reset();
        at_send(command);
        response = wait_response(RESPONSE_MS);
    }
    if (response == RESP_OK)
        set_module_name(name);
}

/* Power-on: read the name first, so a module that already has it isn't
 * written again. The factory name becomes MODULE_NAME. Any other name than
 * MODULE_NAME is the iPod's (Settings > Name), so follow an iPod renamed in
 * iTunes once the UI task has read the current name. */
void name_sequence(void)
{
    step("NAME?", 0);
    char name[MODULE_NAME_LEN + 1];
    name[0] = 0;
    line_reset();
    at_send("+NAME");
    for (uint32_t start = clock_ms(); clock_ms() - start < RESPONSE_MS && !pm.held;) {
        if (!line_pump()) {
            tick();
            continue;
        }
        if (str_equal(bt.line, "OK") || str_prefix(bt.line, "ERR"))
            break;
        if (str_prefix(bt.line, "+NAME="))
            str_append(name, 0, sizeof(name), bt.line + 6);
        else
            handle_unsolicited(bt.line);
        line_reset();
    }
    set_module_name(name);
    if (!name[0] || str_prefix(name, FACTORY_NAME))
        name_write(MODULE_NAME);
    else if (!str_equal(name, MODULE_NAME) && bt.ipod_name[0] &&
             !str_equal(name, bt.ipod_name))
        name_write(bt.ipod_name);
}

/* Class of Device: the module ships as a phone / hands-free device, so
 * headphones and other hosts see the iPod as a phone. Audio/Video,
 * portable audio (minor 0x07), service bit Audio: 0x20041C. Read first, so
 * a module that already has it isn't written again (flash). */
#define MODULE_COD "20041C"

static void cod_sequence(void)
{
    step("COD?", 0);
    int same = 0;
    line_reset();
    at_send("+COD");
    for (uint32_t start = clock_ms(); clock_ms() - start < RESPONSE_MS && !pm.held;) {
        if (!line_pump()) {
            tick();
            continue;
        }
        if (str_equal(bt.line, "OK") || str_prefix(bt.line, "ERR"))
            break;
        if (str_prefix(bt.line, "+COD="))
            same = mac_equal(bt.line + 5, MODULE_COD); /* hex, any case */
        else
            handle_unsolicited(bt.line);
        line_reset();
    }
    if (same)
        return;
    step("COD=", 0);
    line_reset();
    at_send("+COD=" MODULE_COD);
    wait_response(RESPONSE_MS);
}

/* Settings > Name toggled, or the UI saw the iPod renamed. */
static void name_change_sequence(void)
{
    char name[MODULE_NAME_LEN + 1];
    uint32_t flags = cfw_irq_save();
    str_append(name, 0, sizeof(name), bt.wanted_name);
    cfw_irq_restore(flags);
    if (name[0] && !str_equal(name, bt.module_name))
        name_write(name);
#ifdef CFW_BT_COMPANION
    if (bt.ble)
        le_name_sync();
#endif
    step("ready", 0);
}

/* Power-on: Connect to Last Device. A stored choice is written when the
 * module differs; otherwise the module's value is adopted. 1 if it answered. */
static int autoconn_sync(void)
{
    uint8_t wanted = bt.autoconn;
    step("AUTOCONN?", 0);
    int value = query("+AUTOCONN", "+AUTOCONN=");
    if (value < 0)
        return 0;
    uint8_t module = (value & AUTOCONN_A2DP) != 0;
    if (prefs_valid() && module != wanted)
        autoconn_write_sequence(); /* writes bt.autoconn, then reads it back */
    else
        bt.autoconn = module;
    return 1;
}

/* AT+PAIR: read first, written only when it differs. The AT reference gives
 * no reply format for the read; a module that doesn't answer it with
 * "+PAIR=<mode>" is written every time, as before. */
static void pair_sync(int wanted)
{
    step("PAIR?", 0);
    if (query("+PAIR", "+PAIR=") == wanted)
        return;
    step("PAIR=", 0);
    line_reset();
    at_send(wanted == 2 ? "+PAIR=2" : "+PAIR=0");
    wait_response(RESPONSE_MS);
}

/* Sets the profile, the audio input and Connect to Last Device: the stored
 * choices (or a toggle) are written where the module differs, otherwise the
 * module's values are adopted. The module restarts on a profile or input
 * change. */
static int configure_module(void)
{
    step("PROFILE?", 0);
    int profile = query("+PROFILE", "+PROFILE=");
#ifdef CFW_BT_COMPANION
    /* Enable BLE is the module's profile: On only at exactly BLE_PROFILE, so
     * a factory module (339, GATT server included) comes up Off. A toggle
     * (ble_change) or a stored choice writes bt.ble instead of reading it. */
    if (!bt.ble_change && !prefs_valid() && profile >= 0)
        bt.ble = profile == BLE_PROFILE;
    bt.ble_change = 0;
    if (profile >= 0 && profile != (bt.ble ? BLE_PROFILE : WANTED_PROFILE)) {
        step(bt.ble ? "PROFILE=" BLE_PROFILE_TEXT : "PROFILE=" WANTED_PROFILE_TEXT, 0);
        set_status("Setting profile...");
        line_reset();
        at_send(bt.ble ? "+PROFILE=" BLE_PROFILE_TEXT : "+PROFILE=" WANTED_PROFILE_TEXT);
        /* Only an accepted profile restarts the module. */
        if (wait_response(RESPONSE_MS) == RESP_OK && !await_restart())
            return 0;
    }
#else
    if (profile >= 0 && profile != WANTED_PROFILE) {
        step("PROFILE=" WANTED_PROFILE_TEXT, 0);
        set_status("Setting profile...");
        line_reset();
        at_send("+PROFILE=" WANTED_PROFILE_TEXT);
        /* Only an accepted profile restarts the module. */
        if (wait_response(RESPONSE_MS) == RESP_OK && !await_restart())
            return 0;
    }
#endif
    step("I2SCFG?", 0);
    int current = query("+I2SCFG", "+I2SCFG=");
    if ((!bt.source_change && !prefs_valid()) || bt.source == SOURCE_UNKNOWN)
        bt.source = source_from_i2scfg(current);
    bt.source_change = 0;
    /* Unknown (no reply) leaves the module alone. I2S other than 7 (48 kHz
     * or a 32-bit slot) is rewritten: the resampler lock assumes 44.1/16. */
    int wanted = bt.source == SOURCE_I2S    ? I2SCFG_I2S :
                 bt.source == SOURCE_LINEIN ? I2SCFG_LINEIN : current;
    if (current != wanted) {
        step("I2SCFG+REBOOT", 0);
        set_status("Setting audio source...");
        line_reset();
        at_send(wanted == I2SCFG_I2S ? "+I2SCFG=7" : "+I2SCFG=0");
        wait_response(RESPONSE_MS);
        line_reset();
        at_send("+REBOOT");
        wait_response(RESPONSE_MS);
        if (!await_restart())
            return 0;
    }
    /* Bluetooth radio on. (No AT+SSP: a new mode only takes effect after a
     * module restart; the default mode 2 asks through +PAIRREQ, which
     * handle_pair_request answers.) */
    step("BTEN", 0);
    line_reset();
    at_send("+BTEN=1");
    wait_response(RESPONSE_MS);
    name_sequence();
    cod_sequence();
    /* A source pages the headphones itself, so nothing needs to find the
     * module. AT+PAIR=0 stops BR/EDR discovery and BLE advertising, which it
     * otherwise does whenever no device is connected. */
#ifdef CFW_BT_COMPANION
    /* Enable BLE: 2 = BLE advertising only, so the companion finds the GATT
     * server while BR/EDR stays undiscoverable. */
    pair_sync(bt.ble ? 2 : 0);
    if (bt.ble)
        companion_info_sequence();
#else
    pair_sync(0);
#endif
    if (autoconn_sync() && profile >= 0 && current >= 0)
        bt.settings_known = 1;
    return 1;
}

/* Asks for the current link; the +A2DPSTAT/+A2DPDEV replies go through
 * handle_unsolicited inside wait_reply. */
void info_sequence(void)
{
    bt.info_needed = 0;
    bt.info_asked = 1;
    line_reset();
    at_send("+A2DPINFO");
    wait_response(RESPONSE_MS);
}

static uint32_t link_poll_ms;
static volatile uint16_t link_polls;

/* Self-heal a missed link line (LINK_POLL_MS). Not while a connect is in
 * flight (A2DP_CONNECTING, the user's connect sent) or anything is queued. */
static void link_poll(void)
{
    if (bt.power_state != POWER_ON || bt.requests || bt.a2dp == A2DP_CONNECTING ||
        bt.connect_sent)
        return;
    if (bt.a2dp >= A2DP_CONNECTED && bt.link_mac[0])
        return;
    uint32_t now = clock_ms();
    if (now - link_poll_ms < LINK_POLL_MS)
        return;
    link_poll_ms = now;
    link_polls++;
    info_sequence();
}

#ifdef CFW_BT_SIGNAL
/* Signal of the linked headphones, for the Devices row's five bars:
 * AT+RSSI=<MAC> (AT ref 3.1.27: "-127 ~ 0") every RSSI_POLL_MS while linked
 * and the Devices list is open (at once when it opens), every RSSI_RETRY_MS
 * after a refusal; nothing while it is closed. The reference shows the reply as
 * "+PIN="; the module sends +RSSI=<MAC>,<value> after the OK (device,
 * 2026-11-04). Both prefixes are taken, and the last number of the line. */
enum { RSSI_POLL_MS = 2000, RSSI_RETRY_MS = 30000, DEVICES_OPEN_MAX_MS = 600000,
       RSSI_LATE_MS = 500 };
static uint32_t rssi_poll_ms, rssi_wait_ms; /* the last read, and until the next */

/* The module reports the link relative to its good range, not dBm: 0 when
 * fine, negative below it, positive above (device, 2026-11-04: +RSSI=<MAC>,
 * 4..6 up close, 0 near, -7 a few metres away). Thresholds as if 0 were
 * about -60 dBm. */
static uint8_t signal_bars_for(int rssi)
{
    return (uint8_t)(rssi >= 0 ? 5 : rssi >= -10 ? 4 : rssi >= -18 ? 3 :
                     rssi >= -25 ? 2 : rssi >= -32 ? 1 : 0);
}

static void rssi_poll(void)
{
    int listed = bt.devices_open && clock_ms() - bt.devices_seen_ms < DEVICES_OPEN_MAX_MS;
    if ((!listed && !bt.panel_hover) || bt.a2dp < A2DP_CONNECTED || !bt.link_mac[0]) {
        bt.rssi_known = 0;
        rssi_wait_ms = 0; /* the next open reads at once */
        return;
    }
    if (bt.power_state != POWER_ON || bt.requests || bt.connect_sent ||
        bt.search_state == SEARCH_ACTIVE || clock_ms() - rssi_poll_ms < rssi_wait_ms)
        return;
    if (!listed && !panel_shown()) {
        bt.rssi_known = 0;
        rssi_wait_ms = 0;
        return;
    }
    rssi_poll_ms = clock_ms();
    bt.rssi_polls++;
    rssi_wait_ms = RSSI_POLL_MS;
    char command[24];
    str_append(command, str_append(command, 0, sizeof(command), "+RSSI="), sizeof(command),
               bt.link_mac);
    step("RSSI", 0);
    line_reset();
    at_send(command);
    /* Device, 2026-11-04: AT+RSSI=<MAC> answers just OK; the value, if any,
     * comes after it: listen RSSI_LATE_MS past the OK. */
    int found = 0, value = 0, refused = 0, ok = 0;
    uint32_t ok_ms = 0;
    for (uint32_t start = clock_ms(); clock_ms() - start < RESPONSE_MS && !pm.held && !found;) {
        if (ok && clock_ms() - ok_ms > RSSI_LATE_MS)
            break;
        if (!line_pump()) {
            tick();
            continue;
        }
        if (str_equal(bt.line, "OK")) {
            ok = 1;
            ok_ms = clock_ms();
            line_reset();
            continue;
        }
        if (str_prefix(bt.line, "ERR")) {
            refused = 1;
            line_reset();
            break;
        }
        const char *p = str_prefix(bt.line, "+RSSI=") ? bt.line + 6 :
                        str_prefix(bt.line, "+PIN=")  ? bt.line + 5 : 0;
        if (p) {
            for (const char *c = p; *c; c++)
                if (*c == ',')
                    p = c + 1;
            int v;
            /* BR/EDR RSSI is relative to the golden receive range (HCI Read
             * RSSI): 0 inside it, negative below, positive above. The AT
             * reference says "-127 ~ 0"; the module sent 4..6 up close
             * (device, 2026-11-04). */
            if (parse_decimal(&p, &v) && v <= 127 && v >= -128) {
                value = v;
                found = 1;
            }
        } else {
            handle_unsolicited(bt.line);
        }
        line_reset();
    }
    step("ready", 0);
    if (refused)
        rssi_wait_ms = RSSI_RETRY_MS;
    if (!found || bt.a2dp < A2DP_CONNECTED)
        return;
    bt.rssi = (int8_t)value;
    bt.signal_bars = signal_bars_for(value);
    bt.rssi_known = 1;
}
#endif

/* Paired devices first: they take the low slots and survive a new scan. */
void plist_sequence(void)
{
    step("PLIST", 0);
    /* Re-flag rather than empty: this also runs on wake, maybe with Devices
     * open. Rows the module no longer lists stay as unpaired entries. */
    for (unsigned i = 0; i < bt.device_count; i++)
        bt.devices[i].paired = 0;
    line_reset();
    at_send("+PLIST"); /* wait_reply hands the +PLIST lines to handle_unsolicited */
    wait_response(RESPONSE_MS);
}

void set_ready_status(void)
{
    set_status(bt.source == SOURCE_I2S ? "Ready (I2S)" : "Ready (Line-in)");
}

/* Shared tail of Power on and the start-up check: profile/I2S config, paired
 * list, then whatever A2DP link the module already has. */
static void finish_power_on(void)
{
    if (!configure_module()) {
        report_missing();
        return;
    }
    bt.want_on = 1;
    prefs_store();
    plist_sequence();
    bt.a2dp = A2DP_STANDBY;
    bt.routed = 0;
    bt.link_mac[0] = 0;
    bt.info_asked = 0;
    /* The module may have kept or re-made a link while the iPod restarted. */
    step("A2DPINFO", 0);
    info_sequence();
    bt.autoconn_needed = bt.autoconn; /* the task loop reconnects if no link */
    bt.module_page_ms = 0;       /* the module's reconnect starts afresh */
    bt.module_page_stopped = 0;
    set_power(POWER_ON);
    set_search(SEARCH_IDLE);
    set_ready_status();
    step("ready", 0);
}

static void power_on_sequence(void)
{
    bt.want_on = 1;
    prefs_store();
    set_power(POWER_STARTING);
    set_status("Starting module");
    /* 115200, the module's factory rate: the UART0 interrupt drains the
     * 16-byte FIFO (1.4 ms at this rate) into a ring. Until 2026-11-01 the
     * firmware locked modules to 9600 for polled receive; one moved there is
     * set back with AT+BAUD=115200 once. */
    step("probe 115200", 0);
    cfw_bt_uart_open(CFW_BT_BAUD_115200);
    if (!probe_module(PROBE_RETRIES)) {
        report_missing();
        return;
    }
    dbg.answered |= 1;
    finish_power_on();
}

/* Start-up check (REQ_SYNC). The module keeps its own state across an iPod
 * reset or a crash (the accessory rail stays up), so ask it instead of
 * assuming Off: no answer at 115200, or radio off (AT+DEVSTAT bit 0), → Off
 * and the port is released; radio on → the normal ready path, which also
 * reads the paired list and any surviving A2DP link.
 * After an iPod sleep the dock rail may have power-cycled the module, so the
 * wake check (SYNC_ON / SYNC_OFF) puts the radio back the way the user left
 * it instead of following the module. */
void sync_sequence(enum sync_intent intent)
{
    /* With the settings stored on the iPod, Bluetooth comes back the way the
     * user left it (boot, a re-check after a missing module, a wake). */
    if (intent == SYNC_FOLLOW && prefs_valid())
        intent = bt.want_on ? SYNC_ON : SYNC_OFF;
    step("sync 115200", 0);
    cfw_bt_uart_open(CFW_BT_BAUD_115200);
    log_uart_state("sync");
    int devstat = -1;
    if (probe_module(SYNC_PROBE_RETRIES)) {
        dbg.answered |= 1;
        step("DEVSTAT?", 0);
        devstat = query("+DEVSTAT", "+DEVSTAT=");
    }
    if (devstat >= 0 && intent == SYNC_ON) {
        set_power(POWER_STARTING);
        set_status("Starting module");
        finish_power_on();
        return;
    }
    if (devstat >= 0 && (devstat & 1) && intent == SYNC_OFF) {
        line_reset();
        at_send("+BTEN=0");
        wait_response(RESPONSE_MS);
        devstat = 0;
    }
    if (devstat < 0 || !(devstat & 1)) {
        /* Radio off: still show the module's Input and Connect setting
         * (stored ones are shown as they are). */
        if (devstat >= 0 && !prefs_valid())
            read_module_settings();
        /* Cold boot with Connect to Last Device on: the user wants BT up and
         * reconnecting across reboots. The module's radio didn't persist (the
         * dock rail power-cycled it on sleep/off), so bring it up. SYNC_ON
         * (wake with BT previously on) is handled above; SYNC_OFF (wake with
         * BT previously off) stays off. */
        if (intent == SYNC_FOLLOW && devstat >= 0 && bt.autoconn) {
            set_power(POWER_STARTING);
            set_status("Starting module");
            finish_power_on();
            return;
        }
        cfw_bt_uart_close();
        bt.a2dp = 0;
        set_power(POWER_OFF);
        set_search(SEARCH_DISABLED);
        set_status(devstat < 0 ? "Off (no module)" : "Off");
        step("off", 0);
        return;
    }
    set_status("Module was on");
    finish_power_on();
}

void power_off_sequence(void)
{
    bt.want_on = 0;
    prefs_store();
    pause_if_linked(0); /* user turned BT off: don't auto-resume on next connect */
    bt.a2dp = 0;
    if (cfw_bt_uart_is_open()) {
        line_reset();
        at_send("+BTEN=0");
        wait_response(RESPONSE_MS);
        cfw_bt_uart_close();
    }
    bt.a2dp = 0;
    bt.routed = 0;
    bt.route_needed = 0;
    bt.autoconn_needed = 0;
    set_power(POWER_OFF);
    set_search(SEARCH_DISABLED);
    set_status("Off");
    step("off", 0);
}

static void module_page_check(void);

/* `connect_queued`: a connect was latched with this search. Search Again is
 * refused while one waits (start_search), so it came second, as if tapped
 * during the scan: no scan then. */
static void search_sequence(int connect_queued)
{
    if (connect_queued) {
        set_status("Scan stopped");
        set_search(SEARCH_DONE);
        return;
    }
    set_search(SEARCH_ACTIVE);
    set_status("Scanning...");
    step("scan", 0);
    /* A page in progress (Connect to Last Device, the module's own
     * reconnect) failed when a scan started under it (device Log,
     * 2026-11-03: +A2DPSTAT=2, AT+SCAN 4 s later, then 1): the module's own
     * is stopped (Search is open), any other may end first. */
    module_page_check();
    for (uint32_t start = clock_ms();
         bt.a2dp == A2DP_CONNECTING && clock_ms() - start < PAGE_WAIT_MS && !pm.held;)
        drain_for(50);

    line_reset();
    /* BR/EDR, SCAN_UNITS of 1.28 s (AT reference). Search repeats it while
     * its page is open (search_repeat_check). */
    char command[16];
    unsigned used = str_append(command, 0, sizeof(command), "+SCAN=1,");
    command[used++] = (char)('0' + SCAN_UNITS);
    command[used] = 0;
    at_send(command);
    /* A connect tapped meanwhile waits for the end: after AT+SCAN=0 the
     * module answered AT+A2DPCONN with OK but never paged, 1 s later too
     * (device Log, 2026-11-03), while after a scan that ended by itself it
     * pages. Its row reads "Connecting..." from the tap. */
    uint32_t start = clock_ms();
    while (!pm.held && clock_ms() - start < SCAN_WINDOW_MS) {
        int ended = 0;
        while (line_pump()) {
            if (str_prefix(bt.line, "+SCAN=E"))
                ended = 1;
            else
                handle_unsolicited(bt.line);
            line_reset();
        }
        if (ended)
            break;
        tick();
    }
    set_status(found_count() ? "Scan complete" : "No devices found");
    set_search(SEARCH_DONE);
    bt.search_done_ms = clock_ms();
    step("ready", 0);
}

/* While the Search page is open, scan again SEARCH_PAUSE_MS after the last
 * scan ended: a headset put into pairing mode after the first scan still
 * shows up. The results add up (rows only appear while the list is open); Search Again starts afresh. Not while a connect is queued
 * or out, nor while a link is up (a scan beside a stream risks dropouts), and
 * not past SEARCH_OPEN_MAX_MS after the page opened, in case its Menu went
 * unseen. */
/* The module's own reconnect (AT+AUTOCONN) pages an absent device for ever.
 * Once per power-on, MODULE_PAGE_LIMIT_MS after its paging began, or as soon
 * as Search is open, stop it with AT+A2DPDISC (not while a link is up or a
 * connect of ours is out). Logged: whether the module stops is to be seen. */
static void module_page_check(void)
{
    if (!bt.module_page_ms || bt.module_page_stopped || bt.connect_mac[0] ||
        bt.a2dp >= A2DP_CONNECTED || bt.power_state != POWER_ON)
        return;
    if (!bt.search_open && clock_ms() - bt.module_page_ms < MODULE_PAGE_LIMIT_MS)
        return;
    bt.module_page_stopped = 1;
    log_event("stop reconnect", bt.search_open, (clock_ms() - bt.module_page_ms) / 1000);
    step("stop reconnect", 0);
    line_reset();
    at_send("+A2DPDISC");
    wait_response(RESPONSE_MS);
    step("ready", 0);
}

static void search_repeat_check(void)
{
    if (!bt.search_open || bt.power_state != POWER_ON || bt.search_state != SEARCH_DONE ||
        bt.connect_mac[0] || bt.a2dp >= A2DP_CONNECTED || bt.requests)
        return;
    uint32_t now = clock_ms();
    if (now - bt.search_open_ms >= SEARCH_OPEN_MAX_MS) {
        bt.search_open = 0;
        return;
    }
    if (now - bt.search_done_ms >= SEARCH_PAUSE_MS)
        search_sequence(0);
}

/* AT+A2DPCONN=<mac>. Returns the module's answer; the link state itself
 * arrives later on unsolicited +A2DPSTAT lines. */
static enum response connect_mac(const char *mac)
{
    /* Not too soon after a scan: the module would answer OK and not page. */
    uint32_t since = clock_ms() - bt.search_done_ms;
    if (bt.search_done_ms && since < SCAN_SETTLE_MS)
        drain_for(SCAN_SETTLE_MS - since);
    step("A2DPCONN", 0);
    str_append(bt.link_mac, 0, sizeof(bt.link_mac), mac);
    char command[32];
    unsigned used = str_append(command, 0, sizeof(command), "+A2DPCONN=");
    str_append(command, used, sizeof(command), mac);
    line_reset();
    at_send(command);
    enum response result = wait_response(RESPONSE_MS);
    if (result != RESP_OK)
        bt.link_mac[0] = 0;
    step("ready", 0);
    return result;
}

/* Switching devices: drop the linked one first. The module keeps one A2DP
 * link and, paged while linked, neither dropped the old one nor linked the
 * new; the new row read Connected with the sound still on the old device
 * (device, 2026-11-04). Not a user drop (user_drop stays clear): what was
 * playing pauses and plays again on the new link (resume_if_armed). Returns 1
 * once the old link is down. */
static int drop_for_switch(void)
{
    step("A2DPDISC", 0);
    line_reset();
    at_send("+A2DPDISC");
    wait_response(RESPONSE_MS);
    for (uint32_t start = clock_ms();
         bt.a2dp >= A2DP_CONNECTED && !pm.held && clock_ms() - start < SWITCH_DROP_MS;)
        drain_for(50);
    step("ready", 0);
    return bt.a2dp < A2DP_CONNECTED;
}

/* The user's connect (bt.connect_mac, from the UI task). It ends in
 * handle_a2dp_stat (link up), on an ERR to AT+A2DPCONN, or in connect_check
 * (standby that stays, or no answer). */
static void connect_sequence(void)
{
    char mac[MAC_HEX + 1];
    int send = 0;
    uint32_t flags = cfw_irq_save();
    if (!bt.connect_sent) {
        str_append(mac, 0, sizeof(mac), bt.connect_mac);
        /* Linked meanwhile (the module's own reconnect, Connect to Last
         * Device): nothing to send. */
        send = mac[0] && !(bt.a2dp >= A2DP_CONNECTED && str_equal(mac, bt.link_mac));
        if (send) {
            bt.connect_sent = 1;
            bt.connect_ms = clock_ms();
            bt.connect_standby = 0;
        } else {
            bt.connect_mac[0] = 0;
        }
    }
    cfw_irq_restore(flags);
    if (!send)
        return;
    set_status("Connecting...");
    if (bt.a2dp >= A2DP_CONNECTED) {
        if (!drop_for_switch()) {
            set_status("Connect failed");
            connect_done(0);
            return;
        }
        bt.connect_ms = clock_ms(); /* CONNECT_MS counts from the page */
    }
    /* Only a refusal ends it here; with no answer yet, connect_check decides. */
    if (connect_mac(mac) == RESP_ERROR) {
        set_status("Connect failed");
        connect_done(0);
    }
}

/* Every pass of the worker loop: a connect that fell back to standby and
 * stayed there, or that the module never settled. Like autoconnect's wait:
 * the device is taken as not around. */
static void connect_check(void)
{
    if (!bt.connect_sent)
        return;
    uint32_t now = clock_ms();
    int standby = bt.connect_standby && now - bt.connect_standby_ms >= CONNECT_STANDBY_MS;
    if (!standby && now - bt.connect_ms < CONNECT_MS)
        return;
    uint32_t flags = cfw_irq_save();
    if (bt.a2dp < A2DP_CONNECTED && str_equal(bt.link_mac, bt.connect_mac))
        bt.link_mac[0] = 0;
    cfw_irq_restore(flags);
    set_status("Connect failed");
    connect_done(0);
}

/* Connect to Last Device: once Bluetooth is ready with no link, page the
 * paired devices in AT+PLIST order until one links. Nothing is stored on the
 * iPod; the module keeps the paired list (most recent first, if the firmware
 * orders it that way, so the last device usually links on the first try).
 * A device that is off makes +A2DPSTAT fall back to 1 (or never answer),
 * then the next one is tried. Any user request or a link the module raised
 * itself stops the walk. */
static void autoconnect_sequence(void)
{
    bt.autoconn_needed = 0;
    if (!bt.autoconn)
        return;
    drain_for(AUTOCONN_SETTLE_MS);
    for (unsigned slot = 0; slot < bt.device_count; slot++) {
        if (bt.a2dp >= A2DP_CONNECTING || bt.link_mac[0] || bt.requests ||
            bt.connect_mac[0] || bt.power_state != POWER_ON)
            return;
        if (!bt.devices[slot].paired)
            continue;
        char mac[MAC_HEX + 1];
        uint32_t flags = cfw_irq_save();
        str_append(mac, 0, sizeof(mac), bt.devices[slot].mac);
        cfw_irq_restore(flags);
        set_status("Reconnecting...");
        dbg.attempt = (uint8_t)(slot + 1);
        if (connect_mac(mac) != RESP_OK)
            continue;
        /* +A2DPSTAT=1 (standby) clears link_mac: that device is not around. */
        for (uint32_t start = clock_ms();
             clock_ms() - start < AUTOCONN_LINK_MS && bt.link_mac[0];) {
            drain_for(10);
            if (bt.a2dp >= A2DP_CONNECTED)
                return;
        }
        bt.link_mac[0] = 0;
    }
    set_status("Reconnect failed");
}

/* Ours (Disconnect, Forget, Forget All): the drop pauses but doesn't arm
 * resume-on-reconnect, and a drop an earlier one armed is forgotten. */
static void disconnect_sequence(void)
{
    if (bt.a2dp >= A2DP_CONNECTED)
        bt.user_drop = 1;
    resume_on_reconnect = 0;
    line_reset();
    at_send("+A2DPDISC");
    wait_response(RESPONSE_MS);
}

/* Forget This Device: drop the link first if it is this device, then delete
 * the pairing record by MAC (AT+PLIST=<MAC>). */
static void forget_sequence(void)
{
    step("PLIST=MAC", 0);
    if (bt.a2dp >= A2DP_CONNECTED && str_equal(bt.link_mac, bt.forget_mac))
        disconnect_sequence();
    char command[32];
    unsigned used = str_append(command, 0, sizeof(command), "+PLIST=");
    str_append(command, used, sizeof(command), bt.forget_mac);
    line_reset();
    at_send(command);
    if (wait_response(RESPONSE_MS) == RESP_OK) {
        remove_device(bt.forget_mac);
        set_status("Device forgotten");
        bt.forget_state = FORGET_READY;
    } else {
        set_status("Forget failed");
        bt.forget_state = FORGET_READY;
    }
    step("ready", 0);
}

/* Forget All Devices: AT+PLIST=0 clears every pairing record and the list.
 * The row's chosen event already popped back to the Bluetooth screen, so the
 * rows go away while Devices is not on screen (see drop_slot). */
static void forget_all_sequence(void)
{
    step("PLIST=0", 0);
    if (bt.a2dp >= A2DP_CONNECTED)
        disconnect_sequence();
    line_reset();
    at_send("+PLIST=0");
    if (wait_response(RESPONSE_MS) == RESP_OK) {
        forget_devices();
        set_status("All devices forgotten");
    } else {
        set_status("Forget failed");
    }
    bt.forget_all_busy = 0;
    step("ready", 0);
}

static void route_sequence(void)
{
    bt.route_needed = 0;
    line_reset();
    at_send("+AUDROUTE=1");
    if (wait_response(RESPONSE_MS) == RESP_OK)
        bt.routed = 1;
    else
        set_status("Audio route failed");
}

/* AT+CFM=<MAC>,1 accepts, ,0 refuses (AT ref 3.1.22: MAC first); the
 * reverse order is ERR002 and the pairing fails (seen with a laptop that
 * asks for numeric comparison, 2026-10-29). The module runs its default
 * SSP mode 2 (yes/no), which sends +PAIRREQ for a new device. */
static void pair_accept_sequence(void)
{
    char command[32];
    bt.pending_pair_accept = 0;
    unsigned used = str_append(command, 0, sizeof(command), "+CFM=");
    used = str_append(command, used, sizeof(command), bt.pair_mac);
    str_append(command, used, sizeof(command), bt.pair_accept ? ",1" : ",0");
    line_reset();
    at_send(command);
    wait_response(RESPONSE_MS);
}

#ifdef CFW_BT_COMPANION
/* Enable BLE toggled (bt.ble holds the wanted value): configure_module
 * writes the profile and the module restarts, as for an Audio Source change;
 * the power-on tail reconnects. */
static void ble_sequence(void)
{
    if (!cfw_bt_uart_is_open()) {
        bt.ble_change = 0;
        return;
    }
    bt.ble_change = 1;
    set_power(POWER_STARTING);
    set_status("Reconfiguring...");
    finish_power_on();
}
#endif

static void source_sequence(void)
{
    if (!cfw_bt_uart_is_open()) {
        bt.source_change = 0;
        return;
    }
    /* configure_module() writes bt.source to AT+I2SCFG (source_change) and
     * reboots the module, which drops the link. The power-on tail re-reads
     * the link state and, with Connect to Last Device on, reconnects. */
    bt.source_change = 1;
    set_power(POWER_STARTING);
    set_status("Reconfiguring...");
    finish_power_on();
}

/* The headset hasn't told its level SPKVOL_ASK_MS into the link: ask once.
 * The answer is a +SPKVOL line (handle_spkvol). */
static void volume_ask(void)
{
    if (vol.reported || vol.asked || (bt.avrcp && bt.avrcp < 3) ||
        clock_ms() - vol.link_ms < SPKVOL_ASK_MS)
        return;
    vol.asked = 1;
    if (power_mode() == 3) /* light sleep: module traffic would wake the iPod */
        return;
    step("SPKVOL", 0);
    line_reset();
    if (at_send("+SPKVOL"))
        wait_response(RESPONSE_MS);
    step("ready", 0);
}

/* Every pass of the worker loop while a link is up: read the iPod volume
 * (getters only, safe here) and send AT+ABSVOL=<0..127> on change. A new
 * link sends nothing: the level the iPod has then counts as sent. */
static void volume_forward(void)
{
    volume_ask();
    /* The headset's level is on its way to the iPod (UI task); a message
     * that never arrives must not stop the forwarding for good. */
    if (vol.pending >= 0 && clock_ms() - vol.pending_ms < VOLUME_PENDING_MS)
        return;
    vol.pending = -1;
    /* Absolute volume is AVRCP: after a new link it was refused with ERR003
     * until +AVRCPSTAT=3 (device Log, 2026-11-03). Known down: wait. Refused:
     * try again after ABSVOL_RETRY_MS, or at once when AVRCP comes up. */
    if (bt.avrcp && bt.avrcp < 3)
        return;
    if (vol.refused && clock_ms() - vol.absvol_ms < ABSVOL_RETRY_MS)
        return;
    void *volume = osos_volume_peek();
    if (!volume)
        return;
    uint32_t level = osos_volume_level(volume);
    uint32_t max = osos_volume_max(volume);
    if (!max)
        return;
    if (level > max)
        level = max;
    vol.level = (uint16_t)level;
    vol.max = (uint16_t)max;
    int value = (int)((level * ABSVOL_MAX + max / 2) / max);
    if (vol.adopt) {
        vol.adopt = 0;
        vol.sent = (int16_t)value;
        return;
    }
    if (value == vol.sent && !vol.resend && !vol.refused)
        return;
    vol.resend = 0;
    vol.sent = (int16_t)value;

    char command[24], digits[4];
    unsigned n = 0;
    do {
        digits[n++] = (char)('0' + value % 10);
        value /= 10;
    } while (value && n < sizeof(digits));
    unsigned used = str_append(command, 0, sizeof(command), "+ABSVOL=");
    while (n && used + 1 < sizeof(command))
        command[used++] = digits[--n];
    command[used] = 0;

    step("ABSVOL", 0);
    line_reset();
    vol.absvol_sent = 1;
    vol.absvol_ms = clock_ms();
    enum response result = at_send(command) ? wait_response(RESPONSE_MS) : RESP_TIMEOUT;
    vol.refused = (uint8_t)(result == RESP_ERROR);
    vol.absvol_ms = clock_ms();
    step("ready", 0);
}

/* --- worker task --------------------------------------------------------- */

/* The worker. cfw_bt_start (CFW_EXTRA start) or the first Power tap spawns it
 * through ensure_task (bt_menu.c). */
void cfw_bt_task(int argc, char **argv)
{
    (void)argc;
    (void)argv;
    hold_at_start();
    cfw_bt_uart_wake_init();
#ifdef CFW_BT_LOGGING
    int taken_logged = 0;
#endif
    for (;;) {
#ifdef CFW_BT_LOGGING
        /* UCON no longer ours with the port open: iAP opened it (F5, or
         * S_ACC_REINIT after a deep-sleep wake). */
        if (cfw_bt_uart_taken() != taken_logged) {
            uint32_t ucon, pcon0, ufstat;
            cfw_bt_uart_regs(&ucon, &pcon0, &ufstat);
            taken_logged = !taken_logged;
            log_event(taken_logged ? "taken" : "untaken", ucon, LOG_NONE);
        }
#endif
        /* Disk mode first: nothing else runs in it, holds and their release
         * (the start-up check) included. At a boot on USB the release came
         * up while OSOS was in disk mode and the iPod then didn't leave it
         * when unplugged (device, 2026-11-01). Requests stay queued. */
        if (disk_mode_check()) {
            /* A plain sleep: nothing drains the receive ring in disk mode,
             * and idle()'s wait returns at once while it holds bytes, so a
             * module line spun the worker at the USB task's priority and
             * disk mode never came up (2026-11-02, a wake by USB). */
            refresh_check();
            osos_task_sleep(IDLE_CLOSED_TICKS);
            dbg.heartbeat += IDLE_CLOSED_TICKS;
            continue;
        }
        hold_check();
        osos_output_lock(cfw_bt_output_active());
        resync_check();
        uint32_t pending = request_latch();
        if (pm.held) /* these would reopen UART0 */
            pending &= ~(uint32_t)(REQ_SYNC | REQ_POWER_ON | REQ_SOURCE);
        if (pending & REQ_SYNC)
            sync_sequence(SYNC_FOLLOW);
        if (pending & REQ_POWER_ON)
            power_on_sequence();
        if (pending & REQ_POWER_OFF)
            power_off_sequence();
        if (pending & REQ_SOURCE)
            source_sequence();
#ifdef CFW_BT_COMPANION
        if (pm.held) /* reopens UART0 too */
            pending &= ~(uint32_t)REQ_BLE;
        if (pending & REQ_BLE)
            ble_sequence();
#endif
        if ((pending & REQ_SEARCH) && cfw_bt_uart_is_open())
            search_sequence((pending & REQ_CONNECT) != 0);
        if ((pending & REQ_CONNECT) && cfw_bt_uart_is_open())
            connect_sequence();
        if ((pending & REQ_DISCONNECT) && cfw_bt_uart_is_open())
            disconnect_sequence();
        if ((pending & REQ_FORGET) && cfw_bt_uart_is_open())
            forget_sequence();
        if ((pending & REQ_FORGET_ALL) && cfw_bt_uart_is_open())
            forget_all_sequence();
        if ((pending & REQ_NAME) && cfw_bt_uart_is_open())
            name_change_sequence();
        if ((pending & REQ_AUTOCONN) && cfw_bt_uart_is_open()) {
            autoconn_write_sequence();
            bt.autoconn_needed = bt.autoconn;
            prefs_store();
        }

        if (cfw_bt_uart_is_open()) {
            while (line_pump()) {
                handle_unsolicited(bt.line);
                line_reset();
            }
            if (bt.pending_pair_accept)
                pair_accept_sequence();
#ifdef CFW_BT_COMPANION
            gatt_push_check();
            gatt_service();
#endif
            if (bt.route_needed)
                route_sequence();
            if (bt.info_needed)
                info_sequence();
            connect_check();
            module_page_check();
            search_repeat_check();
            link_poll();
#ifdef CFW_BT_SIGNAL
            rssi_poll();
#endif
            if (bt.autoconn_needed && bt.power_state == POWER_ON)
                autoconnect_sequence();
            if (bt.a2dp >= A2DP_CONNECTED)
                volume_forward();
        }
        volume_link_check();
        idle();
    }
}

/* --- public state predicate ---------------------------------------------- */

int cfw_bt_output_active(void)
{
    /* The resampler-lock shims call this on every music track-bind; keep
     * it cheap -- volatile byte reads, no locks. The module takes I2S as
     * a 44.1 kHz slave (I2SCFG_I2S), so the lock must already hold on
     * the bind that starts the stream: gate on an A2DP link (connected,
     * paused or streaming) with I2S selected, not on +A2DPSTAT=5. */
    return bt.source == SOURCE_I2S && bt.a2dp >= A2DP_CONNECTED;
}

int cfw_bt_radio_on(void)
{
    return bt.power_state == POWER_ON;
}
