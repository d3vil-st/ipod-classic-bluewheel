/* SPDX-License-Identifier: GPL-3.0-or-later */
/* FLAC decoding on top of Rockbox's libffmpegFLAC (src/flac/ffmpeg/,
 * LGPL-2.1+). A cfw_flac_decoder holds libffmpegFLAC's context and the decoded
 * block (cfw_flac_decoder_bytes(), ~130 KB); streams that can decode at the
 * same time need one each (OSOS's two track loaders run on separate tasks).
 *
 * Subset streams only: up to 48 kHz, 4..24 bits, 1..7 channels (3..7 are
 * downmixed to stereo), blocks up to 4608 samples. */
#ifndef CFW_FLAC_H
#define CFW_FLAC_H

#include <stdint.h>

#define CFW_FLAC_MAX_RATE     48000u
#define CFW_FLAC_MAX_CHANNELS 7u
#define CFW_FLAC_MAX_BLOCK    4608u
/* Decoded samples are left-aligned to this many bits (sign included). */
#define CFW_FLAC_DEPTH        29
#define CFW_FLAC_MAGIC        0x664c6143u /* "fLaC", big-endian */
#define CFW_FLAC_STREAMINFO_BYTES 34u

enum {
    CFW_FLAC_ERR_MAGIC = -1,       /* no "fLaC" (after an optional ID3v2 tag) */
    CFW_FLAC_ERR_STREAMINFO = -2,  /* first metadata block is not STREAMINFO */
    CFW_FLAC_ERR_UNSUPPORTED = -3, /* outside the limits above */
    CFW_FLAC_ERR_TRUNCATED = -4,   /* metadata runs past the buffer */
    CFW_FLAC_ERR_CRC = -5,         /* cfw_flac_decode: frame CRC-16 mismatch */
};

struct cfw_flac_info {
    uint32_t min_block;   /* samples */
    uint32_t min_frame;   /* bytes, 0 if unknown */
    uint32_t rate;
    uint32_t channels;    /* in the stream; decoded output is 1 or 2 */
    uint32_t bps;
    uint32_t max_block;   /* samples */
    uint32_t max_frame;   /* bytes, 0 if the encoder did not record it */
    uint64_t total;       /* samples per channel, 0 if unknown */
    uint8_t md5[16];      /* of the unencoded samples, all zero if unknown */
};

/* Bytes of an ID3v2 tag at data[0] (some taggers put one before "fLaC"), or 0. */
uint32_t cfw_flac_id3v2_bytes(const uint8_t *data, uint32_t size);

/* Parse a STREAMINFO block body. 0, or CFW_FLAC_ERR_UNSUPPORTED. */
int cfw_flac_streaminfo(const uint8_t si[CFW_FLAC_STREAMINFO_BYTES], struct cfw_flac_info *info);

/* Parse a whole header held in data[0..size). Returns the offset of the first
 * frame, or a CFW_FLAC_ERR_*. */
int cfw_flac_open(const uint8_t *data, uint32_t size, struct cfw_flac_info *info);

struct cfw_flac_decoder;
uint32_t cfw_flac_decoder_bytes(void);

/* Decode the frame at frame[0..size) (from its sync code; size may run past
 * it) of the stream `info` describes. Returns the bytes it used, 0 if size is
 * too short to hold a frame, or a negative libffmpegFLAC error. */
int cfw_flac_decode(struct cfw_flac_decoder *decoder, const struct cfw_flac_info *info,
                    const uint8_t *frame, uint32_t size);

/* Number of the first sample of the last decoded frame. */
uint64_t cfw_flac_sample(const struct cfw_flac_decoder *decoder);

/* The last decoded frame: samples per channel, and the channels, CFW_FLAC_DEPTH
 * bits left-aligned. For 1..2-channel streams these are the stream's own
 * channels; 3..7 channels arrive downmixed to channels 0 and 1. */
uint32_t cfw_flac_block(const struct cfw_flac_decoder *decoder);
const int32_t *cfw_flac_channel(const struct cfw_flac_decoder *decoder, uint32_t channel);

/* The last decoded frame as interleaved 16-bit stereo (mono is duplicated).
 * out holds 2 * cfw_flac_block() samples. Returns cfw_flac_block(). */
uint32_t cfw_flac_pcm16(const struct cfw_flac_decoder *decoder, int16_t *out);

#endif
