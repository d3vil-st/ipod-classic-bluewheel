/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef CFW_OSOS_H
#define CFW_OSOS_H

/* The Classic's calls into OSOS (src/core/osos.h), on 1.3: the same names and
 * signatures for src/bt, which is built unchanged. src/pp is first on the include path. What 1.3 has is called
 * (bindings.h); the Classic's resources are the page engine's texts
 * (screens.c); what is not mapped yet answers "nothing", as the Classic code
 * expects from a firmware without it. */

#include "bindings.h"

#ifndef __ASSEMBLER__
#include <stddef.h>
#include <stdint.h>

#define OSOS_CALL(address, type) ((type)(address))

/* Settings action handlers are first asked with this argument whether they
 * handle an action (the Classic's dispatch; 1.3's pages call directly). */
#define OSOS_ACTION_SUPPORT_QUERY 0xdeadbeef

/* The power mode the Classic reads from OSOS's data (0 up, 1 going to sleep,
 * 2 off): the payload's sleep wrapper keeps it (sleep.c). The dock
 * accessory's ID (OSOS_ACCESSORY_ID) is 1.3's own (bindings.h). */
extern volatile int8_t cfw_power_mode;
#define OSOS_POWER_MODE ((uintptr_t)&cfw_power_mode)

/* --- UI resources: the page engine's texts ------------------------------- */

#define OSOS_TYPE_STR  0x53747220u /* 'Str ' */
#define OSOS_TYPE_SORC 0x534f5243u /* 'SORC' */

const char *cfw_ui_text(uint16_t id);
void cfw_ui_set_text(uint16_t id, const char *text);
void cfw_ui_redraw(uint16_t label);

static inline void *osos_resource_bank(void)
{
    return (void *)1; /* one bank: the engine's */
}

/* 'SORC' `id`: a text source of one block, {0x80, 'Str ' id, 1}, the shape
 * the Classic's generator gives action labels (bt_menu.c label_string): on
 * 1.3 a label is its 'Str ' already. 'Str ' `id`: the engine's text. */
void *cfw_osos_resource(uint32_t type, uint32_t id, uint32_t *size);

static inline void *osos_resource_get(void *bank, uint32_t type, uint32_t id, uint32_t *size)
{
    (void)bank;
    return cfw_osos_resource(type, id, size);
}

/* A new text for 'Str ' `id` (copied, as the Classic's bank keeps a copy). */
static inline void osos_resource_set(void *bank, uint32_t type, uint32_t id, const void *data,
                                     uint32_t size)
{
    (void)bank;
    (void)size;
    if (type == OSOS_TYPE_STR)
        cfw_ui_set_text((uint16_t)id, (const char *)data);
}

/* The 'Str ' `id`: ours from the engine, else Apple's in the current
 * language (the global lookup: 0 on a task with no string table), or 0. */
const char *cfw_osos_string(uint32_t id);

static inline const char *osos_localized_string(uint32_t id)
{
    return cfw_osos_string(id);
}

/* 1.3's notify (bindings.h OSOS_NOTIFY); the status bar's model is every
 * data object its slot asked (screens.c). */
void cfw_osos_notify(void *model, uint32_t type, uint32_t property);

static inline void osos_model_notify(void *model, uint32_t type, uint32_t property)
{
    cfw_osos_notify(model, type, property);
}

#define OSOS_NOTIFY_NONE 0x4e6f6e65 /* 'None' */
#define OSOS_NOTIFY_ANY 0x2a2a2a2a  /* '****' */

/* A row shows something new: `item` is its label's 'Str ' (the generated
 * <toggle>_Item). */
static inline void osos_menu_item_changed(uint32_t item)
{
    cfw_ui_redraw((uint16_t)item);
}

/* A screen controller's event: the page the Classic opens on a hold
 * (bt_menu.c, controller.CFW_BT_Device). 1.3 has no controller: the engine
 * opens the hold's page (screens.c cfw_ui_open_hold). */
#define OSOS_CONTROLLER_OPTIONAL 1
void cfw_ui_open_hold(void); /* screens.c */
static inline void osos_controller_post_event(void *controller, const char *name)
{
    (void)controller;
    (void)name;
    cfw_ui_open_hold();
}

/* --- Tasks and messages --------------------------------------------------- */

typedef void (*osos_task_entry)(int argc, char **argv);

/* 0x11c808(name, entry, argument string, priority, stack, a, b), as on the
 * Classic; a and b as iPodFirm's usb-audio-out task, tested on 1.3 (Apple's
 * own calls pass 1 and a small number). */
static inline void *osos_task_spawn(const char *name, osos_task_entry entry, uint32_t priority,
                                    uint32_t stack_bytes)
{
    return OSOS_CALL(OSOS_TASK_SPAWN, void *(*)(const char *, osos_task_entry, const char *,
                                                uint32_t, uint32_t, uint32_t, uint32_t))(
        name, entry, 0, priority, stack_bytes, 1, 3);
}

/* The SoC's free-running 1 MHz counter. */
static inline uint32_t osos_usec(void)
{
    return *(volatile uint32_t *)OSOS_USEC_TIMER;
}

/* `ticks` of the Classic's 10 ms kernel tick; 1.3's sleep takes ms. */
static inline void osos_task_sleep(uint32_t ticks)
{
    OSOS_CALL(OSOS_TASK_SLEEP, void (*)(uint32_t))(ticks ? ticks * 10 : 1);
}

/* Messages to the UI task (osos13.c): 1.3 delivers an event object to a
 * target object on the target's task ('MsgS', 0x13d6d4 → 0x13d368, which
 * calls target vtable + 0x30). A port here is our target for the task that
 * asked for it; 0 on a task without a UI context. */
void *osos_task_port(void);

typedef int (*osos_message_handler)(uint32_t *message, void *arg);
void osos_message_add_handler(uint32_t type, osos_message_handler handler, void *arg);
int osos_message_post(void *sender, void *target, const uint32_t *message);

/* --- Input and volume (plan C1, C2) --------------------------------------- */

/* Press and release `key`, one of the Classic's codes (2.0.4's
 * Input_KeyEvent: 0x17 play/pause, 0x1a next, 0x1b previous, 0x24 play, 0x25
 * pause), as the Simple Remote does on 1.3: its own codes (table 0x63ef30:
 * 0x1c play/pause, 0x1e next, 0x1d previous, 0x3b play, 0x3c pause). */
static inline void osos_input_press(uint32_t key)
{
    uint32_t code = key == 0x17 ? 0x1c : key == 0x1a ? 0x1e : key == 0x1b ? 0x1d
                  : key == 0x24 ? 0x3b : key == 0x25 ? 0x3c : 0;
    if (!code)
        return;
    void (*event)(uint32_t, int, int) = OSOS_CALL(OSOS_KEY_EVENT, void (*)(uint32_t, int, int));
    event(code, 1, 0);
    event(code, 0, 0);
}

/* The volume: the main provider's level, 0..100 (osos_volume_max), or no
 * provider (0) early in the boot. */
static inline void *osos_volume_peek(void)
{
    return *(void *volatile *)OSOS_APP_POINTER;
}

static inline uint32_t osos_volume_level(void *volume)
{
    return *(volatile uint32_t *)((char *)volume + OSOS_VOLUME_LEVEL);
}

static inline uint32_t osos_volume_max(void *volume)
{
    (void)volume;
    return 100;
}

/* UI task only: the listeners run on the caller. 1.3's set always tells
 * them (the volume bar). */
static inline void osos_volume_set(void *volume, uint32_t level, int notify)
{
    (void)notify;
    OSOS_CALL(OSOS_VOLUME_SET_13, void (*)(void *, uint32_t))(volume, level > 100 ? 100 : level);
}

/* --- Player (plan C8) ---------------------------------------------------- */

/* src/bt's guard for the play state: the player is there to ask. */
#define OSOS_PLAYER_INSTANCE OSOS_APP_POINTER

static inline void *osos_player_peek(void)
{
    char *provider = *(char *volatile *)OSOS_APP_POINTER;
    char *library = provider ? *(char *volatile *)(provider + OSOS_PROVIDER_LIBRARY) : 0;
    char *settings = library ? *(char *volatile *)(library + OSOS_LIBRARY_SETTINGS) : 0;
    return settings ? *(void *volatile *)(settings + OSOS_SETTINGS_PLAYER) : 0;
}

/* 1 playing, 2 paused, 0 stopped (bindings.h). */
static inline uint32_t osos_player_state(void *player)
{
    volatile char *p = (volatile char *)player;
    uint32_t state = *(volatile uint8_t *)(p + OSOS_PLAYER_ALTERNATE)
                         ? *(volatile uint32_t *)(p + OSOS_PLAYER_STATE_ALT)
                         : *(volatile uint32_t *)(p + OSOS_PLAYER_STATE_13);
    if (state == 1 || state == 2)
        return state;
    return state == 0 && *(volatile uint32_t *)(p + OSOS_PLAYER_HELD) ? 2 : 0;
}

/* The music database is loaded (database.c, in the payload). */
extern volatile uint8_t cfw_database_ready;

/* --- Media ------------------------------------------------------------------ */

/* The resampler lock's gate, for the COP (src/pp/resampler.c): written
 * through the uncached view; nothing without the lock. */
#if defined(CFW_FEATURE_RESAMPLER_LOCK_BT_GATED)
extern volatile uint8_t cfw_rate_gate[]; /* its first byte (resampler.c) */
#endif
static inline void osos_output_lock(int on)
{
#if defined(CFW_FEATURE_RESAMPLER_LOCK_BT_GATED)
    *(volatile uint8_t *)((uintptr_t)cfw_rate_gate | OSOS_UNCACHED) = (uint8_t)(on != 0);
#else
    (void)on;
#endif
}

static inline int osos_media_browser_ready(void)
{
    return cfw_database_ready;
}

/* The iPod's name (the master playlist's, as on the Classic) as UTF-16, at
 * most `max` units, not terminated; 0 without a database. UI task. */
unsigned cfw_osos_ipod_name(uint16_t *out, unsigned max);

static inline unsigned osos_ipod_name(uint16_t *out, unsigned max)
{
    return cfw_osos_ipod_name(out, max);
}

#endif
#endif
