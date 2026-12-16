/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef CFW_OSOS_H
#define CFW_OSOS_H

/* Calls into Apple's OSOS. Addresses come from firmware/<fw>/bindings.h;
 * native entry points are ARM, called through plain function pointers. */

#include "bindings.h"

#ifndef __ASSEMBLER__
#include <stddef.h>
#include <stdint.h>

#define OSOS_CALL(address, type) ((type)(address))

/* One of OSOS's functions under a name of ours: a constant pointer, so a use
 * is a plain call to the address. */
#define OSOS_NATIVE(result, name, address, ...)                                    \
    __attribute__((unused)) static result (*const name)(__VA_ARGS__) =             \
        (result (*)(__VA_ARGS__))(address)

/* Settings action handlers are first asked with this argument whether they
 * handle an action; answer non-zero to keep the binding. */
#define OSOS_ACTION_SUPPORT_QUERY 0xdeadbeef

/* Opaque native objects. */
struct osos_native_string;
struct osos_media_entry;
struct osos_media_record;
struct osos_media_item;

/* The C++ library's std::string, a pointer to text it has on the heap. */
struct osos_string {
    char *heap;
};
OSOS_NATIVE(void, osos_string_init, OSOS_STRING_INIT, struct osos_string *, const char *from);
OSOS_NATIVE(void, osos_string_destroy, OSOS_STRING_DESTROY, struct osos_string *);

#ifdef OSOS_FILE_WRITE
/* A path on volume 0 (the data partition), as Preferences_Save builds it:
 * FS_Open reads all 260 bytes, so the text must be zero-padded. */
struct osos_path {
    uint16_t volume;
    char text[258];
};
#define OSOS_FS_DATA 0x64617461u /* 'data' */

OSOS_NATIVE(int, osos_fs_open, OSOS_FILE_OPEN, const struct osos_path *, uint32_t partition,
            uint32_t mode, int *handle);
OSOS_NATIVE(int, osos_fs_write, OSOS_FILE_WRITE, int handle, const void *, uint32_t size,
            uint32_t count, uint32_t *done);
OSOS_NATIVE(int, osos_file_close, OSOS_FILE_CLOSE, int handle);

/* `mode` 1 to read a file that is there, 2 to make one. These give 0 when it
 * worked. */
static inline int osos_file_open(const struct osos_path *file, uint32_t mode, int *opened)
{
    return osos_fs_open(file, OSOS_FS_DATA, mode, opened);
}

static inline int osos_file_write(int file, const void *bytes, uint32_t count)
{
    uint32_t done = 0;
    return osos_fs_write(file, bytes, count, 1, &done);
}
#endif

/* UI task: post "controller.<name>" to a screen controller, which then runs
 * that event of its layout (after the caller returns). */
static inline void osos_controller_post_event(void *controller, const char *name)
{
    struct osos_string string;
    osos_string_init(&string, name);
    OSOS_CALL(OSOS_CONTROLLER_POST_EVENT, int (*)(void *, struct osos_string *))(controller,
                                                                               &string);
    osos_string_destroy(&string);
}

/* The text of a native string object (row titles, album names): `units` of
 * UTF-16. */
OSOS_NATIVE(void, osos_native_string_assign_utf16, OSOS_NATIVE_STRING_ASSIGN_UTF16,
            struct osos_native_string *, const uint16_t *text, int32_t units);

/* --- UI resources --- */

/* The bank of all UI resources, by type ('Str ', 'View', ...) and ID. */
OSOS_NATIVE(void *, osos_resource_bank, OSOS_RESOURCE_BANK, void);
/* The bank's own bytes, to read or to change in place; 0 without it. */
OSOS_NATIVE(void *, osos_resource_get, OSOS_RESOURCE_GET, void *bank, uint32_t type, uint32_t id,
            uint32_t *size);
/* Copies `data` in, over a resource that has the ID. */
OSOS_NATIVE(void, osos_resource_set, OSOS_RESOURCE_SET, void *bank, uint32_t type, uint32_t id,
            const void *data, uint32_t size);
#ifdef OSOS_RESOURCE_BANK_INIT_OVERRIDES
/* Makes the table osos_resource_set keeps its copies in; a bank has none at
 * first. */
OSOS_NATIVE(void, osos_resource_open_overrides, OSOS_RESOURCE_BANK_INIT_OVERRIDES, void *bank);
/* Walks the stock resources of one type (the caller's object says which):
 * from *id to the next, 0 after the last. */
OSOS_NATIVE(const void *, osos_resource_next, OSOS_RESOURCE_NEXT, void *bank, uint32_t *id,
            uint32_t *size);
/* The items of the ITEM tables, for hiding: read them all again; show or hide
 * one (0: it is not one of them). */
OSOS_NATIVE(void, osos_menu_items_register, OSOS_MENU_ITEMS_REGISTER_TYPE, uint32_t type);
OSOS_NATIVE(int, osos_menu_item_set_visible, OSOS_MENU_ITEM_SET_VISIBLE, uint32_t item,
            uint32_t visible);

/* From now on `name` finds the resource `id`: the map gives a name's slot, a
 * new one for a new name. */
static inline void osos_resource_register(const char *name, uint32_t id)
{
    struct osos_string key;
    osos_string_init(&key, name);
    *OSOS_CALL(OSOS_RESOURCE_NAME_SLOT, uint32_t *(*)(uintptr_t, struct osos_string *))(
        OSOS_RESOURCE_NAME_MAP, &key) = id;
    osos_string_destroy(&key);
}
#endif

/* The UI resource service; its vtable +0x58 posts change notifications. */
OSOS_NATIVE(void *, osos_ui_resources, OSOS_MENU_ITEM_CHANGED, void);

#if defined(OSOS_RESOURCE_GET_BITMAP) && defined(OSOS_UI_SELECTION)
/* The image `id` as the views draw it (what a property read of type 'BMap'
 * gives), or 0. UI task. */
static inline void *osos_ui_bitmap(uint32_t id)
{
    void *resources = osos_ui_resources();
    return resources ? OSOS_CALL(OSOS_RESOURCE_GET_BITMAP, void *(*)(void *, uint32_t))(resources,
                                                                                       id)
                     : 0;
}

/* The row the list on the screen rests on, from 0. UI task. */
static inline uint32_t osos_ui_selected_row(void)
{
    void *selection = OSOS_CALL(OSOS_UI_SELECTION, void *(*)(void))();
    return (*(uint32_t (***)(void *))selection)[0x168 / 4](selection);
}
#endif

/* The Str `id` in the current language (falling back to the main bank), or 0.
 * UI task. */
static inline const char *osos_localized_string(uint32_t id)
{
    void *resources = osos_ui_resources();
    return resources ? OSOS_CALL(OSOS_RESOURCE_GET_STRING,
                                 const char *(*)(void *, uint32_t))(resources, id)
                     : 0;
}

/* The views showing `property` of a model read it again. */
static inline void osos_model_notify(void *model, uint32_t type, uint32_t property)
{
    void (*const *methods)(void *, uint32_t, uint32_t) = *(void (***)(void *, uint32_t, uint32_t))model;
    methods[0x58 / 4](model, type, property);
}

#define OSOS_NOTIFY_NONE 0x4e6f6e65 /* 'None' */
#define OSOS_NOTIFY_ANY 0x2a2a2a2a  /* '****': what Settings' own toggles send */

/* A menu item shows something new: the lists it is in draw it again. */
static inline void osos_menu_item_changed(uint32_t changed)
{
    void *service = osos_ui_resources();
    osos_model_notify(service, OSOS_NOTIFY_NONE, changed);
}

/* --- Settings --- */

/* The Settings screen's own answers, for what is not ours: whether it took
 * the action, whether the model has the property. */
OSOS_NATIVE(int, osos_settings_action, OSOS_SETTINGS_ACTION, void *controller, const char *,
            uint32_t argument);
OSOS_NATIVE(int, osos_settings_property, OSOS_SETTINGS_PROPERTY, void *model, uint32_t type,
            uint32_t property, uintptr_t *value);

/* --- Tasks and messages --- */

typedef void (*osos_task_entry)(int argc, char **argv);

/* Start a kernel task running entry(argc, argv); the name is copied. */
static inline void *osos_task_spawn(const char *name, osos_task_entry entry, uint32_t priority,
                                    uint32_t stack_bytes)
{
    return OSOS_CALL(OSOS_TASK_SPAWN, void *(*)(const char *, osos_task_entry, const char *,
                                                uint32_t, uint32_t, uint32_t, uint32_t))(
        name, entry, 0, priority, stack_bytes, 0, 0);
}

/* OSOS's counting semaphore handle: word 0 is the object {count, kernel
 * semaphore number} Semaphore_Init allocates. */
struct osos_semaphore {
    void *object;
    uint32_t reserved;
};

#ifdef OSOS_SEMAPHORE_INIT
/* Allocates its kernel semaphore; task context. */
static inline void osos_semaphore_init(struct osos_semaphore *semaphore)
{
    OSOS_CALL(OSOS_SEMAPHORE_INIT, void (*)(struct osos_semaphore *))(semaphore);
}

/* `from_isr` 1 from an interrupt handler, 0 from a task. */
static inline void osos_semaphore_signal(struct osos_semaphore *semaphore, int from_isr)
{
    OSOS_CALL(OSOS_SEMAPHORE_SIGNAL, void (*)(struct osos_semaphore *, int))(semaphore, from_isr);
}

/* Waits up to `ticks` for a signal; 1 on timeout, 0 when signalled. */
static inline int osos_semaphore_wait(struct osos_semaphore *semaphore, uint32_t ticks)
{
    return OSOS_CALL(OSOS_SEMAPHORE_WAIT_TIMEOUT, int (*)(void *, uint32_t))(semaphore->object,
                                                                             ticks);
}
#endif

/* Sleep `ticks` kernel ticks; 0 yields. */
#ifdef OSOS_USEC_TIMER
/* The SoC's free-running 1 MHz counter (wraps every ~71 minutes): real time,
 * unlike scheduler ticks, whose length follows the CPU clock. */
static inline uint32_t osos_usec(void)
{
    return *(volatile uint32_t *)OSOS_USEC_TIMER;
}
#endif

static inline void osos_task_sleep(uint32_t ticks)
{
    OSOS_CALL(OSOS_SCHEDULER_DELAY, void (*)(uint32_t))(ticks);
}

/* The calling task's message port, or 0 for a task without a UI context. */
static inline void *osos_task_port(void)
{
    void *context = OSOS_CALL(OSOS_TASK_CONTEXT, void *(*)(void))();
    return context ? *(void **)((char *)context + OSOS_TASK_CONTEXT_PORT) : 0;
}

/* Handlers get the 7-word message and return non-zero when they took it. */
typedef int (*osos_message_handler)(uint32_t *message, void *arg);

/* Register `handler` for messages of `type` in the calling task's loop. */
static inline void osos_message_add_handler(uint32_t type, osos_message_handler handler,
                                            void *arg)
{
    OSOS_CALL(OSOS_MESSAGE_ADD_HANDLER, void (*)(uint32_t, osos_message_handler, void *))(
        type, handler, arg);
}

/* Queue a copy of the 7-word `message` on `target`'s loop; 1 when queued. */
static inline int osos_message_post(void *sender, void *target, const uint32_t *message)
{
    return OSOS_CALL(OSOS_MESSAGE_POST, int (*)(void *, void *, const uint32_t *, uint32_t))(
        sender, target, message, 0);
}

/* --- Input, volume, media --- */

/* Press and release `key` like an iAP remote (task context). */
static inline void osos_input_press(uint32_t key)
{
    void (*event)(uint32_t, int, int) = OSOS_CALL(OSOS_INPUT_KEY_EVENT, void (*)(uint32_t, int, int));
    event(key, 1, 0);
    event(key, 0, 0);
}

/* The volume controller, or 0 before the UI created it; never constructs. */
static inline void *osos_volume_peek(void)
{
    return *(void *volatile *)OSOS_VOLUME_INSTANCE;
}

/* Virtual method at byte offset `slot` of a native object's vtable. */
static inline uintptr_t osos_method(void *object, unsigned int slot)
{
    return (*(uintptr_t **)object)[slot / 4];
}

/* 0..osos_volume_max(); safe off the UI task. */
static inline uint32_t osos_volume_level(void *volume)
{
    return ((uint32_t (*)(void *))osos_method(volume, OSOS_VOLUME_GET_LEVEL))(volume);
}

/* 0x100, or lower with the volume limit on. */
static inline uint32_t osos_volume_max(void *volume)
{
    return ((uint32_t (*)(void *))osos_method(volume, OSOS_VOLUME_GET_MAX))(volume);
}

/* Volume_Set: clamps to the limit, sets the output and the saved setting;
 * `notify` broadcasts the change (the on-screen volume bar). UI task only:
 * the listeners run on the caller. */
static inline void osos_volume_set(void *volume, uint32_t level, int notify)
{
    ((void (*)(void *, uint32_t, int))osos_method(volume, OSOS_VOLUME_SET))(volume, level,
                                                                          notify);
}

/* The media browser exists, i.e. the database is loaded: the test
 * DiskMode_ExitIfBrowserReady makes. Not yet early in a boot, nor through a
 * boot straight into disk mode (it is created after the cable comes out). */
/* The resampler lock's gate where it needs telling (1.3, src/pp/osos.h); the
 * Classic's lock asks cfw_bt_output_active itself. */
static inline void osos_output_lock(int on)
{
    (void)on;
}

static inline int osos_media_browser_ready(void)
{
    uintptr_t holder = *(volatile uintptr_t *)(OSOS_MEDIA_BROWSER_HOLDER + 0x14);
    return holder && *(volatile uintptr_t *)(holder + 0x30);
}

/* The iPod's name (the iTunesDB master playlist title iTunes sets) as UTF-16,
 * at most `max` units, not terminated. Returns the units copied, 0 without a
 * database. UI task only: it rebuilds the database after Disk Mode. */
static inline unsigned osos_ipod_name(uint16_t *out, unsigned max)
{
    uintptr_t holder = *(uintptr_t *)(OSOS_MEDIA_BROWSER_HOLDER + 0x14);
    uintptr_t browser = holder ? *(uintptr_t *)(holder + 0x30) : 0;
    void *database = browser ? *(void **)(browser + OSOS_BROWSER_DATABASE) : 0;
    if (!database)
        return 0;
    uintptr_t master = OSOS_CALL(OSOS_DATABASE_MASTER_PLAYLIST, uintptr_t (*)(void *))(database);
    if (!master)
        return 0;
    int bytes = 0;
    if (OSOS_CALL(OSOS_IMPORT_STRING_CACHE_READ,
                  int (*)(uintptr_t, uint32_t, uint16_t *, int *, int))(
            master + 0xcc, *(uint32_t *)(master + 0x124), out, &bytes, (int)(max * 2)))
        return 0;
    return (unsigned)bytes / 2;
}

static inline int osos_media_item_valid(struct osos_media_item *item)
{
    return OSOS_CALL(OSOS_MEDIA_ITEM_VALID, int (*)(struct osos_media_item *))(item);
}

#ifdef OSOS_PLAYER_INSTANCE
/* The media player, or 0 before anything created it; never constructs. */
static inline void *osos_player_peek(void)
{
    return *(void *volatile *)OSOS_PLAYER_INSTANCE;
}

/* 0 stopped, 1 playing, 2 paused. */
static inline uint32_t osos_player_state(void *player)
{
    return *(volatile uint8_t *)((uint8_t *)player + OSOS_PLAYER_STATE);
}
#endif

#ifdef OSOS_PLAYER_ELAPSED_MS

/* Position and the rest of the track, ms; both take the player lock. */
static inline uint32_t osos_player_elapsed_ms(void *player)
{
    return OSOS_CALL(OSOS_PLAYER_ELAPSED_MS, uint32_t (*)(void *))(player);
}

static inline uint32_t osos_player_remaining_ms(void *player)
{
    return OSOS_CALL(OSOS_PLAYER_REMAINING_MS, uint32_t (*)(void *))(player);
}

/* UI task only: seeking notifies the player's listeners on the caller. */
static inline void osos_player_seek(void *player, uint32_t ms)
{
    OSOS_CALL(OSOS_PLAYER_SEEK, int (*)(void *, uint32_t))(player, ms);
}

#ifdef OSOS_PLAYER_GET_SHUFFLE
/* Shuffle 0 off, 1 songs, 2 albums; repeat 0 off, 1 one, 2 all (iAP's). */
static inline uint32_t osos_player_shuffle(void *player)
{
    return OSOS_CALL(OSOS_PLAYER_GET_SHUFFLE, uint32_t (*)(void *))(player) & 0xff;
}

static inline uint32_t osos_player_repeat(void *player)
{
    return OSOS_CALL(OSOS_PLAYER_GET_REPEAT, uint32_t (*)(void *))(player) & 0xff;
}

/* UI task only: the shuffle setter rebuilds the play order. */
static inline void osos_player_set_shuffle(void *player, uint32_t mode)
{
    OSOS_CALL(OSOS_PLAYER_SET_SHUFFLE, void (*)(void *, uint32_t))(player, mode);
}

static inline void osos_player_set_repeat(void *player, uint32_t mode)
{
    OSOS_CALL(OSOS_PLAYER_SET_REPEAT, void (*)(void *, uint32_t))(player, mode);
}
#endif

/* MediaItem value object (24 bytes, +8 the song record). */
struct osos_media_item_value {
    uint32_t word[6];
};

/* The current queue entry as an item, under the player lock; 0 without
 * one. The item's record strings are database reads: UI task only. */
static inline int osos_player_current_item(void *player, struct osos_media_item_value *item)
{
    void *mutex = (uint8_t *)player + OSOS_PLAYER_MUTEX;
    OSOS_CALL(OSOS_MEDIA_ITEM_INIT, void *(*)(void *, void *, int))(item, 0, 0);
    OSOS_CALL(OSOS_PLAYER_LOCK, void (*)(void *))(mutex);
    int ok = OSOS_CALL(OSOS_PLAYER_CURRENT_ITEM, int (*)(void *, void *))(player, item);
    OSOS_CALL(OSOS_PLAYER_UNLOCK, void (*)(void *))(mutex);
    return ok && osos_media_item_valid((struct osos_media_item *)item);
}

#ifdef OSOS_HW_SERVICES_INSTANCE
/* Hardware services (battery, power), or 0 before it exists; never constructs. */
static inline void *osos_hw_services_peek(void)
{
    return *(void *volatile *)OSOS_HW_SERVICES_INSTANCE;
}

/* A no-argument getter at vtable byte offset `slot` (OSOS_HW_*). */
static inline uint32_t osos_hw_get(void *hw, unsigned slot)
{
    return ((uint32_t (*)(void *))osos_method(hw, slot))(hw);
}
#endif

/* SongRecord_Read*Utf16 into buf[256]: buf[0] units (0..255), then the text. */
static inline unsigned osos_record_text(uintptr_t reader, void *record, uint16_t *buf)
{
    buf[0] = 0;
    OSOS_CALL(reader, void (*)(void *, uint16_t *))(record, buf);
    return buf[0] > 255 ? 255 : buf[0];
}
#endif

#endif
#endif
