/* SPDX-License-Identifier: GPL-3.0-or-later */
/* build.py --demo: a pretend FSC-BT1036 behind bt_uart.h, in place of the
 * dock UART, so the whole Bluetooth workflow runs on an iPod with no module
 * wired: Bluetooth on, Search, connect (which pairs), a device's page,
 * Disconnect, Forget, the Settings rows. The worker (bt.c) is the real one
 * and sends its real AT commands; this answers them as the module does
 * (after tests/host/fake.c's scripted module), with the delays of a radio:
 * search results come in over a few seconds, a connect pages for a moment.
 * Nothing touches the UART. The pairings last until the iPod restarts. */

#include "bt_internal.h"
#include "bt_uart.h"
#include "osos.h"

/* What a search finds; the last one is out of range, so its connect fails.
 * rssi is AT+RSSI's value on the module's own scale (bt.c signal_bars_for:
 * 0 = fine, 4..6 up close, -7 a few metres away), not dBm: the headphones
 * show 4-5 bars, the speaker 2-3. */
#define OUT_OF_RANGE (-128)
static const struct demo_device {
    const char *mac, *name;
    int8_t rssi;
} nearby[] = {
    {"D0D0D0000001", "Demo Headphones", 2},
    {"D0D0D0000002", "Demo Speaker", -16},
    {"D0D0D0000003", "Demo Car Kit", OUT_OF_RANGE},
};
enum { NEARBY = sizeof nearby / sizeof nearby[0] };

/* Delays, ms: a reply, each search result, the end of a search, a page. */
enum { REPLY_MS = 20, SCAN_STEP_MS = 900, SCAN_END_MS = 1200, PAGE_MS = 1500, PAGE_FAIL_MS = 4000 };

static struct {
    uint8_t radio, a2dp, autoconn, paired[NEARBY];
    int link; /* the linked device, -1 none */
    uint16_t profile, i2scfg;
    char name[NAME_LEN + 1];
} module = {.autoconn = 1, .link = -1, .profile = 320, .i2scfg = 7, .name = "FSC-BT1036-DEMO"};

/* Replies waiting for their time, in order. */
enum { QUEUE = 24, LINE = 72 };
static struct {
    uint32_t due;
    char text[LINE];
} queue[QUEUE];
static unsigned queued, taken; /* pushed / popped */
static uint32_t last_due;
static char line[LINE + 2]; /* the reply being read, with its "\r\n" */
static const char *reading;
static char command[160];
static unsigned command_len;
static volatile uint8_t open, woken;

volatile struct cfw_bt_uart_stats cfw_bt_uart_stats;

/* A reply line, built in parts. */
struct text {
    char s[LINE];
    unsigned n;
};

/* Empty (not a zero fill, which would need memset). */
static struct text *begin(struct text *t)
{
    t->n = 0;
    t->s[0] = 0;
    return t;
}

static struct text *add(struct text *t, const char *part)
{
    t->n = str_append(t->s, t->n, LINE, part);
    return t;
}

static struct text *add_number(struct text *t, int value)
{
    char digits[12];
    unsigned d = 0, magnitude = value < 0 ? (unsigned)-value : (unsigned)value;
    if (value < 0)
        add(t, "-");
    do
        digits[d++] = (char)('0' + magnitude % 10);
    while ((magnitude /= 10) && d < sizeof digits);
    while (d && t->n + 1 < LINE)
        t->s[t->n++] = digits[--d], t->s[t->n] = 0;
    return t;
}

static int due(uint32_t at)
{
    return (int32_t)(clock_ms() - at) >= 0;
}

/* `text` `delay` ms after the reply before it. */
static void say(uint32_t delay, const char *text)
{
    if (queued - taken >= QUEUE)
        return;
    uint32_t now = clock_ms();
    last_due = ((int32_t)(last_due - now) > 0 ? last_due : now) + delay;
    queue[queued % QUEUE].due = last_due;
    str_append(queue[queued % QUEUE].text, 0, LINE, text);
    queued++;
}

static void say_number(uint32_t delay, const char *prefix, int value)
{
    struct text t;
    say(delay, add_number(add(begin(&t), prefix), value)->s);
}

static void set_a2dp(uint32_t delay, int code)
{
    module.a2dp = (uint8_t)code;
    if (code < 3)
        module.link = -1;
    say_number(delay, "+A2DPSTAT=", code);
}

static void say_linked(uint32_t delay)
{
    struct text t;
    say(delay, add(add(add(add(begin(&t), "+A2DPDEV="), nearby[module.link].mac), ","),
                   nearby[module.link].name)->s);
}

static int number(const char *s)
{
    int n = 0;
    while (*s >= '0' && *s <= '9')
        n = n * 10 + (*s++ - '0');
    return n;
}

static int device(const char *mac)
{
    for (unsigned i = 0; i < NEARBY; i++)
        if (str_prefix(mac, nearby[i].mac))
            return (int)i;
    return -1;
}

static void module_command(const char *at)
{
    if (!str_prefix(at, "AT"))
        return;
    const char *c = at + 2;
    struct text t;
    begin(&t);
#define IS(text) str_equal(c, text)
#define HAS(text) str_prefix(c, text)
#define ARG(text) (c + sizeof(text) - 1)
    if (IS("")) {
        say(REPLY_MS, "OK");
    } else if (IS("+DEVSTAT")) {
        say_number(REPLY_MS, "+DEVSTAT=", module.radio ? 7 : 0);
        say(REPLY_MS, "OK");
    } else if (IS("+PROFILE")) {
        say_number(REPLY_MS, "+PROFILE=", module.profile);
        say(REPLY_MS, "OK");
    } else if (HAS("+PROFILE=")) {
        module.profile = (uint16_t)number(ARG("+PROFILE="));
        say(REPLY_MS, "OK");
    } else if (IS("+I2SCFG")) {
        say_number(REPLY_MS, "+I2SCFG=", module.i2scfg);
        say(REPLY_MS, "OK");
    } else if (HAS("+I2SCFG=")) {
        module.i2scfg = (uint16_t)number(ARG("+I2SCFG="));
        say(REPLY_MS, "OK");
    } else if (IS("+REBOOT")) {
        module.a2dp = 1;
        module.link = -1;
        say(REPLY_MS, "OK");
    } else if (IS("+AUTOCONN")) {
        say_number(REPLY_MS, "+AUTOCONN=", module.autoconn);
        say(REPLY_MS, "OK");
    } else if (HAS("+AUTOCONN=")) {
        int n = number(ARG("+AUTOCONN="));
        if (n)
            module.autoconn = (uint8_t)(n > 255 ? 255 : n);
        say(REPLY_MS, n ? "OK" : "ERR002");
    } else if (IS("+NAME")) {
        say(REPLY_MS, add(add(&t, "+NAME="), module.name)->s);
        say(REPLY_MS, "OK");
    } else if (HAS("+NAME=")) {
        const char *name = ARG("+NAME=");
        unsigned n = 0;
        while (name[n] && name[n] != ',' && n < NAME_LEN)
            module.name[n] = name[n], n++;
        module.name[n] = 0;
        say(REPLY_MS, "OK");
    } else if (IS("+BTEN=1")) {
        module.radio = 1;
        say(REPLY_MS, "OK");
    } else if (IS("+BTEN=0")) {
        module.radio = 0;
        if (module.a2dp >= 3)
            set_a2dp(REPLY_MS, 1);
        module.a2dp = 0;
        say(REPLY_MS, "OK");
    } else if (IS("+PLIST")) {
        int index = 0;
        for (unsigned i = 0; i < NEARBY; i++) {
            if (!module.paired[i])
                continue;
            add_number(add(begin(&t), "+PLIST="), ++index);
            say(REPLY_MS, add(add(add(add(&t, ",320,"), nearby[i].mac), ","), nearby[i].name)->s);
        }
        say(REPLY_MS, "+PLIST=E");
        say(REPLY_MS, "OK");
    } else if (IS("+PLIST=0")) {
        for (unsigned i = 0; i < NEARBY; i++)
            module.paired[i] = 0;
        say(REPLY_MS, "OK");
    } else if (HAS("+PLIST=")) {
        int i = device(ARG("+PLIST="));
        if (i >= 0)
            module.paired[i] = 0;
        say(REPLY_MS, "OK");
    } else if (IS("+A2DPINFO")) {
        if (module.a2dp >= 3)
            say_linked(REPLY_MS);
        say_number(REPLY_MS, "+A2DPSTAT=", module.a2dp ? module.a2dp : 1);
        say(REPLY_MS, "OK");
    } else if (IS("+SCAN=0")) {
        say(REPLY_MS, "OK");
    } else if (HAS("+SCAN=")) {
        say(REPLY_MS, "OK");
        say(REPLY_MS, "+SCAN=S");
        for (unsigned i = 0; i < NEARBY; i++) {
            add_number(add(begin(&t), "+SCAN="), (int)i + 1);
            add(add(add(add(&t, ",-60,0,"), nearby[i].mac), ","), nearby[i].name);
            say(SCAN_STEP_MS, add(&t, ",240404")->s);
        }
        say(SCAN_END_MS, "+SCAN=E");
    } else if (HAS("+A2DPCONN=")) {
        int i = device(ARG("+A2DPCONN="));
        say(REPLY_MS, "OK");
        set_a2dp(REPLY_MS, 2);
        if (i >= 0 && nearby[i].rssi != OUT_OF_RANGE) {
            module.paired[i] = 1;
            module.link = i;
            module.a2dp = 3;
            say_number(PAGE_MS, "+A2DPSTAT=", 3);
            say_linked(REPLY_MS);
        } else {
            set_a2dp(PAGE_FAIL_MS, 1);
        }
    } else if (IS("+A2DPDISC")) {
        say(REPLY_MS, "OK");
        if (module.a2dp >= 3)
            set_a2dp(REPLY_MS, 1);
    } else if (HAS("+RSSI=")) {
        int i = device(ARG("+RSSI="));
        if (i >= 0 && i == module.link) {
            int jitter = (int)(clock_ms() / 1000 % 7) - 3; /* the bars move a little */
            say(REPLY_MS, "OK");
            add(add(add(&t, "+RSSI="), nearby[i].mac), ",");
            say(REPLY_MS, add_number(&t, nearby[i].rssi + jitter)->s);
        } else {
            say(REPLY_MS, "ERR001");
        }
    } else if (IS("+AUDROUTE=1")) {
        say(REPLY_MS, "OK");
        if (module.a2dp >= 3)
            set_a2dp(REPLY_MS, 5);
    } else if (IS("+COD")) {
        say(REPLY_MS, "+COD=240404");
        say(REPLY_MS, "OK");
    } else if (IS("+PAIR")) {
        say(REPLY_MS, "+PAIR=3");
        say(REPLY_MS, "OK");
    } else if (HAS("+COD=") || HAS("+PAIR=") || HAS("+CFM=") || HAS("+ABSVOL=") ||
               IS("+BAUD=115200") || IS("+SSP=1")) {
        say(REPLY_MS, "OK");
    } else {
        say(REPLY_MS, "ERR001");
    }
#undef IS
#undef HAS
#undef ARG
}

/* --- bt_uart.h ------------------------------------------------------------ */

void cfw_bt_uart_open(enum cfw_bt_baud baud)
{
    cfw_bt_uart_stats.baud = (uint8_t)baud;
    open = 1;
}

void cfw_bt_uart_set_baud(enum cfw_bt_baud baud)
{
    cfw_bt_uart_stats.baud = (uint8_t)baud;
}

void cfw_bt_uart_close(void)
{
    open = 0;
}

void cfw_bt_uart_hand_to_iap(void)
{
    open = 0;
}

int cfw_bt_uart_is_open(void)
{
    return open;
}

int cfw_bt_uart_taken(void)
{
    return 0;
}

int cfw_bt_uart_rx_buffered(void)
{
    return open;
}

static int reply_waiting(void)
{
    return (reading && *reading) || (queued != taken && due(queue[taken % QUEUE].due));
}

int cfw_bt_uart_read(void)
{
    if (!open || !reply_waiting())
        return -1;
    if (!reading || !*reading) {
        unsigned used = str_append(line, 0, sizeof line, queue[taken % QUEUE].text);
        str_append(line, used, sizeof line, "\r\n");
        taken++;
        reading = line;
    }
    cfw_bt_uart_stats.rx++;
    return (uint8_t)*reading++;
}

/* A command line ends with "\r\n" (at_send). */
int cfw_bt_uart_write(uint8_t byte)
{
    if (!open)
        return 1;
    cfw_bt_uart_stats.tx++;
    if (byte == '\r')
        return 1;
    if (byte != '\n') {
        if (command_len + 1 < sizeof command)
            command[command_len++] = (char)byte;
        return 1;
    }
    command[command_len] = 0;
    command_len = 0;
    module_command(command);
    return 1;
}

void cfw_bt_uart_wake_init(void)
{
    woken = 0;
}

void cfw_bt_uart_wake(void)
{
    woken = 1;
}

/* Until a reply is due, a request comes, or the ticks pass. */
int cfw_bt_uart_wait(uint32_t ticks)
{
    for (uint32_t tick = 0; tick < ticks; tick++) {
        if (woken || (open && reply_waiting())) {
            woken = 0;
            cfw_bt_uart_stats.wakes++;
            return 0;
        }
        osos_task_sleep(1);
    }
    cfw_bt_uart_stats.timeouts++;
    return 1;
}

void cfw_bt_uart_regs(uint32_t *ucon, uint32_t *pcon0, uint32_t *ufstat)
{
    *ucon = *pcon0 = *ufstat = 0;
}
