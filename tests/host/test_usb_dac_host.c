/* SPDX-License-Identifier: GPL-3.0-or-later */
/* src/features/usb_dac_host.h on the host: how the DAC finds out what a
 * computer does with a volume change on the iPod. */
#include <stdio.h>
#include "usb_dac_host.h"

static int failures;
#define CHECK(x) do { if (!(x)) { printf("line %d: %s\n", __LINE__, #x); failures++; } } while (0)
#define WAIT CFW_DAC_HOST_WAIT

int main(void)
{
    struct cfw_dac_host h = {.way = 9, .told = 1, .keyed = 1, .proven = 1};
    cfw_dac_host_reset(&h);
    CHECK(h.way == CFW_DAC_HOST_READS && !h.told && !h.keyed && !h.proven);

    /* Linux: told, it reads */
    cfw_dac_host_told(&h, 1000, 5);
    cfw_dac_host_look(&h, 1000 + WAIT - 1, 5, 0, 1);
    CHECK(h.told && h.way == CFW_DAC_HOST_READS); /* not decided early */
    cfw_dac_host_look(&h, 1000 + WAIT, 6, 0, 1);
    CHECK(!h.told && h.way == CFW_DAC_HOST_READS);

    /* a turn of the wheel tells many times: the first one's time counts */
    cfw_dac_host_told(&h, 0xffffff00u, 6); /* and the clock wraps */
    cfw_dac_host_told(&h, 0xffffff00u + WAIT / 2, 6);
    cfw_dac_host_look(&h, 0xffffff00u + WAIT, 6, 0, 0);
    CHECK(h.way == CFW_DAC_HOST_READS); /* no keyboard taken: no keys */

    /* Windows: told, no read; keys, and it sets */
    cfw_dac_host_told(&h, 0, 6);
    cfw_dac_host_look(&h, WAIT, 6, 3, 1);
    CHECK(h.way == CFW_DAC_HOST_KEYS);
    cfw_dac_host_keyed(&h, WAIT, 3);
    cfw_dac_host_look(&h, 2 * WAIT, 6, 4, 1);
    CHECK(h.way == CFW_DAC_HOST_KEYS && h.proven);
    /* later a key that changes nothing does not undo it */
    cfw_dac_host_keyed(&h, 3 * WAIT, 4);
    cfw_dac_host_look(&h, 4 * WAIT, 6, 4, 1);
    CHECK(h.way == CFW_DAC_HOST_KEYS);

    /* keys that go elsewhere: alone, until the computer reads after all */
    cfw_dac_host_reset(&h);
    cfw_dac_host_told(&h, 0, 0);
    cfw_dac_host_look(&h, WAIT, 0, 0, 1);
    cfw_dac_host_keyed(&h, WAIT, 0);
    cfw_dac_host_look(&h, 2 * WAIT, 0, 0, 1);
    CHECK(h.way == CFW_DAC_HOST_ALONE);
    cfw_dac_host_told(&h, 2 * WAIT, 0);
    cfw_dac_host_look(&h, 3 * WAIT, 0, 0, 1);
    CHECK(h.way == CFW_DAC_HOST_ALONE);
    cfw_dac_host_told(&h, 3 * WAIT, 0);
    cfw_dac_host_look(&h, 4 * WAIT, 1, 0, 1);
    CHECK(h.way == CFW_DAC_HOST_READS);
    return failures != 0;
}
