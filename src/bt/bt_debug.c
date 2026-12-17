/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Bluetooth > Debug and > Log pages.
 *
 * As plugins this file is built twice. In the Bluetooth plugin it is only
 * the log's producers' end: log_line hands a line to cfw_bt_log_hook, which
 * is 0 until the debug sidecar is loaded. In the sidecar (CFW_BT_SIDECAR,
 * bt_sidecar.c) it is everything a debug build has here, the log's ring and
 * both pages' text, reading the worker's state through the plugin's debug
 * interface (bt_sidecar.h turns the names used below into reads of it). */

#include "bt_internal.h"
#include "bt_uart.h"
#include "osos.h"
#include "extra.h" /* CFW_DISK_MODE_ADDR */
#if defined(CFW_BT_SIDECAR)
#include "bt_sidecar.h"
#endif

#if defined(CFW_PLUGIN) && !defined(CFW_BT_SIDECAR)
void (*volatile cfw_bt_log_hook)(const char *prefix, const char *text);

void log_line(const char *prefix, const char *text)
{
    void (*hook)(const char *, const char *) = cfw_bt_log_hook;
    if (hook)
        hook(prefix, text);
}
#endif

#ifdef CFW_DEBUG_UI
/* Bluetooth > Log (debug builds): the last LOG_ENTRIES lines of UART
 * traffic: "AT..." what we sent, anything else what the module said (its
 * lines never start with AT), and "# " events, each with its time
 * (clock_ms). Written by the BT task (a few events by the UI task), read by
 * the render task (page and file); a torn line is fine. */
enum { LOG_ENTRIES = 128, LOG_TEXT = 63 };
static struct {
    struct {
        uint32_t tick; /* clock_ms */
        char text[LOG_TEXT + 1];
    } entry[LOG_ENTRIES];
    volatile uint16_t next;    /* oldest entry, overwritten next */
    volatile uint32_t written; /* entries logged so far */
} at_log;

void log_line(const char *prefix, const char *text)
{
    if (!prefix[0] && !text[0])
        return; /* the blank line before each module reply */
    unsigned slot = at_log.next;
    at_log.entry[slot].tick = clock_ms();
    char *line = at_log.entry[slot].text;
    unsigned used = str_append(line, 0, LOG_TEXT + 1, prefix);
    str_append(line, used, LOG_TEXT + 1, text);
    at_log.next = (uint16_t)((slot + 1) % LOG_ENTRIES);
    at_log.written++;
}

#endif

#ifdef CFW_BT_LOGGING
static unsigned append_dec(char *dst, unsigned used, unsigned cap, uint32_t value)
{
    char digits[10];
    unsigned n = 0;
    do {
        digits[n++] = (char)('0' + value % 10);
        value /= 10;
    } while (value);
    while (n && used + 1 < cap)
        dst[used++] = digits[--n];
    dst[used < cap ? used : cap - 1] = 0;
    return used;
}

/* "# <text> <a>", and " <b>" unless b is LOG_NONE; decimal. */
void log_event(const char *text, uint32_t a, uint32_t b)
{
#if defined(CFW_PLUGIN) && !defined(CFW_BT_SIDECAR)
    if (!cfw_bt_log_hook)
        return;
#endif
    char line[CFW_BT_DEBUG_COLS + 1];
    unsigned used = str_append(line, 0, sizeof(line), text);
    used = str_append(line, used, sizeof(line), " ");
    used = append_dec(line, used, sizeof(line), a);
    if (b != LOG_NONE) {
        used = str_append(line, used, sizeof(line), " ");
        append_dec(line, used, sizeof(line), b);
    }
    log_line("# ", line);
}
#endif

#if !defined(CFW_PLUGIN) || defined(CFW_BT_SIDECAR) /* the pages: not in the plugin itself */
struct dump {
    volatile char *buf;
    unsigned pos, line_end;
    unsigned bytes; /* the placeholder's size: no newline after its last row */
};

/* Characters a fixed-width field lost to the line width: a layout bug the
 * host test catches (a "z:" field once vanished this way). Text that is meant
 * to be cut (status, names, the last module line) goes through dump_fit. */
unsigned cfw_bt_debug_clipped;

static void dump_char(struct dump *d, char c)
{
    if (d->pos < d->line_end)
        d->buf[d->pos++] = c;
    else
        cfw_bt_debug_clipped++;
}

static void dump_str(struct dump *d, const char *text)
{
    while (*text)
        dump_char(d, *text++);
}

/* Fixed-width decimal, saturating at all nines. */
static void dump_dec(struct dump *d, uint32_t value, unsigned digits)
{
    uint32_t limit = 1;
    for (unsigned i = 0; i < digits; i++)
        limit *= 10;
    if (value >= limit)
        value = limit - 1;
    for (uint32_t scale = limit / 10; scale; scale /= 10)
        dump_char(d, (char)('0' + value / scale % 10));
}

static void dump_dec_or_dash(struct dump *d, int32_t value, unsigned digits)
{
    if (value < 0) {
        while (digits--)
            dump_char(d, '-');
    } else {
        dump_dec(d, (uint32_t)value, digits);
    }
}

static void dump_hex(struct dump *d, uint32_t value, unsigned digits)
{
    static const char hex[] = "0123456789ABCDEF";
    while (digits--)
        dump_char(d, hex[(value >> (digits * 4)) & 0xF]);
}

/* Text cut at the end of the line. The Legal font has no '=' or '<': ':'.
 * Returns the part that didn't fit. */
static const char *dump_fit(struct dump *d, const char *text)
{
    for (; *text && d->pos < d->line_end; text++) {
        char c = *text;
        dump_char(d, c == '=' || c == '<' ? ':' : c >= ' ' && c < 0x7f ? c : '.');
    }
    return text;
}

/* Pads the current line with spaces and starts the next one. */
static void dump_line(struct dump *d)
{
    while (d->pos < d->line_end)
        d->buf[d->pos++] = ' ';
    if (d->line_end < d->bytes)
        d->buf[d->pos++] = '\n';
    d->line_end = d->pos + CFW_BT_DEBUG_COLS;
}

/* CFW_BT_DEBUG_LINES lines of CFW_BT_DEBUG_COLS characters, newline-separated:
 *   Ready (I2S)              status
 *   w:042 t:310 ready #2     idle waits woken early / run out (step 3), then
 *                            what the BT task is doing / waiting for
 *   ds:07 pf:339 i2:7        last AT+DEVSTAT / +PROFILE / +I2SCFG replies
 *   ac:032 m:4 z:030 s:01    +AUTOCONN reply, OSOS power mode (4 running,
 *                            3 light sleep, 1/2 sleep/off), 2.0.4: minutes
 *                            from hold Play to deep sleep (0 = never),
 *                            sleeps seen
 *   rx:00012 i:0003 o:0 f:0  UART bytes in, UART0 interrupts, ring drops,
 *                            interrupts handed to Apple's handler (F5)
 *   ok:00 to:03 wf:00 ue:00  OKs, reply timeouts, TX stalls, UERSTAT bits
 *   rx: +A2DPSTAT:3          last line from the module
 *   v:128/256>064 h:05 b:05  iPod volume level/max, AT+ABSVOL sent ("---"
 *                            none), headset volume (+SPKVOL, "--" none),
 *                            headset buttons pressed
 *   1 PC 1C5CF226D773 iPhon  device slots: P paired, C linked, MAC, name;
 *   ...                      "-" when empty
 * Values never show "--" as data: "--" / "---" means not seen yet. */
#ifdef CFW_DEBUG_UI
/* "SSSS.s": clock_ms in seconds, mod 10000. */
static unsigned format_tick(char *out, uint32_t ms)
{
    uint32_t tenths = ms / 100 % 100000;
    out[0] = (char)('0' + tenths / 10000 % 10);
    out[1] = (char)('0' + tenths / 1000 % 10);
    out[2] = (char)('0' + tenths / 100 % 10);
    out[3] = (char)('0' + tenths / 10 % 10);
    out[4] = '.';
    out[5] = (char)('0' + tenths % 10);
    return 6;
}

/* Bluetooth > Log: newest entry first, so the latest shows without
 * scrolling; "SSSS.s text", the rest of a long entry on rows indented by
 * two spaces. Entries that don't fit in CFW_BT_LOG_ROWS rows are left out. */
void cfw_bt_log_dump(volatile char *buf)
{
    struct dump d = { buf, 0, CFW_BT_DEBUG_COLS, CFW_BT_LOG_BYTES };
    unsigned rows = 0, newest = at_log.next;
    for (unsigned i = 1; i <= LOG_ENTRIES && rows < CFW_BT_LOG_ROWS; i++) {
        unsigned slot = (newest + LOG_ENTRIES - i) % LOG_ENTRIES;
        const char *text = at_log.entry[slot].text;
        if (!text[0])
            break; /* not written yet */
        char stamp[8];
        stamp[format_tick(stamp, at_log.entry[slot].tick)] = 0;
        dump_str(&d, stamp);
        dump_char(&d, ' ');
        for (;;) {
            text = dump_fit(&d, text);
            dump_line(&d);
            if (!*text || ++rows >= CFW_BT_LOG_ROWS)
                break;
            dump_str(&d, "  ");
        }
        if (!*text)
            rows++;
    }
    while (rows++ < CFW_BT_LOG_ROWS)
        dump_line(&d);
}

#if defined(OSOS_FILE_WRITE) && defined(CFW_BT_LOG_FILE)
/* build.py --bt-log, 2.0.4: the log, oldest first and not cut, in
 * iPod_Control\Device\CFWBTnn.TXT: the first free nn (00..99, else 99) per
 * boot, a fixed LOG_FILE_BYTES, space-padded. The render task calls this
 * every pass; it writes at most every LOG_SAVE_MS and only when the log
 * grew. Never while OSOS sleeps or powers down, in disk mode
 * (the host has the disk) or before the database is up. FS calls as
 * Preferences_Save makes them (osos.h). */
enum { LOG_FILE_BYTES = 12288, LOG_SAVE_MS = 5000 };
static char log_file[LOG_FILE_BYTES];
static struct osos_path log_path; /* BSS: the text's tail stays zero */
static int8_t log_number = -1;    /* nn for this boot, -1 not chosen yet */
static uint32_t log_saved;        /* at_log.written at the last save */
static uint32_t log_save_ms;

static void log_path_set(unsigned n)
{
    unsigned used = str_append(log_path.text, 0, sizeof(log_path.text),
                               "iPod_Control\\Device\\CFWBT");
    log_path.text[used++] = (char)('0' + n / 10 % 10);
    log_path.text[used++] = (char)('0' + n % 10);
    str_append(log_path.text, used, sizeof(log_path.text), ".TXT");
}

static unsigned file_put(volatile char *out, unsigned pos, const char *text)
{
    while (*text && pos < LOG_FILE_BYTES - 1)
        out[pos++] = *text++;
    return pos;
}

void cfw_bt_log_save(void)
{
    uint32_t now = clock_ms();
    if (now - log_save_ms < LOG_SAVE_MS)
        return;
    log_save_ms = now;
    uint32_t written = at_log.written;
    int8_t mode = power_mode();
    if (written == log_saved || (mode >= 1 && mode <= 3) ||
        *(volatile uint32_t *)CFW_DISK_MODE_ADDR == CFW_DISK_MODE_ACTIVE ||
        !osos_media_browser_ready())
        return;
    int handle = -1;
    if (log_number < 0) {
        unsigned n = 0;
        for (; n < 99; n++) {
            log_path_set(n);
            if (osos_file_open(&log_path, 1, &handle) != 0)
                break; /* free */
            osos_file_close(handle);
        }
        log_number = (int8_t)n;
        log_path_set(n);
    }

    volatile char *out = log_file; /* volatile: no memset for the padding */
    char stamp[8];
    unsigned pos = file_put(out, 0, "# CFW BT log, debug build. SSSS.s = seconds since boot "
                                    "(SoC microsecond timer). Oldest first.\n");
    unsigned oldest = at_log.next;
    for (unsigned i = 0; i < LOG_ENTRIES; i++) {
        unsigned slot = (oldest + i) % LOG_ENTRIES;
        if (!at_log.entry[slot].text[0])
            continue;
        stamp[format_tick(stamp, at_log.entry[slot].tick)] = 0;
        pos = file_put(out, pos, stamp);
        pos = file_put(out, pos, " ");
        pos = file_put(out, pos, at_log.entry[slot].text);
        pos = file_put(out, pos, "\n");
    }
    while (pos < LOG_FILE_BYTES - 1)
        out[pos++] = ' ';
    out[pos] = '\n';

    if (osos_file_open(&log_path, 2, &handle) != 0)
        return;
    osos_file_write(handle, log_file, LOG_FILE_BYTES);
    osos_file_close(handle);
    log_saved = written;
}
#else
void cfw_bt_log_save(void) {}
#endif
#endif

void cfw_bt_debug_dump(volatile char *buf)
{
#if defined(CFW_BT_SIDECAR) /* the name is the struct's too: no macro for it */
    volatile struct cfw_bt_uart_stats *u = cfw_bt_debug_state->uart_stats;
#else
    volatile struct cfw_bt_uart_stats *u = &cfw_bt_uart_stats;
#endif
    struct dump d = { buf, 0, CFW_BT_DEBUG_COLS, CFW_BT_DEBUG_BYTES };

    dump_fit(&d, bt.status[0] ? bt.status + 8 : "-"); /* skip "Status: " */
    dump_line(&d);
    /* Idle waits ended early (UART0 interrupt or a UI request), then the step. */
    dump_str(&d, "w:");
    dump_dec(&d, u->wakes, 3);
    dump_str(&d, " t:");
    dump_dec(&d, u->timeouts, 3);
    dump_char(&d, ' ');
    dump_fit(&d, dbg.step);
    if (dbg.attempt) {
        dump_str(&d, " #");
        dump_dec(&d, dbg.attempt, 1);
    }
    dump_line(&d);
    dump_str(&d, "ds:");
    dump_dec_or_dash(&d, dbg.last_devstat, 2);
    dump_str(&d, " pf:");
    dump_dec_or_dash(&d, dbg.last_profile, 3);
    dump_str(&d, " i2:");
    dump_dec_or_dash(&d, dbg.last_i2scfg, 1);
    dump_line(&d);
    dump_str(&d, "ac:");
    dump_dec_or_dash(&d, dbg.last_autoconn, 3);
    dump_str(&d, " m:");
    dump_dec(&d, (uint32_t)(uint8_t)power_mode(), 1);
#ifdef OSOS_DEEP_SLEEP_MINUTES
    dump_str(&d, " z:");
    dump_dec(&d, *(const volatile uint32_t *)OSOS_DEEP_SLEEP_MINUTES, 3);
#endif
    dump_str(&d, " s:");
    dump_dec(&d, pm.sleeps, 2);
    dump_line(&d);
    /* Received bytes, UART0 interrupts handled, bytes the ring dropped,
     * interrupts passed on to Apple's handler. */
    dump_str(&d, "rx:");
    dump_dec(&d, u->rx, 5);
    dump_str(&d, " i:");
    dump_dec(&d, u->irqs, 4);
    dump_str(&d, " o:");
    dump_dec(&d, u->ring_overruns, 1);
    dump_str(&d, " f:");
    dump_dec(&d, u->foreign_irqs, 1);
    dump_line(&d);
    dump_str(&d, "ok:");
    dump_dec(&d, dbg.ok, 2);
    dump_str(&d, " to:");
    dump_dec(&d, dbg.timeouts, 2);
    dump_str(&d, " wf:");
    dump_dec(&d, dbg.write_fails, 2);
    dump_str(&d, " ue:");
    dump_hex(&d, u->errors, 2);
    dump_line(&d);
    dump_str(&d, "rx: ");
    dump_fit(&d, dbg.last[0] ? dbg.last : "-");
    dump_line(&d);
    dump_str(&d, "v:");
    dump_dec(&d, vol.level, 3);
    dump_char(&d, '/');
    dump_dec(&d, vol.max, 3);
    dump_char(&d, '>');
    if (vol.sent < 0)
        dump_str(&d, "---");
    else
        dump_dec(&d, (uint32_t)vol.sent, 3);
    dump_str(&d, " h:");
    dump_dec_or_dash(&d, vol.headset, 2);
    dump_str(&d, " b:");
    dump_dec(&d, remote_presses, 2);
    dump_line(&d);
    /* The first DEVICE_ROWS of DEVICE_SLOTS remembered devices: P paired,
     * F found by this search, C linked. */
    for (unsigned slot = 0; slot < DEVICE_ROWS; slot++) {
        const struct device_slot *device = &bt.devices[slot];
        dump_dec(&d, slot + 1, 1);
        if (!device->present) {
            dump_str(&d, " -");
        } else {
            dump_char(&d, ' ');
            dump_char(&d, device->paired ? 'P' : device->found ? 'F' : '.');
            dump_char(&d, str_equal(device->mac, bt.link_mac) ? 'C' : '.');
            dump_char(&d, ' ');
            dump_str(&d, device->mac);
            dump_char(&d, ' ');
            dump_fit(&d, device->name);
        }
        dump_line(&d);
    }
}
#endif
