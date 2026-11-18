/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Host-test stand-in for the bluetooth_ui.h the build generates from
 * src/ui/bluetooth.ui (toolkit/menus.py). IDs are arbitrary; keep the names in
 * step with what bt.c uses. */
#ifndef CFW_BT_UI_GENERATED_H
#define CFW_BT_UI_GENERATED_H
#include "ui.h"

#define CFW_BT_Screen 0x100u
#define CFW_BT_Layout 0x101u
#define CFW_BT_Power_Item 0x110u
#define CFW_BT_Power_Value 0x111u
#define CFW_BT_Panel_Value 0x112u /* the right panel's text */
#define CFW_BT_AutoConn_Item 0x120u
#define CFW_BT_AutoConn_Value 0x121u
#define CFW_BT_Input_Item 0x130u
#define CFW_BT_Input_Value 0x131u
#define CFW_BT_Name_Item 0x140u
#define CFW_BT_Name_Value 0x141u
#define CFW_BT_Device_Title 0x150u
#define CFW_BT_T_On 0u /* no language banks on the host: English literals */
#define CFW_BT_T_Off 0u
#define CFW_BT_T_Connected 0u
#define CFW_BT_T_Connecting 0u
#define CFW_BT_T_CouldntConnect 0u
#define CFW_BT_T_Starting 0u
#define CFW_BT_T_TurningOff 0u
#define CFW_BT_T_Checking 0u
#define CFW_BT_T_NotFound 0u
#define CFW_BT_T_Docked 0u
#define CFW_BT_T_Headphones 0u
#define CFW_BT_T_LineOut 0u
#define CFW_BT_T_Digital 0u
extern const struct cfw_ui_action cfw_bt_scan;
extern const struct cfw_ui_action cfw_bt_device1;
extern const struct cfw_ui_action cfw_bt_device2;
extern const struct cfw_ui_action cfw_bt_device3;
extern const struct cfw_ui_action cfw_bt_device4;
extern const struct cfw_ui_action cfw_bt_device5;
extern const struct cfw_ui_action cfw_bt_device6;
extern const struct cfw_ui_action cfw_bt_forgetall;
extern const struct cfw_ui_action cfw_bt_found1;
extern const struct cfw_ui_action cfw_bt_found2;
extern const struct cfw_ui_action cfw_bt_found3;
extern const struct cfw_ui_action cfw_bt_found4;
extern const struct cfw_ui_action cfw_bt_found5;
extern const struct cfw_ui_action cfw_bt_found6;
extern const struct cfw_ui_action cfw_bt_devforget;
extern const struct cfw_ui_action cfw_bt_devices_row;
extern const struct cfw_ui_action cfw_bt_settings_row;
extern const int32_t cfw_bt_scan_states[4];
extern const int32_t cfw_bt_device1_names[1];
extern const int32_t cfw_bt_device2_names[1];
extern const int32_t cfw_bt_device3_names[1];
extern const int32_t cfw_bt_device4_names[1];
extern const int32_t cfw_bt_device5_names[1];
extern const int32_t cfw_bt_device6_names[1];
extern const int32_t cfw_bt_found1_names[1];
extern const int32_t cfw_bt_found2_names[1];
extern const int32_t cfw_bt_found3_names[1];
extern const int32_t cfw_bt_found4_names[1];
extern const int32_t cfw_bt_found5_names[1];
extern const int32_t cfw_bt_found6_names[1];
extern const int32_t cfw_bt_forgetall_states[3];
extern const int32_t cfw_bt_devforget_states[3];

#endif
