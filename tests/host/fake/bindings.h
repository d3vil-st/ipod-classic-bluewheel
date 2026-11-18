/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Host-test stand-in for firmware/<fw>/bindings.h. Every OSOS address is a
 * host function or variable from tests/host/fake.c, so src/core/osos.h's
 * inline wrappers compile and run unchanged. */
#ifndef CFW_TEST_BINDINGS_H
#define CFW_TEST_BINDINGS_H
#include <stdint.h>

void *fake_resource_bank(void);
void *fake_resource_get(void *, uint32_t, uint32_t, uint32_t *);
void fake_resource_set(void *, uint32_t, uint32_t, const void *, uint32_t);
void *fake_ui_resources(void);
void *fake_task_spawn(const char *, void (*)(int, char **), const char *, uint32_t,
                      uint32_t, uint32_t, uint32_t);
void fake_scheduler_delay(uint32_t);
void *fake_task_context(void);
void fake_message_add_handler(uint32_t, int (*)(uint32_t *, void *), void *);
int fake_message_post(void *, void *, const uint32_t *, uint32_t);
void fake_input_key_event(uint32_t, int, int);
/* Address of a function that aborts the test; a variable, so the casts in
 * osos.h wrappers bt.c never calls don't name a mismatched function type. */
extern uintptr_t fake_unused_address;
void fake_unused(void); /* that function, where osos.h needs a constant (OSOS_NATIVE) */
extern void *fake_volume_instance;
extern void *fake_player_instance;
extern volatile int8_t fake_power_mode;
extern volatile int8_t fake_accessory_id;
extern volatile uint32_t fake_headphone_gpio;
extern uintptr_t fake_settings_model_slot[2];
extern uint32_t fake_deep_sleep_minutes;
extern uintptr_t fake_statusbar_slot[3];
extern uintptr_t fake_browser_holder[8];
extern volatile uint32_t fake_disk_mode;
extern uintptr_t fake_prefs_slot[2];
extern uintptr_t fake_panel_reads[2];
extern volatile uint32_t fake_usec_timer; /* +10 ms per fake tick */
uintptr_t fake_master_playlist(void *);
int fake_string_cache_read(uintptr_t, uint32_t, uint16_t *, int *, int);
struct osos_string;
void fake_string_init(struct osos_string *, const char *);
void fake_string_destroy(struct osos_string *);
int fake_controller_post_event(void *, struct osos_string *);

#define OSOS_RESOURCE_BANK         ((uintptr_t)fake_resource_bank)
#define OSOS_RESOURCE_GET          ((uintptr_t)fake_resource_get)
#define OSOS_RESOURCE_SET          ((uintptr_t)fake_resource_set)
#define OSOS_MENU_ITEM_CHANGED     ((uintptr_t)fake_ui_resources)
#define OSOS_TASK_SPAWN            ((uintptr_t)fake_task_spawn)
#define OSOS_SCHEDULER_DELAY       ((uintptr_t)fake_scheduler_delay)
#define OSOS_TASK_CONTEXT          ((uintptr_t)fake_task_context)
#define OSOS_TASK_CONTEXT_PORT     0x1c
#define OSOS_MESSAGE_ADD_HANDLER   ((uintptr_t)fake_message_add_handler)
#define OSOS_MESSAGE_POST          ((uintptr_t)fake_message_post)
#define OSOS_INPUT_KEY_EVENT       ((uintptr_t)fake_input_key_event)
#define OSOS_VOLUME_INSTANCE       ((uintptr_t)&fake_volume_instance)
#define OSOS_VOLUME_GET_LEVEL      0x5c
#define OSOS_VOLUME_GET_MAX        0x64
#define OSOS_VOLUME_SET            0x54
#define OSOS_PLAYER_INSTANCE       ((uintptr_t)&fake_player_instance)
#define OSOS_PLAYER_STATE          0x93d
#define OSOS_POWER_MODE            ((uintptr_t)&fake_power_mode)
#define OSOS_ACCESSORY_ID          ((uintptr_t)&fake_accessory_id)
#define OSOS_HEADPHONE_GPIO        ((uintptr_t)&fake_headphone_gpio)
#define OSOS_HEADPHONE_BIT         0x40u
#define CFW_SETTINGS_MODEL_ADDR    ((uintptr_t)fake_settings_model_slot)
#define OSOS_DEEP_SLEEP_MINUTES    ((uintptr_t)&fake_deep_sleep_minutes)
#define CFW_STATUSBAR_ADDR         ((uintptr_t)fake_statusbar_slot)
#define OSOS_MEDIA_BROWSER_HOLDER  ((uintptr_t)fake_browser_holder)
#define CFW_DISK_MODE_ADDR         ((uintptr_t)&fake_disk_mode)
#define CFW_PREFS_ADDR             ((uintptr_t)fake_prefs_slot)
#define OSOS_PREFS_VERSION         0x3e
#define OSOS_PREFS_CFW_BYTE        0xb87
#define OSOS_PREFS_DIRTY           0xb8c
#define CFW_PANEL_READS_ADDR       ((uintptr_t)fake_panel_reads)
#define OSOS_USEC_TIMER            ((uintptr_t)&fake_usec_timer)
#define OSOS_BROWSER_DATABASE      0x10
#define OSOS_DATABASE_MASTER_PLAYLIST ((uintptr_t)fake_master_playlist)
#define OSOS_IMPORT_STRING_CACHE_READ ((uintptr_t)fake_string_cache_read)
#define OSOS_STRING_INIT           ((uintptr_t)fake_string_init)
#define OSOS_STRING_DESTROY        ((uintptr_t)fake_string_destroy)
#define OSOS_CONTROLLER_POST_EVENT ((uintptr_t)fake_controller_post_event)

/* Referenced by osos.h wrappers bt.c never calls. */
#define OSOS_NATIVE_STRING_ASSIGN_UTF16 ((uintptr_t)fake_unused)
#define OSOS_SETTINGS_ACTION            ((uintptr_t)fake_unused)
#define OSOS_SETTINGS_PROPERTY          ((uintptr_t)fake_unused)
#define OSOS_MEDIA_ITEM_VALID           (fake_unused_address)
#define OSOS_RESOURCE_GET_STRING        (fake_unused_address)

#endif
