/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Host-test stand-in for the generated bluetooth_bindings.c. Label k of row r
 * is SORC 0x1000 + r * 0x10 + k; fake.c resolves it to Str 0x2000 + the same.
 * Rows: 0 Scan, 1-6 Device1-6, 7 Forget All, 10 Device page's Forget, 11-16 Found1-6. */
#include "ui.h"

const int32_t cfw_bt_scan_states[] = {0, 1, 2, 3};
const int32_t cfw_bt_device1_names[] = {0};
const int32_t cfw_bt_device2_names[] = {0};
const int32_t cfw_bt_device3_names[] = {0};
const int32_t cfw_bt_device4_names[] = {0};
const int32_t cfw_bt_device5_names[] = {0};
const int32_t cfw_bt_device6_names[] = {0};
const int32_t cfw_bt_found1_names[] = {0};
const int32_t cfw_bt_found2_names[] = {0};
const int32_t cfw_bt_found3_names[] = {0};
const int32_t cfw_bt_found4_names[] = {0};
const int32_t cfw_bt_found5_names[] = {0};
const int32_t cfw_bt_found6_names[] = {0};
const int32_t cfw_bt_forgetall_states[] = {0, 1, 2};
const int32_t cfw_bt_devforget_states[] = {0, 1, 2};
static const uint32_t cfw_bt_scan_labels[] = {0x1000, 0x1001, 0x1002, 0x1003};
const struct cfw_ui_action cfw_bt_scan = {0x200, 0, 0x300 + 0, 4, cfw_bt_scan_labels};
static const uint32_t cfw_bt_device1_labels[] = {0x1010};
const struct cfw_ui_action cfw_bt_device1 = {0x200, 1, 0x300 + 1, 1, cfw_bt_device1_labels};
static const uint32_t cfw_bt_device2_labels[] = {0x1020};
const struct cfw_ui_action cfw_bt_device2 = {0x200, 2, 0x300 + 2, 1, cfw_bt_device2_labels};
static const uint32_t cfw_bt_device3_labels[] = {0x1030};
const struct cfw_ui_action cfw_bt_device3 = {0x200, 3, 0x300 + 3, 1, cfw_bt_device3_labels};
static const uint32_t cfw_bt_device4_labels[] = {0x1040};
const struct cfw_ui_action cfw_bt_device4 = {0x200, 4, 0x300 + 4, 1, cfw_bt_device4_labels};
static const uint32_t cfw_bt_device5_labels[] = {0x1050};
const struct cfw_ui_action cfw_bt_device5 = {0x200, 5, 0x300 + 5, 1, cfw_bt_device5_labels};
static const uint32_t cfw_bt_device6_labels[] = {0x1060};
const struct cfw_ui_action cfw_bt_device6 = {0x200, 6, 0x300 + 6, 1, cfw_bt_device6_labels};
static const uint32_t cfw_bt_forgetall_labels[] = {0x1070, 0x1071, 0x1072};
const struct cfw_ui_action cfw_bt_forgetall = {0x200, 7, 0x300 + 7, 3, cfw_bt_forgetall_labels};
static const uint32_t cfw_bt_devforget_labels[] = {0x10a0, 0x10a1, 0x10a2};
const struct cfw_ui_action cfw_bt_devforget = {0x200, 10, 0x300 + 10, 3, cfw_bt_devforget_labels};
static const uint32_t cfw_bt_found1_labels[] = {0x10b0};
const struct cfw_ui_action cfw_bt_found1 = {0x200, 11, 0x300 + 11, 1, cfw_bt_found1_labels};
static const uint32_t cfw_bt_found2_labels[] = {0x10c0};
const struct cfw_ui_action cfw_bt_found2 = {0x200, 12, 0x300 + 12, 1, cfw_bt_found2_labels};
static const uint32_t cfw_bt_found3_labels[] = {0x10d0};
const struct cfw_ui_action cfw_bt_found3 = {0x200, 13, 0x300 + 13, 1, cfw_bt_found3_labels};
static const uint32_t cfw_bt_found4_labels[] = {0x10e0};
const struct cfw_ui_action cfw_bt_found4 = {0x200, 14, 0x300 + 14, 1, cfw_bt_found4_labels};
static const uint32_t cfw_bt_found5_labels[] = {0x10f0};
const struct cfw_ui_action cfw_bt_found5 = {0x200, 15, 0x300 + 15, 1, cfw_bt_found5_labels};
static const uint32_t cfw_bt_found6_labels[] = {0x1100};
const struct cfw_ui_action cfw_bt_found6 = {0x200, 16, 0x300 + 16, 1, cfw_bt_found6_labels};
/* Sub-menu rows on the Bluetooth screen (no labels). */
const struct cfw_ui_action cfw_bt_devices_row = {0x210, 1, 0x401, 0, 0};
const struct cfw_ui_action cfw_bt_settings_row = {0x210, 2, 0x402, 0, 0};
