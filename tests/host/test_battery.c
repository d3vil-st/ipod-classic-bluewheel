/* SPDX-License-Identifier: GPL-3.0-or-later */
/* src/features/battery.h: the percent over the voltage, how it moves, the
 * picture. "test_battery pictures" writes every picture instead: percent,
 * external, dark, then the pixels. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "battery.h"

/* OSOS's thresholds (the same in 1.1.2, 2.0.4 and 2.0.5). */
static const uint16_t thresholds[BATTERY_THRESHOLDS] = {675, 721, 732, 750, 761, 769, 776, 784,
                                                        792, 801, 825, 847, 865, 877, 901};
static void check(int ok, const char *what, long a, long b)
{
    if (!ok) {
        printf("%s (%ld, %ld)\n", what, a, b);
        exit(1);
    }
}

static uint32_t now;
/* `minutes` of readings every 2 s, `sag` lower every fifth time (the disk). */
static void run(struct battery_state *s, uint32_t from, uint32_t to, int external, int charged,
                uint32_t minutes, uint32_t sag)
{
    uint32_t count = minutes * 30, before = s->percent;
    for (uint32_t i = 0; i < count; i++, now += 2000) {
        uint32_t raw = from + (int32_t)(to - from) * (int32_t)i / (int32_t)count;
        int settling = !s->valid || s->settling;
        check(battery_due(s, external, now), "a reading is due", (long)i, 0);
        battery_reading(s, raw - (i % 5 == 4 ? sag : 0), external, charged, now, thresholds);
        check(!battery_due(s, external, now + 1999), "no reading so soon", (long)i, 0);
        if (!settling && external)
            check(s->percent >= before, "fell on the charger", s->percent, before);
        if (!settling && !external)
            check(s->percent <= before, "rose on battery", s->percent, before);
        if (!settling && !charged)
            check(abs((int)s->percent - (int)before) <= 1, "a jump", s->percent, before);
        before = s->percent;
    }
}

static void write_pictures(void)
{
    for (int percent = 0; percent <= 100; percent++)
        for (int external = 0; external < 2; external++)
            for (int dark = 0; dark < 2; dark++) {
                static uint32_t out[BATTERY_HEIGHT][BATTERY_WIDTH];
                battery_picture(out, (uint32_t)percent, external, dark);
                uint8_t head[3] = {(uint8_t)percent, (uint8_t)external, (uint8_t)dark};
                fwrite(head, 1, 3, stdout);
                fwrite(out, 1, sizeof out, stdout);
            }
}

int main(int argc, char **argv)
{
    if (argc > 1 && !strcmp(argv[1], "pictures")) {
        write_pictures();
        return 0;
    }
    uint32_t last = 0;
    for (uint32_t raw = 0; raw < 1024; raw++) {
        uint32_t percent = battery_percent(raw * 16, thresholds);
        check(percent >= last && percent <= 100, "percent over the voltage", (long)raw, percent);
        /* within a step of OSOS's own 16 */
        uint32_t level = 0;
        while (level < 15 && raw >= thresholds[level])
            level++;
        check(abs((int)(percent * 15) - (int)(level * 100)) <= 51 + 15, "far from OSOS's level",
              (long)percent, (long)level);
        last = percent;
    }
    check(battery_percent(588 * 16, thresholds) == 0, "empty", 0, 0);
    check(battery_percent(972 * 16, thresholds) == 100, "full", 0, 0);

    struct battery_state s;
    memset(&s, 0, sizeof s);
    now = 5000;
    run(&s, 860, 858, 0, 0, 5, 40);                /* a start, the disk spinning up now and then */
    check(s.percent >= 72 && s.percent <= 88, "after a start", s.percent, 0);
    uint32_t held = s.percent;
    run(&s, 858, 780, 0, 0, 600, 40);              /* ten hours of playing */
    check(s.percent < held && s.percent > 25 && s.percent < 60, "after ten hours", s.percent, held);
    held = s.percent;
    run(&s, 850, 850, 1, 0, 1, 0);                 /* the charger: the voltage jumps, the percent not */
    check(s.percent <= held + 1, "a jump at the cable", s.percent, held);
    run(&s, 850, 975, 1, 0, 180, 0);
    check(s.percent == 99, "nearly charged", s.percent, 0);
    run(&s, 975, 975, 1, 1, 1, 0);
    check(s.percent == 100, "charged", s.percent, 0);
    run(&s, 960, 958, 0, 0, 3, 0);                 /* the cable out */
    check(s.percent >= 95 && s.percent <= 100, "the cable out", s.percent, 0);
    /* unplugged half way: it goes to the battery's own voltage, down, in its steps */
    memset(&s, 0, sizeof s);
    run(&s, 792, 792, 0, 0, 3, 0);
    held = s.percent;
    run(&s, 880, 900, 1, 0, 40, 0);
    check(s.percent > held + 30, "charging", s.percent, held);
    run(&s, 801, 801, 0, 0, 20, 0);
    check(s.percent < held + 12 && s.percent >= held, "unplugged half way", s.percent, held);
    /* the cable out as the disk starts, and the voltage back after that: never up, and hardly down */
    memset(&s, 0, sizeof s);
    run(&s, 801, 801, 0, 0, 3, 0);
    run(&s, 830, 830, 1, 0, 20, 0);
    for (uint32_t i = 0, last_percent = s.percent; i < 40; i++, now += 2000) {
        battery_reading(&s, i < 4 ? 770 : 840, 0, 0, now, thresholds);
        check(s.percent <= last_percent, "rose after the cable", s.percent, last_percent);
        last_percent = s.percent;
    }
    check(s.percent >= 55, "low after a sag", s.percent, 0);
    /* the clock going round */
    memset(&s, 0, sizeof s);
    now = 0xffffffffu - 60000;
    run(&s, 830, 829, 0, 0, 5, 0);

    static uint32_t out[BATTERY_HEIGHT][BATTERY_WIDTH];
    for (int percent = 0; percent <= 110; percent++) {
        battery_picture(out, (uint32_t)percent, percent & 1, percent & 2);
        check(!(out[0][0] >> 24) && !(out[BATTERY_ROWS - 1][BATTERY_BODY - 1] >> 24), "a corner",
              percent, 0);
        check(out[5][0] >> 24 >= 0xcc && out[5][BATTERY_BODY + 1] >> 24 >= 0xcc, "the body, the tip",
              percent, 0);
    }
    printf("ok\n");
    return 0;
}
