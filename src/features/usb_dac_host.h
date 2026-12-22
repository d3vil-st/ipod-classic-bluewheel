/* SPDX-License-Identifier: GPL-3.0-or-later */
/* How a volume change on the iPod reaches the computer the DAC is on. Found
 * out from what the computer does, on each connect (OSOS-free:
 * tests/host/test_usb_dac_host.c):
 *
 *   READS  the iPod's volume is set and the USB Audio status interrupt says
 *          so; the computer reads the new value (Linux, macOS);
 *   KEYS   it did not read (Windows takes no notice of that interrupt): the
 *          wheel is volume keys instead, the computer changes its own volume
 *          by them and sets the iPod's, as it does for its own slider;
 *   ALONE  nor did it set a volume after a key (the DAC is not the output
 *          its keys work): the wheel sets the iPod's volume alone. */
#ifndef CFW_USB_DAC_HOST_H
#define CFW_USB_DAC_HOST_H

#include <stdint.h>

enum { CFW_DAC_HOST_READS = 0, CFW_DAC_HOST_KEYS, CFW_DAC_HOST_ALONE };
#define CFW_DAC_HOST_WAIT 700000u /* us for the computer to answer */

struct cfw_dac_host {
    volatile uint8_t way;             /* CFW_DAC_HOST_* */
    volatile uint8_t told, keyed;     /* waiting for a read, for a set */
    volatile uint8_t proven;          /* a set followed a key: KEYS it is */
    volatile uint32_t told_at, reads; /* when, and the count of reads then */
    volatile uint32_t keyed_at, sets;
};

static inline void cfw_dac_host_reset(struct cfw_dac_host *host)
{
    host->way = CFW_DAC_HOST_READS;
    host->told = host->keyed = host->proven = 0;
}

/* The status interrupt is asked for: `reads` the computer's reads so far.
 * While an answer is awaited the first one counts. */
static inline void cfw_dac_host_told(struct cfw_dac_host *host, uint32_t now, uint32_t reads)
{
    if (host->told)
        return;
    host->told_at = now;
    host->reads = reads;
    host->told = 1;
}

/* A volume key that should have changed the computer's volume. */
static inline void cfw_dac_host_keyed(struct cfw_dac_host *host, uint32_t now, uint32_t sets)
{
    if (host->keyed)
        return;
    host->keyed_at = now;
    host->sets = sets;
    host->keyed = 1;
}

/* Now and then: what the computer did. `keys`: it has taken our keyboard. */
static inline void cfw_dac_host_look(struct cfw_dac_host *host, uint32_t now, uint32_t reads,
                                     uint32_t sets, int keys)
{
    if (host->told && now - host->told_at >= CFW_DAC_HOST_WAIT) {
        host->told = 0;
        if (reads != host->reads)
            host->way = CFW_DAC_HOST_READS;
        else if (host->way == CFW_DAC_HOST_READS && keys)
            host->way = CFW_DAC_HOST_KEYS;
    }
    if (host->keyed && now - host->keyed_at >= CFW_DAC_HOST_WAIT) {
        host->keyed = 0;
        if (sets != host->sets)
            host->proven = 1;
        else if (!host->proven && host->way == CFW_DAC_HOST_KEYS)
            host->way = CFW_DAC_HOST_ALONE;
    }
}

#endif
