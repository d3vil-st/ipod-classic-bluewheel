/* SPDX-License-Identifier: GPL-3.0-or-later */
/* MD5 (RFC 1321), for checking decoded audio against STREAMINFO's digest. */
#include "flac_build.h"
#include "flac_md5.h"

static const uint32_t md5_k[64] = {
    0xd76aa478, 0xe8c7b756, 0x242070db, 0xc1bdceee, 0xf57c0faf, 0x4787c62a, 0xa8304613, 0xfd469501,
    0x698098d8, 0x8b44f7af, 0xffff5bb1, 0x895cd7be, 0x6b901122, 0xfd987193, 0xa679438e, 0x49b40821,
    0xf61e2562, 0xc040b340, 0x265e5a51, 0xe9b6c7aa, 0xd62f105d, 0x02441453, 0xd8a1e681, 0xe7d3fbc8,
    0x21e1cde6, 0xc33707d6, 0xf4d50d87, 0x455a14ed, 0xa9e3e905, 0xfcefa3f8, 0x676f02d9, 0x8d2a4c8a,
    0xfffa3942, 0x8771f681, 0x6d9d6122, 0xfde5380c, 0xa4beea44, 0x4bdecfa9, 0xf6bb4b60, 0xbebfbc70,
    0x289b7ec6, 0xeaa127fa, 0xd4ef3085, 0x04881d05, 0xd9d4d039, 0xe6db99e5, 0x1fa27cf8, 0xc4ac5665,
    0xf4292244, 0x432aff97, 0xab9423a7, 0xfc93a039, 0x655b59c3, 0x8f0ccc92, 0xffeff47d, 0x85845dd1,
    0x6fa87e4f, 0xfe2ce6e0, 0xa3014314, 0x4e0811a1, 0xf7537e82, 0xbd3af235, 0x2ad7d2bb, 0xeb86d391,
};
static const uint8_t md5_r[16] = { 7, 12, 17, 22, 5, 9, 14, 20, 4, 11, 16, 23, 6, 10, 15, 21 };

static void md5_block(uint32_t state[4], const uint8_t *p)
{
    uint32_t m[16], a = state[0], b = state[1], c = state[2], d = state[3];
    for (int i = 0; i < 16; i++)
        m[i] = p[4*i] | (uint32_t)p[4*i+1] << 8 | (uint32_t)p[4*i+2] << 16 |
               (uint32_t)p[4*i+3] << 24;
    for (int i = 0; i < 64; i++) {
        uint32_t f;
        int g;
        switch (i >> 4) {
        case 0: f = (b & c) | (~b & d); g = i; break;
        case 1: f = (d & b) | (~d & c); g = (5*i + 1) & 15; break;
        case 2: f = b ^ c ^ d; g = (3*i + 5) & 15; break;
        default: f = c ^ (b | ~d); g = (7*i) & 15; break;
        }
        uint32_t t = a + f + md5_k[i] + m[g];
        int r = md5_r[(i >> 4) * 4 + (i & 3)];
        a = d; d = c; c = b;
        b += t << r | t >> (32 - r);
    }
    state[0] += a; state[1] += b; state[2] += c; state[3] += d;
}

void cfw_md5_init(struct cfw_md5 *md5)
{
    md5->state[0] = 0x67452301;
    md5->state[1] = 0xefcdab89;
    md5->state[2] = 0x98badcfe;
    md5->state[3] = 0x10325476;
    md5->bytes = 0;
}

void cfw_md5_update(struct cfw_md5 *md5, const uint8_t *data, uint32_t size)
{
    uint32_t used = (uint32_t)md5->bytes & 63;
    md5->bytes += size;
    while (size--) {
        md5->block[used++] = *data++;
        if (used == 64) {
            md5_block(md5->state, md5->block);
            used = 0;
        }
    }
}

void cfw_md5_final(struct cfw_md5 *md5, uint8_t digest[16])
{
    uint64_t bits = md5->bytes * 8;
    static const uint8_t pad = 0x80, zero = 0;
    cfw_md5_update(md5, &pad, 1);
    while ((md5->bytes & 63) != 56)
        cfw_md5_update(md5, &zero, 1);
    for (int i = 0; i < 8; i++) {
        uint8_t byte = (uint8_t)(bits >> (8 * i));
        cfw_md5_update(md5, &byte, 1);
    }
    for (int i = 0; i < 16; i++)
        digest[i] = (uint8_t)(md5->state[i >> 2] >> (8 * (i & 3)));
}

void cfw_md5_samples(struct cfw_md5 *md5, const struct cfw_flac_decoder *decoder,
                     uint32_t channels, uint32_t bps)
{
    /* FLAC's digest: interleaved samples, little-endian, (bps + 7) / 8 bytes. */
    uint32_t count = cfw_flac_block(decoder), width = (bps + 7) / 8;
    for (uint32_t i = 0; i < count; i++) {
        for (uint32_t ch = 0; ch < channels; ch++) {
            int32_t sample = cfw_flac_channel(decoder, ch)[i] >> (CFW_FLAC_DEPTH - (int)bps);
            uint8_t bytes[4] = { (uint8_t)sample, (uint8_t)(sample >> 8),
                                 (uint8_t)(sample >> 16), (uint8_t)(sample >> 24) };
            cfw_md5_update(md5, bytes, width);
        }
    }
}
