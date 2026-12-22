/* SPDX-License-Identifier: GPL-3.0-or-later */
/* What the USB DAC plugin publishes (plugin.h publish, under its id) for its
 * debug sidecar (usb_dac_debug.c): the stream's counters, where they are. */
#ifndef CFW_USB_DAC_DEBUG_H
#define CFW_USB_DAC_DEBUG_H

#include <stdint.h>

struct cfw_usbdac_debug {
    /* packets taken from the host; completions reclaimed from the stock
     * handler; underruns; silent blocks; the ring's bytes written and read
     * (their difference is its level); frames dropped and repeated against
     * drift; interrupts; endpoint disables that did not complete */
    const volatile uint32_t *packets, *reclaimed, *underruns, *silent, *ring_write, *ring_read,
        *drops, *repeats, *irqs, *stuck;
    /* how a volume change on the iPod reaches the host (usb_dac_host.h
     * CFW_DAC_HOST_*); its reads and sets of the volume and mute; the key
     * reports it took */
    const volatile uint8_t *host_way;
    const volatile uint32_t *volume_reads, *volume_sets, *key_reports;
};

#endif
