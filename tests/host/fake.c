/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Fakes for the host build of src/bt/bt*.c; see fake.h. */
#include "fake.h"

#include <pthread.h>
#include <semaphore.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "bt.h"
#include "bt_uart.h"
#include "ui.h"
#include "bluetooth_ui.h"
#include "extra.h" /* CFW_PREFS_KEY */

enum { STR_TYPE = 0x53747220, SORC_TYPE = 0x534f5243 };

struct fake_module fake_module;
void *fake_volume_instance;
void *fake_player_instance;
static uint8_t player_object[0xa70]; /* play state byte at +0x93d */

static pthread_t main_thread;

/* The OSOS volume controller: vtable slots +0x54 set, +0x5c level, +0x64 max. */
static uintptr_t volume_vtable[0x70 / 4];
static struct {
    uintptr_t *vtable;
    uint32_t level, max;
} volume_object = { volume_vtable, 0, 0 };
static int volume_sets, volume_notifies, volume_sets_off_ui;
static uint32_t volume_level_get(void *v) { return ((typeof(volume_object) *)v)->level; }
static uint32_t volume_max_get(void *v) { return ((typeof(volume_object) *)v)->max; }
static void volume_level_set(void *v, uint32_t level, int notify)
{
    typeof(volume_object) *o = v;
    o->level = level > o->max ? o->max : level;
    volume_sets++;
    volume_notifies += notify != 0;
    volume_sets_off_ui += !pthread_equal(pthread_self(), main_thread);
}
void fake_volume_attach(uint32_t level, uint32_t max)
{
    volume_vtable[0x54 / 4] = (uintptr_t)volume_level_set;
    volume_vtable[0x5c / 4] = (uintptr_t)volume_level_get;
    volume_vtable[0x64 / 4] = (uintptr_t)volume_max_get;
    volume_object.level = level;
    volume_object.max = max;
    fake_volume_instance = &volume_object;
}
void fake_volume_turn(uint32_t level) { volume_object.level = level; } /* the click wheel */
void fake_player_attach(int state)
{
    player_object[0x93d] = (uint8_t)state;
    fake_player_instance = player_object;
}
uint32_t fake_volume_level(void) { return volume_object.level; }
int fake_volume_sets(void) { return volume_sets; }
int fake_volume_notifies(void) { return volume_notifies; }
int fake_volume_sets_off_ui(void) { return volume_sets_off_ui; }
volatile int8_t fake_power_mode;
volatile int8_t fake_accessory_id;
volatile uint32_t fake_headphone_gpio;
#ifndef FAKE_DEMO_UART
volatile struct cfw_bt_uart_stats cfw_bt_uart_stats;
#endif

/* --- scheduler: lock-step between the test (UI task) and the BT worker --- */

static pthread_t main_thread;
static sem_t to_task, to_main;
static int task_running;
static void (*task_entry)(int, char **);
static unsigned long ticks;

static void *task_thread(void *arg)
{
    (void)arg;
    sem_wait(&to_task);
    task_entry(0, 0);
    return 0;
}

void *fake_task_spawn(const char *name, void (*entry)(int, char **), const char *args,
                      uint32_t priority, uint32_t stack, uint32_t mailbox, uint32_t depth)
{
    (void)name, (void)args, (void)priority, (void)stack, (void)mailbox, (void)depth;
    if (task_running) {
        fprintf(stderr, "second BT task spawned\n");
        exit(3);
    }
    pthread_t thread;
    task_entry = entry;
    task_running = 1;
    pthread_create(&thread, 0, task_thread, 0);
    pthread_detach(thread);
    return (void *)1;
}

/* The SoC's microsecond counter (clock_ms): 10 ms per lock-step tick. */
volatile uint32_t fake_usec_timer;

void fake_scheduler_delay(uint32_t n)
{
    (void)n;
    ticks++;
    fake_usec_timer += 10000;
    sem_post(&to_main);
    sem_wait(&to_task);
}

/* --- UI task: context, message loop, input --- */

static struct {
    char pad[0x1c];
    void *port;
} ui_context = { {0}, &ui_context };
static int (*refresh_handler)(uint32_t *, void *);
static void *refresh_arg;
static int refresh_pending;
/* Other message types ('CFWV'): their handlers and a small queue. */
#define FAKE_MESSAGE_REFRESH 0x43465752u
static struct {
    uint32_t type;
    int (*handler)(uint32_t *, void *);
    void *arg;
} other_handlers[4];
static uint32_t queued[16][7];
static unsigned queued_count;

void *fake_task_context(void)
{
    return pthread_equal(pthread_self(), main_thread) ? &ui_context : 0;
}

void fake_message_add_handler(uint32_t type, int (*handler)(uint32_t *, void *), void *arg)
{
    if (type == FAKE_MESSAGE_REFRESH) {
        refresh_handler = handler;
        refresh_arg = arg;
        return;
    }
    for (unsigned i = 0; i < 4; i++) {
        if (!other_handlers[i].handler || other_handlers[i].type == type) {
            other_handlers[i].type = type;
            other_handlers[i].handler = handler;
            other_handlers[i].arg = arg;
            return;
        }
    }
}

static int refresh_posts;

int fake_refresh_posts(void) { return refresh_posts; }

int fake_message_post(void *sender, void *target, const uint32_t *message, uint32_t flags)
{
    (void)sender, (void)target, (void)flags;
    if (message[0] != FAKE_MESSAGE_REFRESH) {
        if (queued_count >= 16)
            return 0;
        memcpy(queued[queued_count++], message, sizeof(queued[0]));
        return 1;
    }
    refresh_posts++;
    refresh_pending = 1;
    return 1;
}

static void deliver_ui(void)
{
    for (unsigned q = 0; q < queued_count; q++) {
        for (unsigned i = 0; i < 4; i++) {
            if (other_handlers[i].handler && other_handlers[i].type == queued[q][0])
                other_handlers[i].handler(queued[q], other_handlers[i].arg);
        }
    }
    queued_count = 0;
    if (refresh_pending && refresh_handler) {
        uint32_t message[7] = {0};
        refresh_pending = 0;
        refresh_handler(message, refresh_arg);
    }
}

void fake_run(unsigned n)
{
    for (unsigned i = 0; i < n; i++) {
        deliver_ui();
        if (task_running) {
            sem_post(&to_task);
            sem_wait(&to_main);
        }
    }
    deliver_ui();
}

int fake_run_until(int (*done)(void), unsigned max)
{
    for (unsigned i = 0; i < max; i++) {
        if (done())
            return (int)i;
        fake_run(1);
    }
    return done() ? (int)max : -1;
}

static int key_downs[256];

void fake_input_key_event(uint32_t key, int down, int from_isr)
{
    (void)from_isr;
    if (down)
        key_downs[key & 0xff]++;
}

int fake_keys(uint32_t key) { return key_downs[key & 0xff]; }

int fake_key_total(void)
{
    int total = 0;
    for (int i = 0; i < 256; i++)
        total += key_downs[i];
    return total;
}

void fake_unused(void)
{
    fprintf(stderr, "unexpected OSOS call\n");
    exit(3);
}

uintptr_t fake_unused_address = (uintptr_t)fake_unused;

/* --- resources and menu rows --- */

static struct { uint32_t id; char text[64]; } strings[64];
static int string_count;
static int bank;

void *fake_resource_bank(void) { return &bank; }

void fake_resource_set(void *b, uint32_t type, uint32_t id, const void *data, uint32_t size)
{
    (void)b, (void)size;
    if (type != STR_TYPE)
        return;
    int i = 0;
    while (i < string_count && strings[i].id != id)
        i++;
    if (i == string_count) {
        if (string_count == 64)
            return;
        string_count++;
    }
    strings[i].id = id;
    snprintf(strings[i].text, sizeof(strings[i].text), "%s", (const char *)data);
}

/* A generated label SORC: {count 1, size, kind SORC, 0x80, Str id}. */
void *fake_resource_get(void *b, uint32_t type, uint32_t id, uint32_t *size)
{
    static uint32_t sorc[5];
    (void)b;
    if (type != SORC_TYPE)
        return 0;
    sorc[0] = 1;
    sorc[1] = 20;
    sorc[2] = SORC_TYPE;
    sorc[3] = 0x80;
    sorc[4] = 0x2000 + (id - 0x1000);
    *size = sizeof(sorc);
    return sorc;
}

const char *fake_string(uint32_t id)
{
    for (int i = 0; i < string_count; i++) {
        if (strings[i].id == id)
            return strings[i].text;
    }
    return "";
}

static void notify(void *model, uint32_t type, uint32_t item) { (void)model, (void)type, (void)item; }
static uintptr_t model_vtable[0x60 / 4];
static struct { uintptr_t *vtable; } model = { model_vtable };

void *fake_ui_resources(void) { return &model; }

/* The Settings model the main payload's property hook hands to bt.c through
 * the ABI page slot (src/bt/extra.h); counts '****' notifies per property. */
#define SETTINGS_NOTIFY_SLOTS 16
static struct { uint32_t property; int count; } settings_notified[SETTINGS_NOTIFY_SLOTS];
static int panel_shown;
static void settings_notify(void *model, uint32_t type, uint32_t property)
{
    (void)model;
    if (type != 0x2a2a2a2au)
        return;
    if (panel_shown && property == fake_panel_reads[0])
        fake_panel_reads[1]++;
    for (int i = 0; i < SETTINGS_NOTIFY_SLOTS; i++) {
        if (!settings_notified[i].count || settings_notified[i].property == property) {
            settings_notified[i].property = property;
            settings_notified[i].count++;
            return;
        }
    }
}
static uintptr_t settings_vtable[0x60 / 4];
static struct { uintptr_t *vtable; } settings_model = { settings_vtable };
uintptr_t fake_settings_model_slot[2];
uint32_t fake_deep_sleep_minutes = 30;

/* --- media database: holder +0x14 -> object +0x30 -> browser +0x10 -> db --- */

uintptr_t fake_browser_holder[8];
volatile uint32_t fake_disk_mode;
uintptr_t fake_prefs_slot[2];
/* The record plus OSOS's dirty byte right after it. */
static uint8_t prefs_record[OSOS_PREFS_DIRTY + 4] __attribute__((aligned(4)));
uintptr_t fake_panel_reads[2];
static uintptr_t browser_object[16], browser[8], database[4];
static uint8_t master_playlist[0x130];
static uint16_t ipod_name[64];
static unsigned ipod_name_units;

/* The media browser (holder +0x14 -> +0x30): there by default, as once
 * OSOS is up; the database behind it only with fake_set_ipod_name. */
void fake_browser_ready(int ready)
{
    uintptr_t object = ready ? (uintptr_t)browser_object : 0;
    memcpy((uint8_t *)fake_browser_holder + 0x14, &object, sizeof(object));
    browser_object[0x30 / sizeof(uintptr_t)] = (uintptr_t)browser;
}

void fake_set_ipod_name(const uint16_t *name, unsigned count)
{
    if (count > 64)
        count = 64;
    memcpy(ipod_name, name, count * 2);
    ipod_name_units = count;
    uintptr_t object = (uintptr_t)browser_object; /* +0x14: unaligned on a 64-bit host */
    memcpy((uint8_t *)fake_browser_holder + 0x14, &object, sizeof(object));
    browser_object[0x30 / sizeof(uintptr_t)] = (uintptr_t)browser;
    browser[0x10 / sizeof(uintptr_t)] = (uintptr_t)database;
    uint32_t title_id = 7;
    memcpy(master_playlist + 0x124, &title_id, sizeof(title_id));
}

uintptr_t fake_master_playlist(void *db)
{
    return db == database ? (uintptr_t)master_playlist : 0;
}

int fake_string_cache_read(uintptr_t cache, uint32_t id, uint16_t *out, int *bytes, int max)
{
    if (cache != (uintptr_t)master_playlist + 0xcc || id != 7)
        return -50;
    int size = (int)ipod_name_units * 2;
    if (size > max)
        size = max;
    memcpy(out, ipod_name, (size_t)size);
    *bytes = size;
    return 0;
}

void fake_panel_show(int shown)
{
    panel_shown = shown;
    if (shown)
        fake_panel_reads[1]++;
}

int fake_settings_notifies(uint32_t property)
{
    for (int i = 0; i < SETTINGS_NOTIFY_SLOTS; i++) {
        if (settings_notified[i].count && settings_notified[i].property == property)
            return settings_notified[i].count;
    }
    return 0;
}

void fake_settings_model_detach(void) { fake_settings_model_slot[0] = fake_settings_model_slot[1] = 0; }

/* The status-bar slot (src/bt/extra.h): the payload's Power getter stores the
 * provider it answered; bt.c sends it 'Draw' notifies for the BT property. */
uintptr_t fake_statusbar_slot[3];
static int statusbar_draws, statusbar_dark_draws;
static void statusbar_notify(void *provider, uint32_t type, uint32_t property)
{
    (void)provider;
    if (type != 0x44726177u /* 'Draw' */)
        return;
    if (property == 0x8c03u)
        statusbar_draws++;
    else if (property == 0x8c04u)
        statusbar_dark_draws++;
}
static uintptr_t statusbar_vtable[0x60 / 4];
static struct { uintptr_t *vtable; } statusbar_provider = { statusbar_vtable };

int fake_statusbar_icon(void)
{
    uintptr_t word = fake_statusbar_slot[0];
    return (word & 0xffffff00u) == 0x42544900u ? (int)(word & 0xff) : -1;
}

int fake_statusbar_draws(void) { return statusbar_draws; }
int fake_statusbar_dark_draws(void) { return statusbar_dark_draws; }

void fake_statusbar_attach(void)
{
    fake_statusbar_slot[1] = (uintptr_t)&statusbar_provider;
    fake_statusbar_slot[2] = (uintptr_t)&statusbar_provider ^ 0x50575250u; /* 'PWRP' */
}

/* Devices rows 0-5, Search rows 6-11. */
static const struct cfw_ui_action *const rows[12] = {
    &cfw_bt_device1, &cfw_bt_device2, &cfw_bt_device3,
    &cfw_bt_device4, &cfw_bt_device5, &cfw_bt_device6,
    &cfw_bt_found1, &cfw_bt_found2, &cfw_bt_found3,
    &cfw_bt_found4, &cfw_bt_found5, &cfw_bt_found6,
};
static int row_shown[12], row_hides;

static int menu_shown[2] = {0, 0}; /* Devices, Settings: hidden="true" at start */

void cfw_ui_show(const struct cfw_ui_action *action, int visible)
{
    if (action == &cfw_bt_devices_row)
        menu_shown[0] = visible != 0;
    if (action == &cfw_bt_settings_row)
        menu_shown[1] = visible != 0;
    for (int i = 0; i < 12; i++) {
        if (action != rows[i])
            continue;
        if (row_shown[i] && !visible)
            row_hides++;
        row_shown[i] = visible != 0;
    }
}

static int search_label = -1, devforget_label = -1;

void cfw_ui_status(const struct cfw_ui_action *action, unsigned int status)
{
    if (action == &cfw_bt_scan)
        search_label = (int)status;
    if (action == &cfw_bt_devforget)
        devforget_label = (int)status;
}

int fake_search_label(void) { return search_label; }

/* Apple's std::string as osos.h sees it: one pointer to the text. */
struct osos_string {
    char *data;
};

void fake_string_init(struct osos_string *string, const char *text)
{
    string->data = strdup(text);
}

void fake_string_destroy(struct osos_string *string)
{
    free(string->data);
    string->data = 0;
}

/* The screen controller the tests' ui() hands cfw_bt_action, as the
 * Backlight-class forwarder does. */
int fake_controller;
static int controller_events;
static char controller_event[64];

int fake_controller_post_event(void *controller, struct osos_string *name)
{
    if (controller != &fake_controller) {
        fprintf(stderr, "controller event to an unknown controller\n");
        abort();
    }
    controller_events++;
    snprintf(controller_event, sizeof(controller_event), "controller.%s", name->data);
    return 1;
}

int fake_controller_events(void) { return controller_events; }
const char *fake_last_controller_event(void) { return controller_event; }
int fake_devforget_label(void) { return devforget_label; }
const char *fake_device_title(void) { return fake_string(CFW_BT_Device_Title); }

int fake_row_visible(int slot) { return row_shown[slot]; }
const char *fake_row_name(int slot) { return fake_string(0x2000 + (slot + 1) * 0x10); }
int fake_row_hides(void) { return row_hides; }
int fake_found_visible(int slot) { return row_shown[6 + slot]; }
const char *fake_found_name(int slot) { return fake_string(0x2000 + (11 + slot) * 0x10); }
int fake_menu_visible(int which) { return menu_shown[which]; }
const char *fake_power_value(void) { return fake_string(CFW_BT_Power_Value); }
const char *fake_panel_value(void) { return fake_string(CFW_BT_Panel_Value); }

int fake_power_state(void)
{
    return cfw_bt_power_state();
}

const char *fake_status(void)
{
    static char dump[CFW_BT_DEBUG_BYTES + 1];
    static char status[64];
    memset(dump, 0, sizeof(dump));
    cfw_bt_debug_dump(dump);
    const char *line = dump; /* Debug line 1 is the status */
    size_t n = strcspn(line, "\n");
    snprintf(status, sizeof(status), "%.*s", (int)n, line);
    while (n && status[n - 1] == ' ')
        status[--n] = 0;
    return status;
}

/* --- IRQ masking: the lock-step already serialises both threads --- */

uint32_t cfw_irq_save(void) { return 0; }
void cfw_irq_restore(uint32_t flags) { (void)flags; }

/* --- UART0 and the scripted module (FAKE_DEMO_UART: src/bt/bt_demo.c's) --- */
#ifndef FAKE_DEMO_UART

static int uart_is_open, uart_opens, uart_baud;
static char rx[1 << 16];
static unsigned rx_head, rx_tail;
static char tx_line[160];
static unsigned tx_len;
static char sent[4096][64];
static int sent_count;

static void reply(const char *line)
{
    for (const char *p = line; *p; p++)
        rx[rx_tail++ % sizeof(rx)] = *p;
    rx[rx_tail++ % sizeof(rx)] = '\r';
    rx[rx_tail++ % sizeof(rx)] = '\n';
}

void fake_module_say(const char *line) { reply(line); }

static void replyf(const char *format, const char *a, const char *b, int n)
{
    char line[128];
    if (a && b)
        snprintf(line, sizeof(line), format, n, a, b);
    else
        snprintf(line, sizeof(line), format, n);
    reply(line);
}

static struct fake_device *find(struct fake_device *list, int count, const char *mac)
{
    for (int i = 0; i < count; i++) {
        if (!strcmp(list[i].mac, mac))
            return &list[i];
    }
    return 0;
}

static void set_a2dp(int code)
{
    fake_module.a2dp = code;
    replyf("+A2DPSTAT=%d", 0, 0, code);
}

static void module_command(const char *line)
{
    struct fake_module *m = &fake_module;
    const char *arg;
    int n;
    if (strncmp(line, "AT", 2))
        return;
    line += 2;
#define IS(text) (!strcmp(line, text))
#define HAS(text) (!strncmp(line, text, strlen(text)) && (arg = line + strlen(text), 1))
    if (IS("")) {
        reply("OK");
    } else if (IS("+DEVSTAT")) {
        replyf("+DEVSTAT=%d", 0, 0, m->radio ? 7 : 0);
        reply("OK");
    } else if (IS("+PROFILE")) {
        replyf("+PROFILE=%d", 0, 0, m->profile);
        reply("OK");
    } else if (HAS("+PROFILE=")) {
        n = atoi(arg);
        if (m->reject_profile || (n == 339 && m->reject_339)) {
            reply("ERR002");
        } else {
            m->profile = n;
            reply("OK");
        }
    } else if (IS("+I2SCFG")) {
        replyf("+I2SCFG=%d", 0, 0, m->i2scfg);
        reply("OK");
    } else if (HAS("+I2SCFG=")) {
        m->i2scfg = atoi(arg);
        reply("OK");
    } else if (IS("+REBOOT")) {
        m->a2dp = 1;
        reply("OK");
    } else if (IS("+AUTOCONN")) {
        replyf("+AUTOCONN=%d", 0, 0, m->autoconn);
        reply("OK");
    } else if (HAS("+AUTOCONN=")) {
        n = atoi(arg);
        if (!n) {
            reply("ERR002");
        } else {
            m->autoconn = n;
            reply("OK");
        }
    } else if (IS("+NAME")) {
        char out[64];
        snprintf(out, sizeof(out), "+NAME=%s", m->name);
        reply(out);
        reply("OK");
    } else if (HAS("+NAME=")) {
        const char *comma = strchr(arg, ',');
        if (m->name_refuse) {
            reply("ERR002");
        } else if (comma && !m->name_suffix_arg) {
            reply("ERR002");
        } else {
            size_t len = comma ? (size_t)(comma - arg) : strlen(arg);
            snprintf(m->name, sizeof(m->name), "%.*s", (int)len, arg);
            reply("OK");
        }
    } else if (IS("+BTEN=1")) {
        m->radio = 1;
        reply("OK");
    } else if (IS("+BTEN=0")) {
        /* The link drop comes before OK: the real order is unknown, and this
         * one lets it land while bt.c still waits for the reply. */
        m->radio = 0;
        if (m->a2dp >= 3) {
            if (m->ct_on_drop)
                reply("+CTPAUSE");
            set_a2dp(1);
        } else if (m->a2dp == 2) {
            m->a2dp = 1; /* a page in progress ends; no line assumed */
            m->link_mac[0] = 0;
        }
        m->scanning = 0;
        reply("OK");
    } else if (IS("+PLIST")) {
        for (int i = 0; i < m->paired_count; i++)
            replyf("+PLIST=%d,320,%s,%s", m->paired[i].mac, m->paired[i].name, i + 1);
        reply("+PLIST=E");
        reply("OK");
    } else if (IS("+PLIST=0")) {
        m->paired_count = 0;
        reply("OK");
    } else if (HAS("+PLIST=")) {
        struct fake_device *d = find(m->paired, m->paired_count, arg);
        if (d) {
            *d = m->paired[--m->paired_count];
        }
        reply("OK");
    } else if (IS("+A2DPINFO")) {
        if (m->a2dp >= 3) {
            struct fake_device *d = find(m->paired, m->paired_count, m->link_mac);
            char out[64];
            snprintf(out, sizeof(out), "+A2DPDEV=%s,%s", m->link_mac, d ? d->name : "");
            reply(out);
        }
        replyf("+A2DPSTAT=%d", 0, 0, m->a2dp ? m->a2dp : 1);
        reply("OK");
    } else if (IS("+SCAN=0")) {
        if (m->scan_stop_refused) {
            reply("ERR001");
        } else {
            reply("OK");
            if (m->scanning)
                reply("+SCAN=E");
            m->scanning = 0;
        }
    } else if (HAS("+SCAN=")) {
        reply("OK");
        reply("+SCAN=S");
        for (int i = 0; i < m->nearby_count; i++)
        {
            char line[128];
            snprintf(line, sizeof(line), "+SCAN=%d,-60,0,%s,%s,%s", i + 1, m->nearby[i].mac,
                     m->nearby[i].name, m->nearby[i].cod ? m->nearby[i].cod : "240404");
            reply(line);
        }
        if (!m->scan_never_ends)
            reply("+SCAN=E");
        m->scanning = m->scan_never_ends;
    } else if (HAS("+A2DPCONN=")) {
        struct fake_device *d = find(m->nearby, m->nearby_count, arg);
        if (!d)
            d = find(m->paired, m->paired_count, arg);
        reply("OK");
        if (d && d->standby_first)
            set_a2dp(1);
        if (!(m->switch_direct && m->a2dp >= 3))
            set_a2dp(2);
        if (d && d->pair_request) {
            char out[64];
            snprintf(out, sizeof(out), "+PAIRREQ=123456,%s", d->mac);
            reply(out);
        }
        if (d && d->silent) {
            snprintf(m->link_mac, sizeof(m->link_mac), "%s", arg);
        } else if (d && d->reachable) {
            if (!find(m->paired, m->paired_count, arg) && m->paired_count < FAKE_MAX_DEVICES)
                m->paired[m->paired_count++] = *d;
            snprintf(m->link_mac, sizeof(m->link_mac), "%s", arg);
            set_a2dp(3);
            char out[64];
            snprintf(out, sizeof(out), "+A2DPDEV=%s,%s", d->mac, d->name);
            reply(out);
        } else {
            set_a2dp(1);
        }
    } else if (IS("+A2DPDISC")) {
        reply("OK");
        if (m->a2dp >= 3 && !m->disc_ignored)
            set_a2dp(1);
    } else if (HAS("+RSSI=") && m->rssi_reported) {
        char out[48];
        snprintf(out, sizeof(out), "+RSSI=%s,%d", arg, m->rssi);
        reply("OK");
        reply(out);
    } else if (IS("+AUDROUTE=1")) {
        reply("OK");
        if (m->a2dp >= 3)
            set_a2dp(5);
    } else if (IS("+COD")) {
        char out[32];
        snprintf(out, sizeof(out), "+COD=%s", m->cod);
        reply(out);
        reply("OK");
    } else if (HAS("+COD=")) {
        snprintf(m->cod, sizeof(m->cod), "%s", arg);
        m->cod_writes++;
        reply("OK");
    } else if (HAS("+CFM=")) {
        /* AT+CFM=<12 hex MAC>,<0|1>; the reverse order is ERR002 on the module. */
        size_t n = strlen(arg);
        int ok = n == 14 && arg[12] == ',' && (arg[13] == '0' || arg[13] == '1');
        for (int i = 0; ok && i < 12; i++)
            ok = strchr("0123456789ABCDEFabcdef", arg[i]) != 0;
        reply(ok ? "OK" : "ERR002");
        if (ok && arg[13] == '1')
            m->pair_accepted++;
        if (ok && arg[13] == '0')
            m->pair_refused++;
    } else if (HAS("+ABSVOL=") && m->absvol_refuse > 0) {
        m->absvol_refuse--;
        reply("ERR003");
    } else if (HAS("+ABSVOL=")) {
        m->absvol = atoi(arg);
        if (m->absvol_echo) /* the level as +SPKVOL reports it */
            replyf("+SPKVOL=%d,14", 0, 0, m->absvol * 15 / 127);
        reply("OK");
    } else if (IS("+SPKVOL") && m->spkvol_read) {
        replyf("+SPKVOL=%d,14", 0, 0, m->spkvol);
        reply("OK");
    } else if (IS("+BAUD=115200")) {
        reply("OK");
        m->baud = CFW_BT_BAUD_115200;
    } else if (IS("+PAIR")) {
        if (m->pair_unreadable) {
            reply("ERR001");
        } else {
            replyf("+PAIR=%d", 0, 0, m->pair);
            reply("OK");
        }
    } else if (HAS("+PAIR=")) {
        m->pair = atoi(arg);
        reply("OK");
    } else if (IS("+SSP=1")) {
        reply("OK");
    } else {
        reply("ERR001");
    }
#undef IS
#undef HAS
}

void cfw_bt_uart_open(enum cfw_bt_baud baud)
{
    uart_is_open = 1;
    uart_opens++;
    uart_baud = baud;
}

void cfw_bt_uart_set_baud(enum cfw_bt_baud baud) { uart_baud = baud; }
void cfw_bt_uart_close(void) { uart_is_open = 0; }
static int iap_handovers;
int fake_uart_iap_handovers(void) { return iap_handovers; }
void cfw_bt_uart_hand_to_iap(void)
{
    if (uart_is_open)
        iap_handovers++;
    uart_is_open = 0;
}
int cfw_bt_uart_is_open(void) { return uart_is_open; }
/* iAP opened port 0 before the dock hold (F5): writes go nowhere. */
int fake_uart_taken;
static int taken_writes;
int fake_uart_taken_writes(void) { return taken_writes; }
int cfw_bt_uart_taken(void) { return uart_is_open && fake_uart_taken; }
/* The fake UART keeps every byte until read, like the interrupt-fed ring. */
int cfw_bt_uart_rx_buffered(void) { return uart_is_open; }
/* The idle wait: one lock-step tick, like fake_scheduler_delay. */
static int uart_wakes;
int fake_uart_wakes(void) { return uart_wakes; }
void cfw_bt_uart_wake_init(void) {}
int cfw_bt_uart_wait(uint32_t n)
{
    fake_scheduler_delay(n);
    return 1;
}
void cfw_bt_uart_wake(void) { uart_wakes++; }

static int uart_sleep_access;
int fake_uart_sleep_accesses(void) { return uart_sleep_access; }
void fake_rail_cycle(void)
{
    fake_module.radio = 1;
    fake_module.a2dp = 0;
    fake_module.link_mac[0] = 0;
}
static int powering_down(void) { return fake_power_mode == 1 || fake_power_mode == 2; }

int cfw_bt_uart_read(void)
{
    if (uart_is_open && powering_down())
        uart_sleep_access++; /* the real driver would touch a gated block */
    if (uart_is_open && fake_module.rx_flood)
        return 'x';
    if (!uart_is_open || fake_uart_taken || rx_head == rx_tail)
        return -1;
    return (uint8_t)rx[rx_head++ % sizeof(rx)];
}

int cfw_bt_uart_write(uint8_t byte)
{
    if (!uart_is_open) {
        fprintf(stderr, "UART write while closed\n");
        exit(3);
    }
    if (cfw_bt_uart_taken()) {
        taken_writes++; /* the real driver drops them */
        return 1;
    }
    if (powering_down())
        uart_sleep_access++;
    if (byte == '\r')
        return 1;
    if (byte != '\n') {
        if (tx_len + 1 < sizeof(tx_line))
            tx_line[tx_len++] = (char)byte;
        return 1;
    }
    tx_line[tx_len] = 0;
    tx_len = 0;
    if (sent_count < 4096)
        snprintf(sent[sent_count++], sizeof(sent[0]), "%s", tx_line);
    if (fake_module.present && uart_baud == fake_module.baud)
        module_command(tx_line);
    return 1;
}

void cfw_bt_uart_regs(uint32_t *ucon, uint32_t *pcon0, uint32_t *ufstat)
{
    *ucon = *pcon0 = *ufstat = 0;
}

int fake_sent(const char *command)
{
    int count = 0;
    for (int i = 0; i < sent_count; i++)
        count += !strcmp(sent[i], command);
    return count;
}

int fake_sent_before(const char *first, const char *second)
{
    int a = -1, b = -1;
    for (int i = 0; i < sent_count; i++) {
        if (a < 0 && !strcmp(sent[i], first))
            a = i;
        if (b < 0 && !strcmp(sent[i], second))
            b = i;
    }
    return a >= 0 && b >= 0 && a < b;
}

int fake_sent_prefix(const char *prefix)
{
    int count = 0;
    for (int i = 0; i < sent_count; i++)
        count += !strncmp(sent[i], prefix, strlen(prefix));
    return count;
}

void fake_clear_sent(void) { sent_count = 0; }
int fake_uart_opens(void) { return uart_opens; }
int fake_uart_open(void) { return uart_is_open; }

#endif /* FAKE_DEMO_UART */

/* --- setup --- */

void fake_reset(void)
{
    main_thread = pthread_self();
    sem_init(&to_task, 0, 0);
    sem_init(&to_main, 0, 0);
    memset(&fake_module, 0, sizeof(fake_module));
    fake_module.present = 1;
    fake_module.baud = CFW_BT_BAUD_115200; /* the factory rate */
    fake_module.profile = 320;
    fake_module.reject_339 = 1;
    fake_module.i2scfg = 7;
    fake_module.autoconn = 1; /* Connect to Last Device off; tests opt in */
    fake_module.name_suffix_arg = 1;
    snprintf(fake_module.name, sizeof(fake_module.name), "FSC-BT1036-1A2B");
    snprintf(fake_module.cod, sizeof(fake_module.cod), "5A020C");
    fake_power_mode = 4;
    fake_accessory_id = 100;
    fake_headphone_gpio = 0; /* no plug */
    fake_volume_instance = 0;
    fake_player_instance = 0; /* no player: a drop arms resume as before */
    volume_sets = volume_notifies = volume_sets_off_ui = 0;
    model_vtable[0x58 / 4] = (uintptr_t)notify;
#ifndef FAKE_DEMO_UART
    uart_sleep_access = 0;
#endif
    /* As after the first Settings property read on the device. */
    settings_vtable[0x58 / 4] = (uintptr_t)settings_notify;
    fake_settings_model_slot[0] = 0x4d544553u; /* 'SETM' */
    fake_settings_model_slot[1] = (uintptr_t)&settings_model;
    /* As after the first status-bar draw on the device. */
    statusbar_vtable[0x58 / 4] = (uintptr_t)statusbar_notify;
    statusbar_draws = statusbar_dark_draws = 0;
    fake_statusbar_slot[0] = 0;
    fake_statusbar_attach();
    memset(fake_browser_holder, 0, sizeof(fake_browser_holder));
    browser[0x10 / sizeof(uintptr_t)] = 0; /* no database yet */
    fake_browser_ready(1);
    search_label = -1;
    devforget_label = -1;
    controller_events = 0;
    controller_event[0] = 0;
    fake_disk_mode = 0;
    panel_shown = 0;
    fake_panel_reads[0] = fake_panel_reads[1] = 0;
    ipod_name_units = 0;
    fake_module.pair = 3;
    memset(prefs_record, 0, sizeof(prefs_record));
    prefs_record[0] = 0x3e; /* version, little-endian u32 */
    fake_prefs_slot[0] = (uintptr_t)prefs_record;
    fake_prefs_slot[1] = (uintptr_t)prefs_record ^ (uintptr_t)CFW_PREFS_KEY;
}

uint8_t fake_prefs_byte(void) { return prefs_record[OSOS_PREFS_CFW_BYTE]; }
void fake_prefs_set_byte(uint8_t value) { prefs_record[OSOS_PREFS_CFW_BYTE] = value; }
int fake_prefs_dirty(void) { return prefs_record[OSOS_PREFS_DIRTY]; }
void fake_prefs_clear_dirty(void) { prefs_record[OSOS_PREFS_DIRTY] = 0; }
void fake_prefs_detach(void) { fake_prefs_slot[0] = fake_prefs_slot[1] = 0; }
