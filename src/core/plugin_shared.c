/* SPDX-License-Identifier: GPL-3.0-or-later */
/* The base's hooks at the places of OSOS more than one plugin wants. A site
 * takes one hook, and the loader refuses a plugin whose site is taken; so
 * these are the base's, there from boot (a plugin loaded later misses
 * nothing), and the plugins ask for them (plugin.h cfw_core_api).
 *
 * The audio output. The I2S device is handed a fill, the function that gives
 * it the next block of 16-bit stereo; its SetFill (the device's vtable +8)
 * comes here, and the device gets cfw_audio_fill. One plugin may be the
 * source of the audio instead of OSOS's mixer (the USB DAC, while a computer
 * plays through the iPod); the others see the blocks the mixer gives (the
 * waveform seek bar learns a track's waveform from them).
 *
 * Disk mode. The single call of DiskMode_Enter (the disk-mode screen's, a
 * blne) and both of DiskMode_Exit (when disk mode ends, and the database
 * load when the media app makes its browser, at boot too) come here, and the
 * plugins are told: before the enter, after the exit. The plugins themselves
 * are loaded inside DiskMode_Exit (plugins.c), so a plugin loaded at boot
 * hears of that very exit. */
#include "bindings.h"
#include "osos.h"
#include "patch.h"
#include "plugin.h"
#include "plugin_log.h"
#include "sites.h"

#define OBSERVERS 4
#define LISTENERS 8

/* The payload's .bss: zero at every boot. */
static void *volatile stock_fill; /* the mixer's fill, as last handed to the device */
static volatile cfw_audio_source_fn source;
static cfw_audio_block_fn observers[OBSERVERS];
static volatile uint32_t observer_count;
static cfw_event_fn listeners[LISTENERS];
static volatile uint32_t listener_count;

void cfw_audio_source_set(cfw_audio_source_fn fill)
{
    source = fill;
}

void cfw_audio_observer_add(cfw_audio_block_fn observer)
{
    uint32_t count = observer_count;
    if (count < OBSERVERS && observer) {
        observers[count] = observer; /* there before it is counted: the I/O task reads */
        observer_count = count + 1;
    }
}

void cfw_events_add(cfw_event_fn listener)
{
    uint32_t count = listener_count;
    if (count < LISTENERS && listener) {
        listeners[count] = listener;
        listener_count = count + 1;
    }
}

/* I/O task: one block for the I2S DMA. */
PATCH_ARM void cfw_audio_fill(uint32_t frames, void **out)
{
    cfw_audio_source_fn from = source;
    if (from && from(frames, out))
        return;
    void (*stock)(uint32_t, void **) = (void (*)(uint32_t, void **))stock_fill;
    if (!stock)
        return;
    stock(frames, out);
    for (uint32_t i = 0; i < observer_count; i++)
        observers[i](*out, frames);
}

/* I2S device +8: keep the caller's fill, hand the device ours (0 stays 0). */
PATCH_ARM int cfw_audio_set_fill(void *device, void *fill)
{
    stock_fill = fill;
    return OSOS_CALL(OSOS_I2S_SET_FILL, int (*)(void *, void *))(
        device, fill ? (void *)cfw_audio_fill : 0);
}
PATCH_POINTER(OSOS_I2S_SET_FILL_SLOT, OSOS_I2S_SET_FILL, cfw_audio_set_fill);

static void tell(uint32_t event)
{
    for (uint32_t i = 0; i < listener_count; i++)
        listeners[i](event);
}

typedef int (*disk_mode_fn)(void *, void *, void *, void *);

PATCH_ARM int cfw_shared_disk_mode_enter(void *a, void *b, void *c, void *d)
{
    cfw_plugins_store_settle(); /* the disk is the computer's from here on */
    cfw_log_settle();
    tell(CFW_EVENT_DISK_MODE_ENTER);
    return OSOS_CALL(OSOS_DISK_MODE_ENTER, disk_mode_fn)(a, b, c, d);
}

PATCH_ARM int cfw_shared_disk_mode_exit(void *a, void *b, void *c, void *d)
{
    int result = OSOS_CALL(OSOS_DISK_MODE_EXIT, disk_mode_fn)(a, b, c, d);
    cfw_log_release();
    tell(CFW_EVENT_DISK_MODE_EXIT);
    return result;
}
PATCH_CALL_COND(OSOS_DISK_MODE_ENTER_CALL, 0x1, OSOS_DISK_MODE_ENTER, cfw_shared_disk_mode_enter);
PATCH_CALL(OSOS_DISK_MODE_EXIT_CALL, OSOS_DISK_MODE_EXIT, cfw_shared_disk_mode_exit);
PATCH_CALL(OSOS_DISK_MODE_LOAD_CALL, OSOS_DISK_MODE_EXIT, cfw_shared_disk_mode_exit);
