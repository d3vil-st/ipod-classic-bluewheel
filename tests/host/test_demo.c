/* SPDX-License-Identifier: GPL-3.0-or-later */
/* src/bt/bt_demo.c (build.py --demo) on the host: the pretend module answers
 * the worker's commands with the module's lines, at their times. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "bt_uart.h"

static uint32_t now_ms;
uint32_t clock_ms(void) { return now_ms; }
void fake_scheduler_delay(uint32_t ticks) { now_ms += ticks * 10; }

static int failures;
#define CHECK(cond)                                                            \
    do {                                                                       \
        if (!(cond)) {                                                         \
            fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #cond);         \
            failures++;                                                        \
        }                                                                      \
    } while (0)

static void send(const char *command)
{
    for (const char *p = command; *p; p++)
        cfw_bt_uart_write((uint8_t)*p);
    cfw_bt_uart_write('\r');
    cfw_bt_uart_write('\n');
}

/* Every line due within `ms`, joined with '|'. */
static const char *lines(uint32_t ms)
{
    static char out[2048];
    size_t n = 0;
    out[0] = 0;
    for (uint32_t end = now_ms + ms; now_ms <= end; now_ms += 10) {
        int byte;
        while ((byte = cfw_bt_uart_read()) >= 0) {
            if (byte == '\r')
                continue;
            if (n + 2 < sizeof out)
                out[n++] = byte == '\n' ? '|' : (char)byte, out[n] = 0;
        }
    }
    return out;
}

int main(void)
{
    cfw_bt_uart_open(CFW_BT_BAUD_115200);
    send("AT");
    CHECK(!strcmp(lines(100), "OK|"));
    send("AT+DEVSTAT");
    CHECK(!strcmp(lines(100), "+DEVSTAT=0|OK|"));
    send("AT+BTEN=1");
    send("AT+DEVSTAT");
    CHECK(!strcmp(lines(100), "OK|+DEVSTAT=7|OK|"));
    send("AT+PLIST");
    CHECK(!strcmp(lines(100), "+PLIST=E|OK|"));

    /* A search: its results come in over seconds, not at once. */
    send("AT+SCAN=1");
    CHECK(!strcmp(lines(100), "OK|+SCAN=S|"));
    const char *found = lines(5000);
    CHECK(strstr(found, "+SCAN=1,-60,0,D0D0D0000001,Demo Headphones,240404|") == found);
    CHECK(strstr(found, "+SCAN=3,-60,0,D0D0D0000003,Demo Car Kit,240404|+SCAN=E|"));

    /* A connect pages, links and pairs. */
    send("AT+A2DPCONN=D0D0D0000001");
    CHECK(!strcmp(lines(100), "OK|+A2DPSTAT=2|"));
    CHECK(!strcmp(lines(2000), "+A2DPSTAT=3|+A2DPDEV=D0D0D0000001,Demo Headphones|"));
    send("AT+A2DPINFO");
    CHECK(!strcmp(lines(100), "+A2DPDEV=D0D0D0000001,Demo Headphones|+A2DPSTAT=3|OK|"));
    send("AT+RSSI=D0D0D0000001");
    const char *rssi = lines(100);
    /* the module's scale (0 = fine), close by: 2 with a jitter of +-3, so 4-5 bars */
    CHECK(!strncmp(rssi, "OK|+RSSI=D0D0D0000001,", 22));
    long value = strtol(rssi + 22, NULL, 10);
    CHECK(value >= -1 && value <= 5);
    send("AT+PLIST");
    CHECK(!strcmp(lines(100), "+PLIST=1,320,D0D0D0000001,Demo Headphones|+PLIST=E|OK|"));

    /* Out of range: the page ends in standby. */
    send("AT+A2DPCONN=D0D0D0000003");
    CHECK(!strcmp(lines(100), "OK|+A2DPSTAT=2|"));
    CHECK(!strcmp(lines(5000), "+A2DPSTAT=1|"));

    /* Disconnect, forget. */
    send("AT+A2DPCONN=D0D0D0000002");
    lines(2000);
    send("AT+A2DPDISC");
    CHECK(!strcmp(lines(100), "OK|+A2DPSTAT=1|"));
    send("AT+PLIST=D0D0D0000001");
    CHECK(!strcmp(lines(100), "OK|"));
    send("AT+PLIST");
    CHECK(!strcmp(lines(100), "+PLIST=1,320,D0D0D0000002,Demo Speaker|+PLIST=E|OK|"));
    send("AT+PLIST=0");
    send("AT+PLIST");
    CHECK(!strcmp(lines(100), "OK|+PLIST=E|OK|"));

    /* The idle wait ends when a reply is due. */
    send("AT");
    CHECK(cfw_bt_uart_wait(50) == 0);
    lines(100);
    CHECK(cfw_bt_uart_wait(5) == 1);

    if (failures)
        return 1;
    puts("demo ok");
    return 0;
}
