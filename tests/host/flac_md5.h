/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef CFW_FLAC_MD5_H
#define CFW_FLAC_MD5_H

#include <stdint.h>
#include "flac.h"

struct cfw_md5 {
    uint32_t state[4];
    uint64_t bytes;
    uint8_t block[64];
};

void cfw_md5_init(struct cfw_md5 *md5);
void cfw_md5_update(struct cfw_md5 *md5, const uint8_t *data, uint32_t size);
void cfw_md5_final(struct cfw_md5 *md5, uint8_t digest[16]);

/* Add the last decoded frame the way STREAMINFO's digest covers it. Only
 * meaningful for 1..2-channel streams: 3..7 channels are downmixed in place. */
void cfw_md5_samples(struct cfw_md5 *md5, const struct cfw_flac_decoder *decoder,
                     uint32_t channels, uint32_t bps);

#endif
