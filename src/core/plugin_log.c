/* SPDX-License-Identifier: GPL-3.0-or-later */
/* iPod_Control/Device/Bluewheel.log: what went wrong with plugins, for
 * whoever looks for it, on the iPod (Settings > Debug) or from a computer:
 *
 *     2026-12-25 21:32  Clicker failed as it started (v1.2.3)
 *     2026-12-26 09:10  Clicker was not loaded, reason 10 (v1.2.3)
 *
 * The base writes it, so it is written after a start with nothing loaded too.
 *
 * It is on the partition the computer and the music library use, so it is
 * touched only while OSOS surely has it: the library is loaded, the iPod is
 * neither asleep nor on its way there, and disk mode is not on (plugin_shared.c
 * tells before it begins and after it ended). A failed start mostly has the
 * cable in; its line then waits for the cable to come out, in RAM that a
 * restart keeps (plugin.h struct cfw_trace). The first CFW_LOG_BYTES of the file
 * are written over in place, so its place on the disk does not change; what
 * someone made longer keeps its length, and its end is neither read nor
 * written. */
#include "plugin_log.h"

static char *put(char *out, const char *end, const char *text)
{
    while (*text && out < end)
        *out++ = *text++;
    *out = 0;
    return out;
}

static char *put_number(char *out, const char *end, uint32_t value, unsigned int digits)
{
    char text[11];
    unsigned int at = sizeof text - 1;
    text[at] = 0;
    do {
        text[--at] = (char)('0' + value % 10);
        value /= 10;
        digits -= digits != 0;
    } while (at && (value || digits));
    return put(out, end, text + at);
}

uint32_t cfw_log_date(char *out, const struct cfw_date *date)
{
    const char *end = out + 20;
    char *at = put_number(out, end, date->year, 4);
    at = put_number(put(at, end, "-"), end, date->month, 2);
    at = put_number(put(at, end, "-"), end, date->day, 2);
    at = put_number(put(at, end, " "), end, date->hour, 2);
    at = put_number(put(at, end, ":"), end, date->minute, 2);
    return (uint32_t)(put(at, end, "  ") - out);
}

#define TEXT_END(out) ((out) + CFW_LOG_LINE - 24)

static void put_version(char *at, const char *end, const char *version)
{
    put(put(put(at, end, " ("), end, version), end, ")");
}

void cfw_log_failure(char *out, const char *title, const struct cfw_failure *failure,
                     const char *version)
{
    static const char *const phases[] = {
        [CFW_PHASE_LOAD] = " failed while it was read",
        [CFW_PHASE_INIT] = " failed as it started",
        [CFW_PHASE_HOOKS] = " failed as it was put in place",
        [CFW_PHASE_READY] = " failed once all were loaded",
    };
    const char *end = TEXT_END(out);
    char *at;
    if (failure->kind == CFW_FAILED_PLUGIN && failure->phase >= CFW_PHASE_LOAD &&
        failure->phase <= CFW_PHASE_READY) {
        at = put(put(out, end, title), end, failure->sidecar ? "'s debug file" : "");
        at = put(at, end, phases[failure->phase]);
    } else {
        at = put(out, end, "Unknown plugin, the start failed");
    }
    put_version(at, end, version);
}

void cfw_log_refusal(char *out, const char *title, uint32_t status, const char *version)
{
    const char *end = TEXT_END(out);
    char *at = put(put(out, end, title), end, " was not loaded, reason ");
    put_version(put_number(at, end, status, 1), end, version);
}

uint32_t cfw_log_length(const char *file, uint32_t size)
{
    uint32_t used = 0;
    while (used < size && file[used])
        used++;
    while (used && (file[used - 1] == '\n' || file[used - 1] == '\r' || file[used - 1] == ' '))
        used--;
    return used;
}

int cfw_log_has(const char *file, uint32_t used, const char *text)
{
    uint32_t length = 0;
    while (text[length])
        length++;
    for (uint32_t start = 0; start + length <= used; start++) {
        uint32_t same = 0;
        while (same < length && file[start + same] == text[same])
            same++;
        if (same == length && (start + length == used || file[start + length] == '\n' ||
                               file[start + length] == '\r'))
            return 1;
    }
    return 0;
}

uint32_t cfw_log_add(char *file, uint32_t size, uint32_t used, const char *line)
{
    uint32_t length = 0, gone = 0;
    while (line[length])
        length++;
    if (length + 1 > size)
        return used;
    /* With the end of the line before it, and its own. */
    while (used - gone + length + 2 > size) {
        while (gone < used && file[gone] != '\n')
            gone++;
        if (gone >= used) {
            gone = used;
            break;
        }
        gone++;
    }
    for (uint32_t i = gone; i < used; i++)
        file[i - gone] = file[i];
    used -= gone;
    if (used)
        file[used++] = '\n';
    for (uint32_t i = 0; i < length; i++)
        file[used++] = line[i];
    return used;
}

#ifndef CFW_HOST_TEST
#include "irq.h"
#include "osos.h"

#define LOG_FILE  "iPod_Control\\Device\\Bluewheel.log"
#define LOG_NAME  "iPod_Control/Device/Bluewheel.log" /* the same, as FS_Exists takes it */
#define LOG_TICKS 50u     /* between looks whether it can be written now */
#define LOG_TRIES 3u      /* a disk that refuses is not asked for ever */
#define LOG_STACK 0x2000u /* its task writes a file */

extern struct cfw_core_api cfw_core;

static char file[CFW_LOG_BYTES] __attribute__((aligned(32)));
static struct osos_path path; /* .bss: the text's tail stays zero */
static struct cfw_failure owed;
static volatile uint8_t pending, busy, held;

static const char *title_of(uint32_t id)
{
    for (uint32_t i = 0; i < cfw_plugin_name_count; i++)
        if (cfw_plugin_names[i].id == id)
            return cfw_plugin_names[i].title;
    return "Unknown plugin";
}

/* The file is ours to use until give_back: 0 when it can't be now. */
static int take(void)
{
    int8_t mode = *(volatile int8_t *)OSOS_POWER_MODE; /* 1..3: going to sleep, asleep, off */
    if ((mode >= 1 && mode <= 3) || !osos_media_browser_ready())
        return 0;
    uint32_t flags = cfw_irq_save();
    int free = !held && !busy;
    if (free)
        busy = 1;
    cfw_irq_restore(flags);
    return free;
}

static void give_back(void)
{
    busy = 0;
}

/* The file into `file`: how much of it are lines, 0 when there is none, or -1
 * when it is there and can't be read. The disk writes to memory itself: the
 * cache must have none of the buffer. */
static int read_file(void)
{
    int handle = -1;
    uint32_t got = 0, size[2] = {~0u, ~0u}; /* 64 bits, left alone when it isn't known */
    if (!path.text[0])
        for (uint32_t i = 0; LOG_FILE[i]; i++)
            path.text[i] = LOG_FILE[i];
    if (osos_file_open(&path, 1, &handle) != 0) /* not there, or not now: that one stays as it is */
        return OSOS_CALL(OSOS_FS_EXISTS, int (*)(const char *, int))(LOG_NAME, 0) ? -1 : 0;
    OSOS_CALL(OSOS_FILE_GETSIZE, void (*)(int, uint32_t *))(handle, size);
    if (!size[0]) { /* nothing in it: reading that fails as a bad disk does */
        osos_file_close(handle);
        return 0;
    }
    cfw_cache_flush();
    int status = OSOS_CALL(OSOS_FILE_READ, int (*)(int, void *, uint32_t, uint32_t, uint32_t *))(
        handle, file, sizeof file, 0, &got);
    osos_file_close(handle);
    if (got > sizeof file || (status && !got))
        return -1;
    return (int)cfw_log_length(file, got);
}

static int write_file(uint32_t used)
{
    int handle = -1;
    for (volatile char *at = file + used; at < file + sizeof file; at++)
        *at = '\n';
    cfw_cache_flush(); /* the disk reads memory, not the cache */
    if (osos_file_open(&path, 2, &handle) != 0)
        return -1;
    int status = osos_file_write(handle, file, sizeof file);
    osos_file_close(handle);
    return status ? -1 : 0;
}

static uint32_t add(uint32_t used, const char *text)
{
    static struct cfw_date date; /* only while `busy` */
    char line[CFW_LOG_LINE];
    OSOS_CALL(OSOS_CLOCK_GET, void (*)(struct cfw_date *))(&date);
    uint32_t length = cfw_log_date(line, &date);
    put(line + length, line + sizeof line - 1, text);
    return cfw_log_add(file, sizeof file, used, line);
}

/* What is pending, into the file: 1 when nothing is left to do, 0 when it
 * can't be now, -1 when the disk refused. */
static int write_pending(void)
{
    char text[CFW_LOG_LINE];
    if (!pending)
        return 1;
    if (!take())
        return 0;
    if (!pending) { /* the other one who writes was first */
        give_back();
        return 1;
    }
    int used = read_file(), status = used < 0 ? -1 : 0;
    if (!status) {
        int changed = 0;
        if (owed.kind != CFW_FAILED_NO) {
            cfw_log_failure(text, title_of(owed.id), &owed, cfw_base_version);
            used = (int)add((uint32_t)used, text);
            changed = 1;
        }
        /* A refusal is the same at every start: said once. */
        for (uint32_t id = 0; id < CFW_PLUGIN_IDS; id++) {
            if (!cfw_plugin_refused(cfw_core.status[id]))
                continue;
            cfw_log_refusal(text, title_of(id), cfw_core.status[id], cfw_base_version);
            if (!cfw_log_has(file, (uint32_t)used, text)) {
                used = (int)add((uint32_t)used, text);
                changed = 1;
            }
        }
        status = changed ? write_file((uint32_t)used) : 0;
        if (!status) {
            pending = 0;
            if (owed.kind != CFW_FAILED_NO)
                cfw_trace_logged();
            owed.kind = CFW_FAILED_NO;
            cfw_core.log_changes++;
        }
    }
    give_back();
    return status ? -1 : 1;
}

static void log_task(int argc, char **argv)
{
    (void)argc;
    (void)argv;
    for (uint32_t tries = 0; pending && tries < LOG_TRIES;) {
        osos_task_sleep(LOG_TICKS);
        if (write_pending() < 0)
            tries++;
    }
    for (;;)
        osos_task_sleep(0x10000); /* task exit is not known to be safe */
}

void cfw_log_start(const struct cfw_failure *failure)
{
    owed = *failure;
    pending = owed.kind != CFW_FAILED_NO;
    for (uint32_t id = 0; id < CFW_PLUGIN_IDS; id++)
        if (cfw_plugin_refused(cfw_core.status[id]))
            pending = 1;
    if (pending)
        osos_task_spawn("CFWL", log_task, 0x20, LOG_STACK);
}

void cfw_log_settle(void)
{
    write_pending();
    held = 1;
    while (busy)
        osos_task_sleep(1);
}

void cfw_log_release(void)
{
    held = 0;
}

int cfw_log_read(char *out, uint32_t room)
{
    if (!room || !take())
        return -1;
    int used = read_file();
    if (used >= 0) {
        uint32_t from = (uint32_t)used < room ? 0 : (uint32_t)used - room + 1; /* the latest */
        volatile char *to = out; /* or GCC calls a memcpy there is not */
        for (uint32_t i = from; i < (uint32_t)used; i++)
            *to++ = file[i];
        used -= (int)from;
        out[used] = 0;
    }
    give_back();
    return used;
}
#endif
