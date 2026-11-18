/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Stream header, decoder state and PCM output around libffmpegFLAC; see
 * flac.h. */
#include "flac_build.h"
#include "flac.h"
#include "decoder.h"

_Static_assert(MAX_BLOCKSIZE == CFW_FLAC_MAX_BLOCK, "libffmpegFLAC block size");
_Static_assert(MAX_CHANNELS == CFW_FLAC_MAX_CHANNELS, "libffmpegFLAC channels");
_Static_assert(FLAC_OUTPUT_DEPTH == CFW_FLAC_DEPTH, "libffmpegFLAC output depth");

struct cfw_flac_decoder {
    FLACContext flac;
    int32_t blocks[MAX_CHANNELS][MAX_BLOCKSIZE];
};


uint32_t cfw_flac_decoder_bytes(void)
{
    return sizeof(struct cfw_flac_decoder);
}

/* CRC-16 of a frame (polynomial 0x8005, MSB first), checked against its footer:
 * libffmpegFLAC checks only the header's CRC-8, so a damaged frame would
 * otherwise decode into noise. */
static const uint16_t crc16_table[256] = {
    0x0000, 0x8005, 0x800f, 0x000a, 0x801b, 0x001e, 0x0014, 0x8011,
    0x8033, 0x0036, 0x003c, 0x8039, 0x0028, 0x802d, 0x8027, 0x0022,
    0x8063, 0x0066, 0x006c, 0x8069, 0x0078, 0x807d, 0x8077, 0x0072,
    0x0050, 0x8055, 0x805f, 0x005a, 0x804b, 0x004e, 0x0044, 0x8041,
    0x80c3, 0x00c6, 0x00cc, 0x80c9, 0x00d8, 0x80dd, 0x80d7, 0x00d2,
    0x00f0, 0x80f5, 0x80ff, 0x00fa, 0x80eb, 0x00ee, 0x00e4, 0x80e1,
    0x00a0, 0x80a5, 0x80af, 0x00aa, 0x80bb, 0x00be, 0x00b4, 0x80b1,
    0x8093, 0x0096, 0x009c, 0x8099, 0x0088, 0x808d, 0x8087, 0x0082,
    0x8183, 0x0186, 0x018c, 0x8189, 0x0198, 0x819d, 0x8197, 0x0192,
    0x01b0, 0x81b5, 0x81bf, 0x01ba, 0x81ab, 0x01ae, 0x01a4, 0x81a1,
    0x01e0, 0x81e5, 0x81ef, 0x01ea, 0x81fb, 0x01fe, 0x01f4, 0x81f1,
    0x81d3, 0x01d6, 0x01dc, 0x81d9, 0x01c8, 0x81cd, 0x81c7, 0x01c2,
    0x0140, 0x8145, 0x814f, 0x014a, 0x815b, 0x015e, 0x0154, 0x8151,
    0x8173, 0x0176, 0x017c, 0x8179, 0x0168, 0x816d, 0x8167, 0x0162,
    0x8123, 0x0126, 0x012c, 0x8129, 0x0138, 0x813d, 0x8137, 0x0132,
    0x0110, 0x8115, 0x811f, 0x011a, 0x810b, 0x010e, 0x0104, 0x8101,
    0x8303, 0x0306, 0x030c, 0x8309, 0x0318, 0x831d, 0x8317, 0x0312,
    0x0330, 0x8335, 0x833f, 0x033a, 0x832b, 0x032e, 0x0324, 0x8321,
    0x0360, 0x8365, 0x836f, 0x036a, 0x837b, 0x037e, 0x0374, 0x8371,
    0x8353, 0x0356, 0x035c, 0x8359, 0x0348, 0x834d, 0x8347, 0x0342,
    0x03c0, 0x83c5, 0x83cf, 0x03ca, 0x83db, 0x03de, 0x03d4, 0x83d1,
    0x83f3, 0x03f6, 0x03fc, 0x83f9, 0x03e8, 0x83ed, 0x83e7, 0x03e2,
    0x83a3, 0x03a6, 0x03ac, 0x83a9, 0x03b8, 0x83bd, 0x83b7, 0x03b2,
    0x0390, 0x8395, 0x839f, 0x039a, 0x838b, 0x038e, 0x0384, 0x8381,
    0x0280, 0x8285, 0x828f, 0x028a, 0x829b, 0x029e, 0x0294, 0x8291,
    0x82b3, 0x02b6, 0x02bc, 0x82b9, 0x02a8, 0x82ad, 0x82a7, 0x02a2,
    0x82e3, 0x02e6, 0x02ec, 0x82e9, 0x02f8, 0x82fd, 0x82f7, 0x02f2,
    0x02d0, 0x82d5, 0x82df, 0x02da, 0x82cb, 0x02ce, 0x02c4, 0x82c1,
    0x8243, 0x0246, 0x024c, 0x8249, 0x0258, 0x825d, 0x8257, 0x0252,
    0x0270, 0x8275, 0x827f, 0x027a, 0x826b, 0x026e, 0x0264, 0x8261,
    0x0220, 0x8225, 0x822f, 0x022a, 0x823b, 0x023e, 0x0234, 0x8231,
    0x8213, 0x0216, 0x021c, 0x8219, 0x0208, 0x820d, 0x8207, 0x0202,
};

static uint32_t crc16(const uint8_t *data, uint32_t size)
{
    uint32_t crc = 0;
    while (size--)
        crc = ((crc << 8) ^ crc16_table[(crc >> 8) ^ *data++]) & 0xffff;
    return crc;
}

static uint32_t be(const uint8_t *p, int bytes)
{
    uint32_t value = 0;
    while (bytes--)
        value = value << 8 | *p++;
    return value;
}

uint32_t cfw_flac_id3v2_bytes(const uint8_t *data, uint32_t size)
{
    if (size < 10 || data[0] != 'I' || data[1] != 'D' || data[2] != '3')
        return 0;
    uint32_t body = (uint32_t)(data[6] & 0x7f) << 21 | (uint32_t)(data[7] & 0x7f) << 14 |
                    (uint32_t)(data[8] & 0x7f) << 7 | (data[9] & 0x7f);
    return 10 + body + ((data[5] & 0x10) ? 10 : 0);
}

int cfw_flac_streaminfo(const uint8_t si[CFW_FLAC_STREAMINFO_BYTES], struct cfw_flac_info *info)
{
    uint32_t packed = be(si + 10, 4); /* rate:20 channels-1:3 bps-1:5 total[35:32]:4 */
    info->min_block = be(si, 2);
    info->max_block = be(si + 2, 2);
    info->min_frame = be(si + 4, 3);
    info->max_frame = be(si + 7, 3);
    info->rate = packed >> 12;
    info->channels = ((packed >> 9) & 7) + 1;
    info->bps = ((packed >> 4) & 31) + 1;
    info->total = (uint64_t)(packed & 15) << 32 | be(si + 14, 4);
    for (int i = 0; i < 16; i++)
        info->md5[i] = si[18 + i];
    if (info->rate == 0 || info->rate > CFW_FLAC_MAX_RATE ||
        info->channels > CFW_FLAC_MAX_CHANNELS || info->bps < 4 || info->bps > 24 ||
        info->min_block < 16 || info->max_block < info->min_block ||
        info->max_block > CFW_FLAC_MAX_BLOCK)
        return CFW_FLAC_ERR_UNSUPPORTED;
    return 0;
}

int cfw_flac_open(const uint8_t *data, uint32_t size, struct cfw_flac_info *info)
{
    uint32_t at = cfw_flac_id3v2_bytes(data, size);
    if (at > size || size - at < 4 || be(data + at, 4) != CFW_FLAC_MAGIC)
        return CFW_FLAC_ERR_MAGIC;
    at += 4;

    /* STREAMINFO is always the first metadata block. */
    if (size - at < 4 + CFW_FLAC_STREAMINFO_BYTES)
        return CFW_FLAC_ERR_TRUNCATED;
    if ((data[at] & 0x7f) != 0 || be(data + at + 1, 3) != CFW_FLAC_STREAMINFO_BYTES)
        return CFW_FLAC_ERR_STREAMINFO;
    int result = cfw_flac_streaminfo(data + at + 4, info);
    if (result < 0)
        return result;

    /* Skip the remaining metadata blocks up to the one flagged last. */
    int last = data[at] & 0x80;
    at += 4 + CFW_FLAC_STREAMINFO_BYTES;
    while (!last) {
        if (size - at < 4)
            return CFW_FLAC_ERR_TRUNCATED;
        last = data[at] & 0x80;
        uint32_t length = be(data + at + 1, 3);
        if (size - at - 4 < length)
            return CFW_FLAC_ERR_TRUNCATED;
        at += 4 + length;
    }
    return (int)at;
}

static void flac_yield(void)
{
}

int cfw_flac_decode(struct cfw_flac_decoder *decoder, const struct cfw_flac_info *info,
                    const uint8_t *frame, uint32_t size)
{
    /* A frame overwrites the context fields its header carries, so load the
     * stream's STREAMINFO each time. Nothing zeroes a decoder (.high's tail,
     * operator new): decoded[] is set here too. */
    FLACContext *flac = &decoder->flac;
    flac->min_blocksize = (int)info->min_block;
    flac->max_blocksize = (int)info->max_block;
    flac->min_framesize = (int)info->min_frame;
    flac->max_framesize = (int)info->max_frame;
    flac->samplerate = (int)info->rate;
    flac->channels = (int)info->channels;
    flac->bps = (int)info->bps;
    flac->totalsamples = (unsigned long)info->total;
    flac->bitstream_size = flac->bitstream_index = 0;
    for (int ch = 0; ch < MAX_CHANNELS; ch++)
        flac->decoded[ch] = decoder->blocks[ch];
    flac->blocksize = 0;
    /* libffmpegFLAC takes a mutable pointer but only reads the frame. */
    int result = flac_decode_frame(flac, (uint8_t *)frame, (int)size, flac_yield);
    if (result > 0)
        return 0; /* shorter than the smallest frame */
    if (result < 0) {
        flac->blocksize = 0;
        return result;
    }
    uint32_t used = (uint32_t)flac->framesize;
    if (used < 2 || used > size || crc16(frame, used - 2) != be(frame + used - 2, 2)) {
        flac->blocksize = 0;
        return CFW_FLAC_ERR_CRC;
    }
    return (int)used;
}

uint64_t cfw_flac_sample(const struct cfw_flac_decoder *decoder)
{
    return decoder->flac.samplenumber;
}

uint32_t cfw_flac_block(const struct cfw_flac_decoder *decoder)
{
    return (uint32_t)decoder->flac.blocksize;
}

const int32_t *cfw_flac_channel(const struct cfw_flac_decoder *decoder, uint32_t channel)
{
    return decoder->flac.decoded[channel];
}

uint32_t cfw_flac_pcm16(const struct cfw_flac_decoder *decoder, int16_t *out)
{
    const FLACContext *flac = &decoder->flac;
    const int32_t *left = flac->decoded[0];
    const int32_t *right = flac->channels == 1 ? left : flac->decoded[1];
    uint32_t count = (uint32_t)flac->blocksize;
    for (uint32_t i = 0; i < count; i++) {
        *out++ = (int16_t)(left[i] >> (CFW_FLAC_DEPTH - 16));
        *out++ = (int16_t)(right[i] >> (CFW_FLAC_DEPTH - 16));
    }
    return count;
}
