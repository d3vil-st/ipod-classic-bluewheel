/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Deep sleep 10 minutes after light sleep instead of 30 while Bluetooth is on
 * (main payload, CFW_FEATURE_BT_DEEP_SLEEP). In light sleep the dock rail
 * stays up and the module keeps its A2DP link (connected standby), so a module that is on drains the battery until deep sleep cuts the
 * rail. Only OSOS's default of 30 minutes is shortened (240 with a powered
 * iAP accessory and 0 = no alarm stay as they are), and only while CFW_EXTRA
 * reports Bluetooth on: the module answered and its radio is on. */
#include "osos.h"
#include "patch.h"
#include "sites.h"
#if defined(CFW_LOAD_EXTRA)
#include "extra_abi.h"
#endif

#if defined(CFW_FEATURE_BT_DEEP_SLEEP) && defined(CFW_LOAD_EXTRA) && \
    defined(OSOS_DEEP_SLEEP_ALARM_CALL)
enum { STOCK_DEEP_SLEEP_MINUTES = 30, BT_DEEP_SLEEP_MINUTES = 10 };

PATCH_ARM void cfw_arm_deep_sleep_alarm(uint32_t minutes)
{
    const volatile struct cfw_extra_abi *abi =
        (const volatile struct cfw_extra_abi *)CFW_EXTRA_ABI_RAM_ADDR;
    if (minutes == STOCK_DEEP_SLEEP_MINUTES && abi->magic == CFW_EXTRA_ABI_MAGIC &&
        abi->bt_radio_on && abi->bt_radio_on())
        minutes = BT_DEEP_SLEEP_MINUTES;
    OSOS_CALL(OSOS_POWER_ARM_DEEP_SLEEP_ALARM, void (*)(uint32_t))(minutes);
}

PATCH_CALL(OSOS_DEEP_SLEEP_ALARM_CALL, OSOS_POWER_ARM_DEEP_SLEEP_ALARM, cfw_arm_deep_sleep_alarm);
#endif
