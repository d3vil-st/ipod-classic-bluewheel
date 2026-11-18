/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Sleep on 1.3: 0x1ee8d0
 * saves the settings and calls the power controller's sleep method (vtable
 * 0x670720 + 0x70 = 0x1dfdd4), which turns the display off, enters the
 * power mode and returns after the wake. The Classic's Bluetooth worker
 * follows OSOS's power mode byte (0 up, 1 going down, 2 off: bt_power.c
 * hold / release); on 1.3 this wrapper is that byte: 1 while the worker lets
 * the module go (up to SLEEP_HOLD_MS, until its radio is off), 2 asleep, 0
 * after the wake, when it reconnects. */

#include "pp.h"
#include "sites.h"

enum { SLEEP_HOLD_MS = 1500, SLEEP_STEP_MS = 50 };

volatile int8_t cfw_power_mode;            /* osos.h OSOS_POWER_MODE */
int (*volatile cfw_extra_radio_on)(void);  /* CFW_EXTRA's bt_radio_on (loader.c) */

PATCH_ARM int cfw_sleep(void *controller, int flag)
{
    cfw_power_mode = 1;
    int (*radio_on)(void) = cfw_extra_radio_on;
    for (unsigned int ms = 0; radio_on && radio_on() && ms < SLEEP_HOLD_MS; ms += SLEEP_STEP_MS)
        OSOS_CALL(OSOS_TASK_SLEEP, void (*)(int))(SLEEP_STEP_MS);
    cfw_power_mode = 2;
    int result = OSOS_CALL(OSOS_SLEEP_METHOD, int (*)(void *, int))(controller, flag);
    cfw_power_mode = 0;
    return result;
}

PATCH_POINTER(OSOS_SLEEP_SLOT, OSOS_SLEEP_METHOD, cfw_sleep);
