/* SPDX-License-Identifier: GPL-3.0-or-later */
/* build.py --demo on the Classic, on the host: the real worker (src/bt, as
 * the Classic compiles it) against src/bt/bt_demo.c's pretend module, through
 * the whole workflow: on, search, connect, a failed connect, the Device page
 * by a hold, forget, off. fake.c's own UART is left out (FAKE_DEMO_UART). */
#include <stdio.h>
#include <string.h>

#include "bt.h"
#include "fake.h"

static int failures;
#define CHECK(cond)                                                            \
    do {                                                                       \
        if (!(cond)) {                                                         \
            fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #cond);         \
            failures++;                                                        \
        }                                                                      \
    } while (0)
#define CHECK_STR(got, want)                                                   \
    do {                                                                       \
        if (strcmp((got), (want))) {                                           \
            fprintf(stderr, "%s:%d: \"%s\" != \"%s\"\n", __FILE__, __LINE__,   \
                    (got), (want));                                            \
            failures++;                                                        \
        }                                                                      \
    } while (0)

enum { LONG = 3000 }; /* ticks: 30 s of the worker's time */

static void ui(const char *action)
{
    cfw_bt_action_controller = &fake_controller;
    cfw_bt_action(action, 0);
    cfw_bt_action_controller = 0;
}

static int power_is_on(void) { return !strcmp(fake_power_value(), "On"); }
static int power_is_off(void) { return !strcmp(fake_power_value(), "Off"); }
static int three_found(void) { return fake_found_visible(2) && fake_search_label() != 1; }
static int headphones_linked(void) { return !strcmp(fake_row_name(0), "Demo Headphones (Connected)"); }
static int car_kit_failed(void) { return strstr(fake_found_name(2), "Couldn't") != 0; }
static int row_gone(void) { return !fake_row_visible(0); }

int main(void)
{
    fake_reset();
    ui("CFW_BT_Open");
    ui("CFW_BT_Power_Toggle");
    CHECK(fake_run_until(power_is_on, LONG) >= 0);

    ui("CFW_BT_Devices_Open");
    ui("CFW_BT_Search_Open");
    CHECK(fake_run_until(three_found, LONG) >= 0);
    fake_run(20);
    CHECK_STR(fake_found_name(0), "Demo Headphones");
    CHECK_STR(fake_found_name(1), "Demo Speaker");
    CHECK_STR(fake_found_name(2), "Demo Car Kit");

    /* Out of range: Couldn't Connect. Then the headphones (a connect to
     * another device would drop the link first, as with the module). */
    ui("CFW_BT_Found3");
    CHECK(fake_run_until(car_kit_failed, LONG) >= 0);
    ui("CFW_BT_Found1");
    CHECK(fake_run_until(headphones_linked, LONG) >= 0);

    /* The Device page by a hold on the first Devices row, then Forget. */
    ui("CFW_BT_SearchBack");
    ui("CFW_BT_R1");
    ui("CFW_BT_Hold");
    CHECK(fake_controller_events() == 1);
    CHECK_STR(fake_device_title(), "Demo Headphones");
    ui("CFW_BT_DevForget");
    CHECK(fake_run_until(row_gone, LONG) >= 0);

    ui("CFW_BT_Power_Toggle");
    CHECK(fake_run_until(power_is_off, LONG) >= 0);
    if (failures)
        return 1;
    puts("demo flow ok");
    return 0;
}
