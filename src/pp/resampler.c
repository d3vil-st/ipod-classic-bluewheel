/* SPDX-License-Identifier: GPL-3.0-or-later */
/* The resampler lock on 1.3: the output
 * held at 44.1 kHz and OSOS's own resampler converting each track to it,
 * always (`resampler`) or while a Bluetooth link takes the I2S output
 * (`bt`, CFW_FEATURE_RESAMPLER_LOCK_BT_GATED), as the Classic's
 * src/features/resampler_lock.c.
 *
 * AudioEngine_RunDecoder runs on the COP: at a track of a new rate it asks
 * the mixer for the rate and gives the resampler {track rate, the rate the
 * codec took}; at a track of the same rate it asks the mixer again and keeps
 * the resampler as it is. So the lock asks for 44100 in both, and a change
 * of the gate makes the next track a new rate (the last rate loaded as -1),
 * so the resampler is set again. A 44.1 kHz track passes through as stock.
 *
 * The gate is a byte the Bluetooth worker writes (CPU) and these read (COP),
 * both through the uncached view (OSOS_UNCACHED). In the payload. */

#include "pp.h"
#include "sites.h"

enum { LOCKED_RATE = 44100 };

#define UNCACHED_BYTE(variable) (*(volatile uint8_t *)((uintptr_t)&(variable) | OSOS_UNCACHED))

/* Both only through the uncached view, on a cache line of their own: a
 * line shared with what a core writes through its cache could be written
 * back over them. */
struct cfw_rate_gate {
    uint8_t lock;  /* the worker's gate (osos.h osos_output_lock) */
    uint8_t bound; /* the lock at the last new-rate bind */
    uint8_t unused[30];
} __attribute__((aligned(32)));
volatile struct cfw_rate_gate cfw_rate_gate;
#define cfw_rate_lock cfw_rate_gate.lock
#define cfw_rate_bound cfw_rate_gate.bound

static int locked(void)
{
#if defined(CFW_FEATURE_RESAMPLER_LOCK_BT_GATED)
    return UNCACHED_BYTE(cfw_rate_lock) != 0;
#else
    return 1;
#endif
}

typedef int (*set_rate_fn)(void *mixer, int rate);

PATCH_ARM int cfw_rate_new(void *mixer, int rate)
{
    int on = locked();
    UNCACHED_BYTE(cfw_rate_bound) = (uint8_t)on;
    return OSOS_CALL(OSOS_MIXER_SET_OUTPUT_RATE, set_rate_fn)(mixer, on ? LOCKED_RATE : rate);
}

PATCH_ARM int cfw_rate_same(void *mixer, int rate)
{
    /* As the resampler was set at the last new rate. */
    return OSOS_CALL(OSOS_MIXER_SET_OUTPUT_RATE, set_rate_fn)(
        mixer, UNCACHED_BYTE(cfw_rate_bound) ? LOCKED_RATE : rate);
}

/* --- the linear mode, a chunk at a time --------------------------------- */

/* OSOS's linear mode converts one block (640 -> 588 frames for 48 -> 44.1
 * kHz) of the decoder's chunk (ALAC: 4096 frames) and the engine plays the
 * whole chunk's length: wrong speed, gaps and noise (device, 2026-11-16).
 * This converts the chunk: its M frames to the N the engine plays, as the
 * engine reckons N, linearly between the frames around each output's place
 * (one frame late: the chunk's last frame is the next chunk's first
 * neighbour), in place (forwards when N <= M, backwards when N > M, so no
 * frame is read after it was written), in integers. 16-bit samples; the
 * other modes and sizes stay Apple's. COP. */
enum { MAX_CHANNELS = 2 };

static int16_t last_frame[MAX_CHANNELS]; /* the previous chunk's last frame (COP) */

typedef uint32_t (*float_from_int_fn)(int);
typedef uint32_t (*float_op_fn)(uint32_t, uint32_t);
typedef int (*float_to_int_fn)(uint32_t);

static uint32_t played_bytes(const char *src, uint32_t bytes, uint32_t frame)
{
    uint32_t block_in = *(const uint32_t *)(src + OSOS_SRC_BLOCK_IN);
    uint32_t block_out = *(const uint32_t *)(src + OSOS_SRC_BLOCK_OUT);
    if (bytes / frame == block_in)
        return block_out * frame;
    uint32_t in = OSOS_CALL(OSOS_FLOAT_FROM_INT, float_from_int_fn)((int)block_in);
    uint32_t out = OSOS_CALL(OSOS_FLOAT_FROM_INT, float_from_int_fn)((int)block_out);
    uint32_t ratio = OSOS_CALL(OSOS_FLOAT_DIV, float_op_fn)(out, in);
    uint32_t length = OSOS_CALL(OSOS_FLOAT_MUL, float_op_fn)(
        OSOS_CALL(OSOS_FLOAT_FROM_INT, float_from_int_fn)((int)bytes), ratio);
    return (uint32_t)OSOS_CALL(OSOS_FLOAT_TO_INT, float_to_int_fn)(length);
}

static void convert(const int16_t *in, int16_t *out, uint32_t m, uint32_t n, uint32_t channels)
{
    uint32_t step = (m << 16) / n; /* input frames per output frame, Q16 */
    int16_t next_last[MAX_CHANNELS], saved[MAX_CHANNELS];
    for (uint32_t c = 0; c < channels; c++)
        next_last[c] = in[(m - 1) * channels + c];
    int forwards = n <= m;
    for (uint32_t i = 0; i < n; i++) {
        uint32_t j = forwards ? i : n - 1 - i;
        int32_t place = (int32_t)(j * step) - 0x10000; /* one frame late */
        int32_t k = place >> 16;                        /* -1 .. m - 2 */
        int32_t weight = (place & 0xffff) >> 1;         /* Q15 */
        for (uint32_t c = 0; c < channels; c++) {
            /* Forwards, frame j - 1 is already written: its input is saved. */
            int32_t a = k < 0                                     ? last_frame[c]
                      : forwards && j > 0 && (uint32_t)k == j - 1 ? saved[c]
                                                                  : in[(uint32_t)k * channels + c];
            int32_t b = forwards && j > 0 && (uint32_t)(k + 1) == j - 1 ? saved[c]
                                                                        : in[(uint32_t)(k + 1) * channels + c];
            int16_t keep = in[j * channels + c];
            out[j * channels + c] = (int16_t)(a + (((b - a) * weight) >> 15));
            saved[c] = keep;
        }
    }
    for (uint32_t c = 0; c < channels; c++)
        last_frame[c] = next_last[c];
}

typedef int (*process_fn)(void *, const void *, void *, uint32_t);

PATCH_ARM int cfw_src_process(void *object, const void *in, void *out, uint32_t bytes)
{
    const char *src = object;
    uint32_t channels = *(const uint32_t *)(src + OSOS_SRC_CHANNELS);
    uint32_t sample = *(const uint32_t *)(src + OSOS_SRC_SAMPLE_BYTES);
    uint32_t frame = channels * sample;
    if (*(const uint8_t *)(src + OSOS_SRC_MODE) != OSOS_SRC_MODE_LINEAR || sample != 2 ||
        !channels || channels > MAX_CHANNELS || bytes < frame)
        return OSOS_CALL(OSOS_SRC_PROCESS, process_fn)(object, in, out, bytes);
    uint32_t m = bytes / frame, n = played_bytes(src, bytes, frame) / frame;
    if (n)
        convert(in, out, m, n, channels);
    return 0;
}

PATCH_POINTER(OSOS_SRC_PROCESS_SLOT, OSOS_SRC_PROCESS, cfw_src_process);

PATCH_CALL(OSOS_RATE_NEW_CALL, OSOS_MIXER_SET_OUTPUT_RATE, cfw_rate_new);
PATCH_CALL(OSOS_RATE_SAME_CALL, OSOS_MIXER_SET_OUTPUT_RATE, cfw_rate_same);

#if defined(CFW_FEATURE_RESAMPLER_LOCK_BT_GATED)
/* Branched to in place of `ldr r1, [fp, #8]` (PATCH_BRANCH writes a `b`):
 * the last source rate, or -1 when the gate changed since the resampler was
 * set (a new rate then); back to the next instruction. Keeps every register
 * but r1. */
__attribute__((naked, target("arm"))) void cfw_rate_last(void)
{
    __asm__ volatile(
        "ldr r1, [fp, #8]\n"
        "push {r0, r2}\n"
        "ldr r0, =cfw_rate_gate + %c0\n"
        "ldrb r2, [r0, #1]\n"
        "ldrb r0, [r0]\n"
        "cmp r0, r2\n"
        "mvnne r1, #0\n"
        "pop {r0, r2}\n"
        "ldr pc, =%c1\n"
        ".ltorg\n" ::"i"(OSOS_UNCACHED), "i"(OSOS_RATE_LAST_LOAD + 4));
}

PATCH_BRANCH(OSOS_RATE_LAST_LOAD, OSOS_RATE_LAST_LOAD_STOCK, cfw_rate_last);
#endif
