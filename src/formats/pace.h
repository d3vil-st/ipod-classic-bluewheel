/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Additional formats: what the DSP decodes in time. OSOS 1.1.2 clocks it at 27 MHz (SM1 /4 after clock 2's /2);
 * for a track that needs more, formats.c raises it while that track plays - where the
 * firmware has OSOS's power boost bound (SM1_FAST) - to one of two speeds, the lower that does:
 *   SPEED_36: SM1 /3, 36 MHz;
 *   SPEED_54: SM1 /2, 54 MHz - the divider 2.0.4 and 2.0.5 themselves set at their top power levels on the same board.
 * The hook raises the clock only for:
 *   - an Opus stream above OPUS_RATE_27 (176 kb/s) on average (its source marks every packet with the speed: SM1OPUS_SPEED);
 *   - a FLAC frame whose predictor costs more than FLAC_PACE_27 at its rate (flac_frame_speed): from then on, the
 *     rest of the track at the highest speed one of its frames needed.
 * Vorbis is in time at 27 MHz (q10: ~60 %). The sources refuse what is too slow even at the highest speed. */
#ifndef CFW_FORMATS_PACE_H
#define CFW_FORMATS_PACE_H
#include <stdint.h>

#if defined(OSOS_POWER_BOOST) || defined(CFW_HOST_SM1_FAST)
#define SM1_FAST 1
#else
#define SM1_FAST 0
#endif

enum { SPEED_27 = 0, SPEED_36 = 1, SPEED_54 = 2 };

/* --- Opus: bits a second on average (the DSP's time grows with a frame's bytes). At 27 MHz 192 kb/s CBR takes ~97 %
 * of real time on the device (the program since its cache tables went to X: +2.5 % parse), too close: 27 MHz up
 * to 176 kb/s; 36 MHz takes a quarter off, so 320 kb/s lands near 90 %; 54 MHz halves it, which keeps pace with the
 * largest frame (1,275 bytes, 510 kb/s) at ~77 %: no stream of 20 ms frames is too fast then (OPUS_RATE_54 is
 * above any, Ogg pages counted). */
#define OPUS_RATE_27  176000u
#define OPUS_RATE_36  320000u
#define OPUS_RATE_54  600000u
#define OPUS_MAX_RATE (SM1_FAST ? OPUS_RATE_54 : OPUS_RATE_27)

static inline uint32_t opus_speed(uint64_t bits, uint64_t samples_at_48k)
{
    /* bits x 48,000 against rate x samples: bits a second without a division */
    if (!SM1_FAST || bits * 48000u <= (uint64_t)OPUS_RATE_27 * samples_at_48k)
        return SPEED_27;
    return bits * 48000u <= (uint64_t)OPUS_RATE_36 * samples_at_48k ? SPEED_36 : SPEED_54;
}

/* --- FLAC: the program's time for 4,096 samples of a stereo frame at 27 MHz, in 0.1 ms (toolkit/sm1's simulator), by
 * the predictor's order: up to 12 the taps are straight-line code and every rate is in time; above it they are a
 * loop of tap pairs, dearer for samples of more than 16 bits (24-bit ones take the joint pass's wide sums). Mono
 * costs half as much, which is in time at any order. Neither depends on the block size. */
static inline uint32_t flac_stereo_cost(uint32_t order, uint32_t bps)
{
    if (order <= 12)
        return 0;
    return bps > 16 ? 610u + 27u * (order - 13u) : 448u + 18u * (order - 13u);
}

/* At most 90 % of real time (the device runs ~6 % behind the simulator): cost x rate <= 0.9 x 4,096 x 10,000; at
 * 36 MHz the same instructions take 27 / 36 of the time, at 54 MHz half. At 54 MHz every order fits (24 bits, 48 kHz,
 * order 32: ~66 %). */
#define FLAC_PACE_27 36864000u
#define FLAC_PACE_36 49152000u
#define FLAC_PACE_54 73728000u
#define FLAC_PACE    (SM1_FAST ? FLAC_PACE_54 : FLAC_PACE_27)

static inline uint32_t flac_speed(uint32_t cost_x_rate)
{
    return cost_x_rate <= FLAC_PACE_27 ? SPEED_27 : cost_x_rate <= FLAC_PACE_36 ? SPEED_36 : SPEED_54;
}

/* The speed this FLAC frame (p[0..bytes), as the source hands it on) needs (SPEED_27: OSOS's). Its header's channels, sample
 * size and rate, and the order in its first subframe's header (the byte after the frame header: 0, the type in six
 * bits - 32 + order - 1 for LPC - and the wasted-bits flag), as the source's open looks at it. A size or rate the
 * header leaves to STREAMINFO is taken as the dearest the source opens (24 bits, 48 kHz). */
static inline uint32_t flac_frame_speed(const uint8_t *p, uint32_t bytes)
{
    static const uint32_t rates[12] = { 48000, 88200, 176400, 192000, 8000, 16000, 22050, 24000, 32000, 44100, 48000,
                                        96000 };
    static const uint8_t sizes[8] = { 24, 8, 12, 24, 16, 20, 24, 32 };
    if (bytes < 8 || p[0] != 0xff || (p[1] & 0xfe) != 0xf8)
        return SPEED_27;
    uint32_t block_code = p[2] >> 4, rate_code = p[2] & 0xf, channels = p[3] >> 4, bps = sizes[(p[3] >> 1) & 7];
    if (channels != 1 && (channels < 8 || channels > 10))
        return SPEED_27;                          /* mono (more than two channels do not open) */
    uint32_t extra = 0;
    while (extra < 8 && (p[4] & (0x80u >> extra)))
        extra++;
    uint32_t at = 4 + (extra ? extra : 1);        /* the frame's number, UTF-8 coded */
    at += block_code == 6 ? 1 : block_code == 7 ? 2 : 0;
    uint32_t rate = rate_code < 12 ? rates[rate_code] : 0;
    if (rate_code >= 12 && rate_code <= 14 && at + 1 < bytes) {
        uint32_t value = rate_code == 12 ? p[at] : (uint32_t)p[at] << 8 | p[at + 1];
        rate = rate_code == 12 ? value * 1000u : rate_code == 14 ? value * 10u : value;
        at += rate_code == 12 ? 1 : 2;
    }
    at += 1;                                      /* the header's CRC-8 */
    if (at >= bytes)
        return SPEED_27;
    uint32_t type = (uint32_t)(p[at] >> 1) & 0x3fu;
    return type >= 32 ? flac_speed(flac_stereo_cost(type - 31u, bps) * rate) : SPEED_27;
}

#endif
