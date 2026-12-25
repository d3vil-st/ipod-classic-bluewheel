/* SPDX-License-Identifier: GPL-3.0-or-later */
/* The plugin loader (plugin.h). Its first half needs no OSOS and is what the
 * host tests run (tests/host/test_plugins.c); the second reads the files of
 * plugins/ from the rsrc volume once that is mounted, and keeps the store. */
#include <stddef.h>
#include "plugin.h"

/* The word at a run-time address. Host tests map addresses into an array. */
#ifndef CFW_SITE
#define CFW_SITE(address) ((volatile uint32_t *)(uintptr_t)(address))
#endif

enum { HOOK_WORD = 1, HOOK_POINTER, HOOK_CALL, HOOK_JUMP, HOOK_BRANCH }; /* patch.h */

#define ARM_LDR_PC 0xe51ff004u /* ldr pc, [pc, #-4]: jump to the next word */
#define MAX_BYTES  0x400000u   /* no plugin is near 4 MiB */
#define CACHE_LINE 32u
#define MAX_HOOKS  256u

/* zlib's CRC-32, a nibble at a time; chains like zlib.crc32(data, crc). */
uint32_t cfw_plugin_crc(uint32_t crc, const void *data, uint32_t size)
{
    static const uint32_t table[16] = {
        0x00000000, 0x1db71064, 0x3b6e20c8, 0x26d930ac, 0x76dc4190, 0x6b6b51f4,
        0x4db26158, 0x5005713c, 0xedb88320, 0xf00f9344, 0xd6d6a3e8, 0xcb61b38c,
        0x9b64c2b0, 0x86d3d2d4, 0xa00ae278, 0xbdbdf21c,
    };
    const uint8_t *bytes = data;
    crc = ~crc;
    for (uint32_t i = 0; i < size; i++) {
        crc ^= bytes[i];
        crc = table[crc & 15] ^ (crc >> 4);
        crc = table[crc & 15] ^ (crc >> 4);
    }
    return ~crc;
}

static int entry_ok(uint32_t offset, uint32_t image_size)
{
    return offset == CFW_PLUGIN_NONE || (offset & ~1u) < image_size;
}

/* 0, or why the file `header` starts is not the plugin `id` for this core:
 * the feature itself (`parent` 0), or its sidecar built with the feature
 * file whose crc32 is *parent. */
int cfw_plugin_header_check(const struct cfw_plugin_header *header, uint32_t firmware,
                            uint32_t id, uint32_t loaded, const uint32_t *parent)
{
    if (header->magic != CFW_PLUGIN_MAGIC || header->format != CFW_PLUGIN_FORMAT ||
        header->header_size != sizeof *header)
        return CFW_PLUGIN_BAD_HEADER;
    if (header->firmware != firmware)
        return CFW_PLUGIN_BAD_FIRMWARE;
    if (header->api != CFW_PLUGIN_API)
        return CFW_PLUGIN_BAD_API;
    if (header->id != id || id >= CFW_PLUGIN_IDS)
        return CFW_PLUGIN_BAD_ID;
    if (!parent && ((loaded >> id & 1) || header->flags & CFW_PLUGIN_SIDECAR))
        return CFW_PLUGIN_BAD_ID;
    if (parent && (!(header->flags & CFW_PLUGIN_SIDECAR) || header->parent != *parent))
        return CFW_PLUGIN_BAD_PARENT;
    if ((header->image_size | header->bss_size) & 3 || header->image_size > MAX_BYTES ||
        header->bss_size > MAX_BYTES || header->reloc_count > header->image_size / 4 ||
        header->hook_count > MAX_HOOKS || !entry_ok(header->init, header->image_size) ||
        !entry_ok(header->ready, header->image_size) ||
        (header->resources != CFW_PLUGIN_NONE &&
         (header->resources & 3 || header->resources >= header->image_size)))
        return CFW_PLUGIN_BAD_HEADER;
    return 0;
}

/* Add `base` to the image words `relocs` lists. Nothing outside the image is
 * touched, whatever the list holds. */
int cfw_plugin_relocate(uint32_t *image, uint32_t image_size, uint32_t base,
                        const uint32_t *relocs, uint32_t count)
{
    for (uint32_t i = 0; i < count; i++) {
        if (relocs[i] & 3 || relocs[i] >= image_size)
            return CFW_PLUGIN_BAD_RELOC;
        image[relocs[i] / 4] += base;
    }
    return 0;
}

static int reaches(uint32_t from, uint32_t to)
{
    int32_t delta = (int32_t)(to - from - 8u);
    return delta >= -(1 << 25) && delta < (1 << 25);
}

/* 0 when every hook can go in: its site holds what the plugin was built
 * against, its target is ARM code of the image, and each call or branch has a
 * trampoline its site reaches. Nothing is written. */
int cfw_plugin_hooks_check(const struct cfw_plugin_hook *hooks, uint32_t count,
                           uint32_t image_size, uint32_t trampoline, uint32_t used)
{
    for (uint32_t i = 0; i < count; i++) {
        const struct cfw_plugin_hook *hook = &hooks[i];
        if (hook->kind < HOOK_WORD || hook->kind > HOOK_BRANCH || hook->address & 3)
            return CFW_PLUGIN_BAD_HOOK;
        if (*CFW_SITE(hook->address) != hook->before)
            return CFW_PLUGIN_BAD_HOOK;
        if (hook->kind == HOOK_JUMP && *CFW_SITE(hook->address + 4) != hook->before2)
            return CFW_PLUGIN_BAD_HOOK;
        if (hook->kind != HOOK_WORD && (hook->value & 3 || hook->value >= image_size))
            return CFW_PLUGIN_BAD_HOOK;
        if (hook->kind == HOOK_CALL || hook->kind == HOOK_BRANCH) {
            if (used >= CFW_TRAMPOLINES || !reaches(hook->address, trampoline + used * 8))
                return CFW_PLUGIN_BAD_HOOK;
            used++;
        }
    }
    return 0;
}

/* Install hooks cfw_plugin_hooks_check passed, for an image at `base`. A call
 * or a branch goes through a trampoline next to OSOS's code, since the heap
 * can be out of a BL's reach. Returns the trampolines used after it. */
uint32_t cfw_plugin_hooks_apply(const struct cfw_plugin_hook *hooks, uint32_t count,
                                uint32_t base, uint32_t trampoline, uint32_t used)
{
    for (uint32_t i = 0; i < count; i++) {
        const struct cfw_plugin_hook *hook = &hooks[i];
        volatile uint32_t *site = CFW_SITE(hook->address);
        uint32_t target = base + hook->value;
        if (hook->kind == HOOK_WORD) {
            *site = hook->value;
        } else if (hook->kind == HOOK_POINTER) {
            *site = target;
        } else if (hook->kind == HOOK_JUMP) {
            site[1] = target;
            site[0] = ARM_LDR_PC;
        } else {
            uint32_t slot = trampoline + used++ * 8;
            CFW_SITE(slot)[1] = target;
            CFW_SITE(slot)[0] = ARM_LDR_PC;
            /* A call keeps the stock BL's condition (PATCH_CALL_COND). */
            uint32_t head = hook->kind == HOOK_CALL ? (hook->before & 0xf0000000u) | 0x0b000000u
                                                    : 0xea000000u;
            *site = head | (((slot - hook->address - 8u) >> 2) & 0x00ffffffu);
        }
    }
    return used;
}

/* The store's record as it must be to be believed: ours, this version, whole. */
int cfw_store_valid(const struct cfw_store *store)
{
    return store->magic == CFW_STORE_MAGIC && store->version == CFW_STORE_VERSION &&
           store->size == sizeof *store &&
           store->crc32 == cfw_plugin_crc(0, store, offsetof(struct cfw_store, crc32));
}

/* Make `store` (its disabled and flags set) a record cfw_store_valid takes. */
void cfw_store_seal(struct cfw_store *store)
{
    store->magic = CFW_STORE_MAGIC;
    store->version = CFW_STORE_VERSION;
    store->size = sizeof *store;
    store->crc32 = cfw_plugin_crc(0, store, offsetof(struct cfw_store, crc32));
}

/* Whether the store may be written into a block that reads `block`: only one
 * that starts with a record of ours (whole or not: a torn one is replaced)
 * and holds nothing else, or nothing at all. Anything else is not the block
 * we think it is. */
int cfw_store_block_ours(const uint8_t *block, uint32_t size)
{
    const uint32_t magic = CFW_STORE_MAGIC;
    uint32_t from = 0;
    if (size < sizeof(struct cfw_store))
        return 0;
    if (block[0] == (uint8_t)magic && block[1] == (uint8_t)(magic >> 8) &&
        block[2] == (uint8_t)(magic >> 16) && block[3] == (uint8_t)(magic >> 24))
        from = sizeof(struct cfw_store);
    for (uint32_t i = from; i < size; i++)
        if (block[i])
            return 0;
    return 1;
}

/* The watchdog's step at a start. */
uint32_t cfw_store_start(uint32_t found, int no_plugins, uint32_t *flags)
{
    uint32_t rest = found & ~(CFW_STORE_LOADING | CFW_STORE_SAFE_LOADING);
    if (no_plugins || (found & CFW_STORE_SAFE_LOADING)) {
        *flags = rest;
        return CFW_SAFE_NOTHING;
    }
    if (found & CFW_STORE_LOADING) {
        *flags = rest | CFW_STORE_SAFE_LOADING;
        return CFW_SAFE_MENU;
    }
    *flags = rest | CFW_STORE_LOADING;
    return CFW_SAFE_NO;
}

int cfw_trace_valid(const struct cfw_trace *trace)
{
    return trace->magic == CFW_TRACE_MAGIC &&
           trace->crc32 == cfw_plugin_crc(0, trace, offsetof(struct cfw_trace, crc32));
}

void cfw_trace_seal(struct cfw_trace *trace)
{
    trace->magic = CFW_TRACE_MAGIC;
    trace->crc32 = cfw_plugin_crc(0, trace, offsetof(struct cfw_trace, crc32));
}

struct cfw_failure cfw_failure_of(uint32_t found, const struct cfw_trace *trace)
{
    struct cfw_failure failed = {CFW_FAILED_NO, 0, 0, 0};
    if (!(found & (CFW_STORE_LOADING | CFW_STORE_SAFE_LOADING)))
        return failed;
    failed.kind = CFW_FAILED_UNKNOWN;
    if (trace && trace->phase >= CFW_PHASE_LOAD && trace->phase <= CFW_PHASE_READY &&
        trace->id < CFW_PLUGIN_IDS) {
        failed.kind = CFW_FAILED_PLUGIN;
        failed.id = trace->id;
        failed.sidecar = trace->sidecar;
        failed.phase = trace->phase;
    }
    return failed;
}

int cfw_plugin_wanted(uint32_t flags, int disabled, uint32_t safe, int failed)
{
    if (safe == CFW_SAFE_NOTHING)
        return 0;
    if (flags & CFW_PLUGIN_ALWAYS)
        return 1;
    return !disabled && (safe == CFW_SAFE_NO || (flags & CFW_PLUGIN_DEBUG && !failed));
}

#ifndef CFW_HOST_TEST
#include "osos.h"
#include "patch.h"
#include "plugin_log.h"
#include "plugin_ui.h"
#include "sites.h"
#include "irq.h"

#if !defined(OSOS_RSRC_MOUNT_CALL) || !defined(OSOS_OPERATOR_NEW) || \
    !defined(OSOS_DISK_FIND_FIRMWARE_PARTITION)
#error "plugins: this firmware's sites.h / bindings.h lack the loader's or the store's addresses"
#endif

#define RSRC_VOLUME 4u
#define DIRECTORY   "plugins/"
#define SUFFIX      ".bwp"
#define SIDECAR     "-debug.bwp"
/* The way out by hand: while the data volume, which the bootloader's disk
 * mode shows a computer, has a file of this name, no plugin is loaded. It
 * only switches off: nothing on the data volume is ever loaded. */
#define DATA_VOLUME 0u
#define DATA_FOURCC 0x64617461u /* 'data', as OSOS opens its own files there */
#define SAFE_FILE   "iPod_Control/Device/NoPlugins"
/* The watchdog (plugin.h, the store's flags): they are set before anything is
 * loaded and cleared once OSOS has run WATCH_US with it. A plugin that stops
 * OSOS from starting costs one failed start; the next loads only the Plugins
 * menu, where it can be switched off, and if that start fails as well, the
 * one after loads nothing. Then the plugins are tried again. */
#define WATCH_US    30000000u
#define WATCH_TICKS 100u    /* between looks at the clock: 0.1 s and more, as the CPU's clock goes */
#define WATCH_STACK 0x2000u /* the task writes a disk block */
#define STORE_TICKS 100u    /* between the writer's looks for a change */

static int api_set_disabled(uint32_t mask);
static void api_publish(uint32_t id, const void *interface);
static const void *api_lookup(uint32_t id);
static void api_restart(void);
void cfw_actions_add(const char *prefix, cfw_action_fn handler); /* plugin_settings.c */
void cfw_properties_add(cfw_property_fn handler);
void cfw_audio_source_set(cfw_audio_source_fn source); /* plugin_shared.c */
void cfw_audio_observer_add(cfw_audio_block_fn observer);
void cfw_events_add(cfw_event_fn listener);

struct cfw_core_api cfw_core = {
    .version = CFW_PLUGIN_API,
    .builtin = CFW_BASE_FEATURES,
    .set_disabled = api_set_disabled,
    .publish = api_publish,
    .lookup = api_lookup,
    .actions = cfw_actions_add,
    .properties = cfw_properties_add,
    .audio_source = cfw_audio_source_set,
    .audio_observer = cfw_audio_observer_add,
    .events = cfw_events_add,
    .restart = api_restart,
    .log_read = cfw_log_read,
};

/* All in the payload's .bss, inside OSOS's own image: zero at every boot,
 * and the trampolines within a BL of every site. */
static uint32_t trampolines[CFW_TRAMPOLINES * 2];
static uint32_t trampolines_used;
static uint32_t ready[2][CFW_PLUGIN_IDS]; /* the features', their sidecars' */
static const void *services[CFW_PLUGIN_IDS];
static uint8_t done;
/* A path as FS_Open takes it: the volume, then the text, zero-padded. */
static struct {
    uint16_t volume;
    char text[258];
} path;
/* The store as read at boot (zero: nothing disabled, when it has no record),
 * and whether its block may be written. */
static struct cfw_store store;
static uint8_t store_writable;
/* Changes of `store` so far, and the last of them that is on the disk. */
static volatile uint32_t store_changes, store_saved;
static volatile uint8_t store_writers; /* tasks in store_save */

/* --- the trace (plugin.h) --------------------------------------------------- */

/* The first whole cache line past OSOS's data. */
#define TRACE ((struct cfw_trace *)((OSOS_NATIVE_HEAP_BASE + CACHE_LINE - 1) & ~(CACHE_LINE - 1)))
_Static_assert(CACHE_LINE * 2 <= CFW_TRACE_ROOM && sizeof(struct cfw_trace) <= CACHE_LINE,
               "the trace is before the heap");
static struct cfw_trace trace; /* as it is to be there */

/* Into RAM itself, past the cache: a crash gives it no time to get there. */
static void trace_write(void)
{
    cfw_trace_seal(&trace);
    *(volatile struct cfw_trace *)TRACE = trace;
    cfw_cache_flush();
}

static void trace_at(uint32_t phase, uint32_t id, uint32_t sidecar)
{
    uint32_t flags = cfw_irq_save(); /* the watchdog's task and the log's both come here */
    trace.phase = (uint8_t)phase;
    trace.id = (uint8_t)id;
    trace.sidecar = (uint8_t)sidecar;
    trace_write();
    cfw_irq_restore(flags);
}

void cfw_trace_logged(void)
{
    uint32_t flags = cfw_irq_save();
    trace.owed = (struct cfw_failure){CFW_FAILED_NO, 0, 0, 0};
    trace_write();
    cfw_irq_restore(flags);
}

/* --- the store: one block of the firmware partition ----------------------- */

/* OSOS's own way to a block of the firmware partition, as it reads and writes
 * the one of its `hash` component: the disk service held for the time, the
 * disk object's block size (vtable +0x2c), read (+0xc) and write (+8) of
 * whole blocks through a buffer its allocator aligns for the drive. */
#define DISK_SERVICE    0x33u
#define DISK_BLOCK_SIZE (0x2c / 4)
#define DISK_READ       (0x0c / 4)
#define DISK_WRITE      (0x08 / 4)
#define FW_HEADER_MAGIC 0x5b68695du /* "]ih[" at +0x100 of the partition's first block */
typedef int (*disk_io_fn)(void *disk, uint32_t block, void *buffer, uint32_t count, uint32_t zero);
struct io_buffer {
    uint8_t *data;
    void *allocation;
};

/* Read the store's block into `store` or, with `record`, write that into it.
 * The block is found from the partition's own header: its first block must be
 * a firmware directory header whose directory lies past the store, and the
 * store's block is only ever written while cfw_store_block_ours. 0 when done. */
static int store_io(const struct cfw_store *record)
{
    int write = record != 0;
    int status = -1;
    OSOS_CALL(OSOS_SERVICE_REQUEST_ACQUIRE, void (*)(uint32_t, uint32_t))(DISK_SERVICE, 1);
    void **disk = OSOS_CALL(OSOS_DISK_GET_BY_INDEX, void **(*)(uint32_t))(0);
    const uint32_t *methods = disk ? *disk : 0;
    uint32_t size = disk ? ((uint32_t (*)(void *))methods[DISK_BLOCK_SIZE])(disk) : 0;
    if (size >= 0x200 && size <= CFW_STORE_BYTES && !(CFW_STORE_OFFSET % size)) {
        struct io_buffer buffer;
        OSOS_CALL(OSOS_IO_BUFFER_ALLOC, void *(*)(struct io_buffer *, uint32_t))(&buffer, size);
        if (buffer.data) {
            disk_io_fn disk_read = (disk_io_fn)methods[DISK_READ];
            uint32_t start = 0, length = 0;
            OSOS_CALL(OSOS_DISK_ENSURE_OPEN, int (*)(void *))(disk);
            if (OSOS_CALL(OSOS_DISK_FIND_FIRMWARE_PARTITION,
                          int (*)(void *, uint32_t *, uint32_t *))(disk, &start, &length) == 0 &&
                disk_read(disk, start, buffer.data, 1, 0) == 0 &&
                *(uint32_t *)(buffer.data + 0x100) == FW_HEADER_MAGIC &&
                *(uint32_t *)(buffer.data + 0x104) >= CFW_STORE_OFFSET + CFW_STORE_BYTES) {
                uint32_t block = start + CFW_STORE_OFFSET / size;
                if (disk_read(disk, block, buffer.data, 1, 0) == 0) {
                    int ours = cfw_store_block_ours(buffer.data, size);
                    if (!write) {
                        store_writable = (uint8_t)ours;
                        if (ours && cfw_store_valid((const struct cfw_store *)buffer.data))
                            for (uint32_t i = 0; i < sizeof store; i++)
                                ((uint8_t *)&store)[i] = buffer.data[i];
                        status = 0;
                    } else if (ours) {
                        for (uint32_t i = 0; i < sizeof store; i++)
                            buffer.data[i] = ((const uint8_t *)record)[i];
                        status = ((disk_io_fn)methods[DISK_WRITE])(disk, block, buffer.data, 1, 0)
                                     ? -1 : 0;
                    }
                }
            }
            OSOS_CALL(OSOS_IO_BUFFER_FREE, void *(*)(struct io_buffer *))(&buffer);
        }
    }
    OSOS_CALL(OSOS_SERVICE_REQUEST_RELEASE, void (*)(uint32_t, uint32_t))(DISK_SERVICE, 1000);
    return status;
}

/* Change the store in memory: the mask of plugins switched off (`disabled`
 * non-null) or the flags. */
static int store_change(const uint32_t *disabled, const uint32_t *flags)
{
    if (!store_writable)
        return -1;
    uint32_t saved = cfw_irq_save();
    if (disabled)
        store.disabled = *disabled;
    if (flags)
        store.flags = *flags;
    cfw_store_seal(&store);
    store_changes++;
    cfw_irq_restore(saved);
    return 0;
}

/* What is not on the disk yet goes there: 0 when all is. More than one task
 * may (the watchdog's, the menu's writer, a restart), so the record is taken
 * whole, with interrupts off, and written again if it changed meanwhile: the
 * last write has the last change. Takes about a second while the disk is
 * stopped. */
static int store_save(void)
{
    int status = 0;
    uint32_t change, saved = cfw_irq_save();
    store_writers++;
    cfw_irq_restore(saved);
    do {
        struct cfw_store record;
        saved = cfw_irq_save();
        change = store_changes;
        record = store;
        cfw_irq_restore(saved);
        if (change == store_saved)
            break;
        status = store_io(&record);
        if (status == 0)
            store_saved = change;
    } while (change != store_changes);
    saved = cfw_irq_save();
    store_writers--;
    cfw_irq_restore(saved);
    return status;
}

static int store_update(const uint32_t *disabled, const uint32_t *flags)
{
    return store_change(disabled, flags) ? -1 : store_save();
}

/* Before the iPod restarts or a computer takes the disk: nothing left to
 * write, and no other task in the middle of it. */
void cfw_plugins_store_settle(void)
{
    if (store_changes != store_saved)
        store_save();
    while (store_writers)
        osos_task_sleep(1);
}

/* The menu's changes, off the UI task: it would stand still while the disk
 * starts. One task, there from the first change on. */
static void writer_task(int argc, char **argv)
{
    (void)argc;
    (void)argv;
    for (uint32_t tried = 0;;) {
        osos_task_sleep(STORE_TICKS);
        uint32_t change = store_changes;
        if (change != store_saved && change != tried) {
            tried = change; /* one that fails is not tried for ever */
            store_save();
        }
    }
}

static int api_set_disabled(uint32_t mask)
{
    static uint8_t writer;
    mask &= ~cfw_core.always;
    int status = store_change(&mask, 0);
    cfw_core.disabled = store.disabled;
    if (status)
        return status;
    if (!writer)
        writer = osos_task_spawn("CFWT", writer_task, 0x20, WATCH_STACK) != 0;
    return writer ? 0 : store_save();
}

static void api_restart(void)
{
    uint32_t flags = store.flags & ~(CFW_STORE_LOADING | CFW_STORE_SAFE_LOADING);
    if (flags != store.flags)
        store_change(0, &flags);
    cfw_plugins_store_settle();
    cfw_log_settle();
    /* A setting changed since the last sleep or disk mode is only in RAM:
     * written now, as sleep would, or the restart loses it. */
    uint8_t *record = cfw_core.preferences;
    if (record && !((uintptr_t)record & 3) && *(uint32_t *)record == OSOS_PREFS_VERSION)
        OSOS_CALL(OSOS_PREFERENCES_SAVE, void (*)(void *))(record - 4);
    OSOS_CALL(OSOS_RESTART_FLUSH, void (*)(void))();
    OSOS_CALL(OSOS_RESTART_SYNC, void (*)(uint32_t))(0);
    OSOS_CALL(OSOS_RESTART_WAIT, void (*)(uint32_t))(10);
    OSOS_CALL(OSOS_RESTART_RESET, void (*)(void))();
    for (;;)
        ;
}

static void api_publish(uint32_t id, const void *interface)
{
    if (id < CFW_PLUGIN_IDS)
        services[id] = interface;
}

static const void *api_lookup(uint32_t id)
{
    return id < CFW_PLUGIN_IDS ? services[id] : 0;
}

static void watch_task(int argc, char **argv)
{
    (void)argc;
    (void)argv;
    /* The SoC's microsecond counter: scheduler ticks follow the CPU clock. */
    uint32_t waited = 0, last = osos_usec();
    while (waited < WATCH_US) {
        osos_task_sleep(WATCH_TICKS);
        uint32_t now = osos_usec();
        waited += now - last;
        last = now;
    }
    uint32_t flags = store.flags & ~(CFW_STORE_LOADING | CFW_STORE_SAFE_LOADING);
    store_update(0, &flags);
    trace_at(CFW_PHASE_DONE, 0, 0);
    for (;;)
        osos_task_sleep(0x10000); /* task exit is not known to be safe */
}

/* --- the plugins' files ---------------------------------------------------- */

static int read_exact(int handle, void *buffer, uint32_t size)
{
    uint32_t got = 0;
    if (!size)
        return 1;
    OSOS_CALL(OSOS_FILE_READ, int (*)(int, void *, uint32_t, uint32_t, uint32_t *))(
        handle, buffer, size, 0, &got);
    return got == size;
}

/* The file's image, relocated to where it is, its BSS cleared and its hook
 * records, each site checked: 0, or why the file is not taken. */
static int read_image(int handle, const struct cfw_plugin_header *header, uint32_t *image,
                      struct cfw_plugin_hook *hooks, uint32_t hook_bytes)
{
    if (!read_exact(handle, image, header->image_size))
        return CFW_PLUGIN_BAD_FILE;
    uint32_t crc = cfw_plugin_crc(0, image, header->image_size);
    uint32_t chunk[32];
    for (uint32_t left = header->reloc_count; left;) {
        uint32_t count = left < 32 ? left : 32;
        if (!read_exact(handle, chunk, count * 4))
            return CFW_PLUGIN_BAD_FILE;
        crc = cfw_plugin_crc(crc, chunk, count * 4);
        if (cfw_plugin_relocate(image, header->image_size, (uint32_t)image, chunk, count))
            return CFW_PLUGIN_BAD_RELOC;
        left -= count;
    }
    if (!read_exact(handle, hooks, hook_bytes))
        return CFW_PLUGIN_BAD_FILE;
    if (cfw_plugin_crc(crc, hooks, hook_bytes) != header->crc32)
        return CFW_PLUGIN_BAD_FILE;
    for (uint32_t i = 0; i < header->bss_size / 4; i++)
        image[header->image_size / 4 + i] = 0;
    if (cfw_plugin_hooks_check(hooks, header->hook_count, header->image_size,
                               (uint32_t)trampolines, trampolines_used))
        return CFW_PLUGIN_BAD_HOOK;
    return 0;
}

/* Load the open file as the plugin `id`, or with `parent` (its feature
 * file's crc32) as that plugin's sidecar. *crc_out: the file's own.
 * *ready_slot gets its cfw_plugin_ready. */
static int load_file(int handle, uint32_t id, const uint32_t *parent, uint32_t *crc_out,
                     uint32_t *ready_slot)
{
    struct cfw_plugin_header header;
    trace_at(CFW_PHASE_LOAD, id, parent != 0);
    if (!read_exact(handle, &header, sizeof header))
        return CFW_PLUGIN_BAD_HEADER;
    int status = cfw_plugin_header_check(&header, CFW_FIRMWARE_TAG, id, cfw_core.loaded, parent);
    if (status)
        return status;
    *crc_out = header.crc32;

    /* One block: the image, its BSS, the hook records. The image starts on a
     * data-cache line, so what a plugin aligns to one for the disk's or the
     * USB's DMA (its link is from 0) is aligned in memory. */
    uint32_t hook_bytes = header.hook_count * sizeof(struct cfw_plugin_hook);
    uint32_t block = (uint32_t)OSOS_CALL(OSOS_OPERATOR_NEW, void *(*)(uint32_t))(
        header.image_size + header.bss_size + hook_bytes + CACHE_LINE - 1);
    if (!block)
        return CFW_PLUGIN_NO_MEMORY;
    uint32_t base = (block + CACHE_LINE - 1) & ~(CACHE_LINE - 1);
    uint32_t *image = (uint32_t *)base;
    struct cfw_plugin_hook *hooks =
        (struct cfw_plugin_hook *)(base + header.image_size + header.bss_size);

    status = read_image(handle, &header, image, hooks, hook_bytes);
    if (status) { /* nothing of it has run or is pointed at: the block goes back */
        OSOS_CALL(OSOS_CPP_DELETE, void (*)(void *))((void *)block);
        return status;
    }
    cfw_cache_flush();
    /* From here the block stays: a plugin that refuses the load in its init
     * may have handed the core pointers into it. */
    trace_at(CFW_PHASE_INIT, id, parent != 0);
    if (header.init != CFW_PLUGIN_NONE &&
        ((int (*)(const struct cfw_core_api *))(base + header.init))(&cfw_core))
        return CFW_PLUGIN_REFUSED;
    trace_at(CFW_PHASE_HOOKS, id, parent != 0);
    uint32_t flags = cfw_irq_save();
    trampolines_used = cfw_plugin_hooks_apply(hooks, header.hook_count, base,
                                              (uint32_t)trampolines, trampolines_used);
    cfw_cache_flush();
    cfw_irq_restore(flags);
    if (header.resources != CFW_PLUGIN_NONE) /* its menus, into the bank and the shared lists */
        cfw_ui_add((const struct cfw_plugin_resources *)(base + header.resources));
    if (header.ready != CFW_PLUGIN_NONE)
        *ready_slot = base + header.ready;
    return CFW_PLUGIN_LOADED;
}

/* Open <directory><name><suffix> on `volume` to read: 0 and the handle, as
 * FS_Open. The separators can be '/': OSOS's volumes take ':' '/' and '\\'
 * alike. Nothing is ever opened to write: the rsrc volume would refuse. */
static int file_open(uint32_t volume, const char *directory, const char *name,
                     const char *suffix, int *handle)
{
    uint32_t used = 0;
    for (uint32_t i = 0; i < sizeof path.text; i++)
        path.text[i] = 0;
    for (const char *part = directory; *part; part++)
        path.text[used++] = *part;
    for (const char *part = name; *part && used < sizeof path.text - sizeof SUFFIX; part++)
        path.text[used++] = *part;
    for (const char *part = suffix; *part; part++)
        path.text[used++] = *part;
    path.volume = (uint16_t)volume;
    *handle = 0;
    return OSOS_CALL(OSOS_FILE_OPEN, int (*)(const void *, uint32_t, uint32_t, int *))(
        &path, volume == DATA_VOLUME ? DATA_FOURCC : 0, 1, handle);
}

static void file_close(int handle)
{
    OSOS_CALL(OSOS_FILE_CLOSE, int (*)(int))(handle);
}

/* Once per boot, with the rsrc volume mounted: every plugin of the name table
 * that has a file in plugins/ and is not switched off in the store, in the
 * table's order, each followed by its sidecar while the debug plugin is
 * loaded; then every cfw_plugin_ready. In safe mode (plugin.h CFW_SAFE_*)
 * only the Plugins menu, or nothing. */
void cfw_plugins_load(void)
{
    if (done)
        return;
    done = 1;
    for (uint32_t i = 0; i < cfw_plugin_name_count; i++)
        if (cfw_plugin_names[i].flags & CFW_PLUGIN_ALWAYS && cfw_plugin_names[i].id < CFW_PLUGIN_IDS)
            cfw_core.always |= 1u << cfw_plugin_names[i].id;
    if (cfw_trace_valid(TRACE))
        cfw_core.found = *TRACE;
    trace.starts = cfw_core.found.starts + 1;
    store_io(0);
    cfw_core.failed = cfw_failure_of(store.flags, cfw_core.found.magic ? &cfw_core.found : 0);
    /* One that an earlier start could not write to the log yet is kept, unless
     * there is a newer one. */
    trace.owed = cfw_core.failed.kind ? cfw_core.failed : cfw_core.found.owed;
    cfw_core.disabled = store.disabled;
    int handle, no_plugins = file_open(DATA_VOLUME, "", SAFE_FILE, "", &handle) == 0;
    if (no_plugins)
        file_close(handle);
    uint32_t flags;
    cfw_core.safe = cfw_store_start(store.flags, no_plugins, &flags);
    trace.safe = (uint8_t)cfw_core.safe;
    /* Watched from here on; without a writable store, unwatched. */
    int watched = (flags != store.flags ? store_update(0, &flags) == 0 : store_writable) &&
                  cfw_core.safe != CFW_SAFE_NOTHING;

    int sidecars = 0;
    for (uint32_t i = 0; i < cfw_plugin_name_count; i++) {
        const struct cfw_plugin_name *plugin = &cfw_plugin_names[i];
        uint32_t id = plugin->id, crc = 0;
        if (id >= CFW_PLUGIN_IDS)
            continue;
        int status = CFW_PLUGIN_ABSENT;
        if (file_open(RSRC_VOLUME, DIRECTORY, plugin->name, SUFFIX, &handle) == 0) {
            cfw_core.installed |= 1u << id;
            status = CFW_PLUGIN_DISABLED;
            if (cfw_plugin_wanted(plugin->flags, store.disabled >> id & 1, cfw_core.safe,
                                  cfw_core.failed.kind == CFW_FAILED_PLUGIN &&
                                      cfw_core.failed.id == id))
                status = load_file(handle, id, 0, &crc, &ready[0][id]);
            file_close(handle);
        }
        cfw_core.status[id] = (uint8_t)status;
        if (status != CFW_PLUGIN_LOADED)
            continue;
        cfw_core.loaded |= 1u << id;
        if (plugin->flags & CFW_PLUGIN_DEBUG) {
            sidecars = cfw_core.safe == CFW_SAFE_NO;
        } else if (sidecars &&
                   file_open(RSRC_VOLUME, DIRECTORY, plugin->name, SIDECAR, &handle) == 0) {
            uint32_t own;
            if (load_file(handle, id, &crc, &own, &ready[1][id]) == CFW_PLUGIN_LOADED)
                cfw_core.debugged |= 1u << id;
            file_close(handle);
        }
    }
    for (uint32_t kind = 0; kind < 2; kind++)
        for (uint32_t id = 0; id < CFW_PLUGIN_IDS; id++)
            if (ready[kind][id]) {
                trace_at(CFW_PHASE_READY, id, kind);
                ((void (*)(const struct cfw_core_api *))ready[kind][id])(&cfw_core);
            }
    trace_at(CFW_PHASE_RUN, 0, 0);
    cfw_log_start(&trace.owed);
    if (watched && !osos_task_spawn("CFWW", watch_task, 0x20, WATCH_STACK)) {
        flags &= ~(CFW_STORE_LOADING | CFW_STORE_SAFE_LOADING);
        store_update(0, &flags); /* no one to wait: unwatched */
    }
}

/* From cfw_preferences_hook (settings.S), before OSOS loads the record. */
void cfw_plugins_preferences(void *record)
{
    cfw_core.preferences = record;
}

/* DiskMode_Exit mounts the rsrc volume: at boot, after the preferences and
 * before the UI's screens, and again when disk mode ends. The first mount
 * that succeeds loads the plugins, on the task that mounted it. */
PATCH_ARM int cfw_rsrc_mount(void)
{
    int result = OSOS_CALL(OSOS_RSRC_MOUNT_VOLUME, int (*)(void))();
    if (result == 0)
        cfw_plugins_load();
    return result;
}
PATCH_CALL(OSOS_RSRC_MOUNT_CALL, OSOS_RSRC_MOUNT_VOLUME, cfw_rsrc_mount);
#endif
