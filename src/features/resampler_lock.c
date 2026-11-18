/* SPDX-License-Identifier: GPL-3.0-or-later */

/* Force the OSOS audio pipeline to resample every track to 44.1 kHz
 * via three one-word patches inside 0x0818c530 (music channel
 * track-bind setter). The function's prologue and the drain-and-bind
 * machinery around the patch sites run byte-identical to pristine
 * firmware; the only change is that
 *
 *   1) BL at 0x0818c5c0 -> cfw_resampler_shim forces the output arg
 *      of Audio_SetResamplerRateRatio to 44100 so the resampler step
 *      at conv[+0x28] is computed as source/44100 * 65536;
 *   2) BL at 0x0818c5ec (trailing 0x081dc2f4 restart check) is
 *      either NOP'd (standalone) or redirected to a BT-gated shim
 *      that skips 0x081dc2f4 only while BT is streaming, so the
 *      spurious source!=output DMA restart cannot fire and click;
 *   3) codec class vtable[+0xC] at 0x089cd964 -> cfw_codec_rate_shim
 *      catches stock's codec clock programming path (the only word
 *      reference to 0x080a7838 anywhere in the image) and forces
 *      the clock to 44.1 kHz, inheriting whatever soft-mute/drain
 *      code the stock audio engine wraps around that call.
 *
 * Build-time feature switches:
 *
 *   CFW_FEATURE_RESAMPLER_LOCK            Compile the three shims and
 *                                         install all three patches.
 *   CFW_FEATURE_RESAMPLER_LOCK_BT_GATED   Make the shims a no-op (pass
 *                                         through stock behaviour)
 *                                         unless cfw_bt_output_active()
 *                                         returns 1 (via the CFW_EXTRA
 *                                         ABI when CFW_LOAD_EXTRA is
 *                                         set), and replace the
 *                                         0x081dc2f4 NOP with a BL
 *                                         to a conditional shim. */

#include "resampler_lock.h"
#include "patch.h"
#include "bindings.h"
#include "sites.h"

#if defined(CFW_FEATURE_RESAMPLER_LOCK)

#if defined(CFW_FEATURE_RESAMPLER_LOCK_BT_GATED)
#if defined(CFW_LOAD_EXTRA)
#include "extra_abi.h"
#else
#include "bt.h"
#endif
#endif

/* Forced output rate. All affected tracks get resampled to this.
 * 44.1 kHz is the iPod library's natural rate; CD-sourced content
 * passes through at step = 65536 (bit-perfect). */
#define CFW_FORCED_OUTPUT_RATE 44100u

typedef void (*resampler_ratio_fn)(void *conv, uint32_t src, uint32_t out);
typedef void (*resampler_restart_fn)(void *conv);
typedef uint32_t (*codec_set_rate_fn)(uint32_t *rate_slot);

/* Predicate -- 1 iff the lock should force 44.1 kHz output right now.
 * Standalone profile: always on. BT-gated profile: on only while audio
 * goes to the BT1036 over I2S (cfw_bt_output_active). In coreextra
 * bt.c lives in CFW_EXTRA.BIN, so the predicate comes through the ABI
 * struct; until CFW_EXTRA has published it the lock stays off. */
static inline int cfw_resampler_lock_active(void)
{
#if defined(CFW_FEATURE_RESAMPLER_LOCK_BT_GATED) && defined(CFW_LOAD_EXTRA)
    const volatile struct cfw_extra_abi *abi =
        (const volatile struct cfw_extra_abi *)CFW_EXTRA_ABI_RAM_ADDR;
    return abi->magic == CFW_EXTRA_ABI_MAGIC && abi->bt_output_active
        && abi->bt_output_active();
#elif defined(CFW_FEATURE_RESAMPLER_LOCK_BT_GATED)
    return cfw_bt_output_active();
#else
    return 1;
#endif
}

/* ------------------------------------------------------------------ */
/* Shim 1: BL redirect at 0x0818c530+0x90                           */
/* ------------------------------------------------------------------ */

/* The stock BL at OSOS_AUDIO_RESAMPLER_RATIO_CALL lands here instead
 * of Audio_SetResamplerRateRatio. When the lock is active, we call
 * the real function with output forced to 44100; otherwise we pass
 * output through unchanged so playback is bit-identical to stock.
 *
 * conv[+0xC] (source) is NOT overwritten after the call. An earlier
 * design did ("the lie") to prevent the 0x081dc2f4 restart
 * cascade; it worked for the click but turned the IRAM resampler
 * into an identity transform (apparently the IRAM path recomputes
 * step from conv[+0xC]/conv[+0x10] rather than trusting the
 * pre-computed step at conv[+0x28]), so 48 kHz source got played
 * at the 44.1 kHz codec clock as pitch-down by ~8.8 %. We skip the
 * tail call instead -- see shim 2. */
PATCH_ARM void cfw_resampler_shim(void *conv, uint32_t source,
                                  uint32_t output)
{
    uint32_t forced_output =
        cfw_resampler_lock_active() ? CFW_FORCED_OUTPUT_RATE : output;
    resampler_ratio_fn ratio =
        (resampler_ratio_fn)OSOS_AUDIO_SET_RESAMPLER_RATIO;
    ratio(conv, source, forced_output);
}

PATCH_CALL(OSOS_AUDIO_RESAMPLER_RATIO_CALL,
           OSOS_AUDIO_SET_RESAMPLER_RATIO,
           cfw_resampler_shim);

/* ------------------------------------------------------------------ */
/* Shim 2: trailing 0x081dc2f4 BL                                   */
/* ------------------------------------------------------------------ */

/* 0x081dc2f4 compares conv[+0xC] (source) vs conv[+0x10] (= 44100
 * when we locked) and tail-calls vt[+8](conv, !equal). On a non-44.1
 * track that compare always fails and the restart would click on
 * every bind. The earlier vt[+8] call in the same function (at
 * 0x0818c5b0) still fires with stock-identical restart flag and is
 * clickless by pristine iPod's own precedent. */

#if defined(CFW_FEATURE_RESAMPLER_LOCK_BT_GATED)

/* BT-gated build: redirect the BL to our shim. The shim skips
 * 0x081dc2f4 only while the lock is active; otherwise it
 * tail-calls the real function so stock behaviour is preserved
 * when BT isn't streaming. */
PATCH_ARM void cfw_resampler_restart_shim(void *conv)
{
    if (cfw_resampler_lock_active())
        return;
    resampler_restart_fn real_restart =
        (resampler_restart_fn)OSOS_AUDIO_RESAMPLER_RESTART;
    real_restart(conv);
}

PATCH_CALL(OSOS_AUDIO_RESAMPLER_RESTART_CALL,
           OSOS_AUDIO_RESAMPLER_RESTART,
           cfw_resampler_restart_shim);

#else

/* Standalone build: the lock is always active, so 0x081dc2f4 is
 * never useful to call -- NOP it out. */
PATCH_WORD(OSOS_AUDIO_RESAMPLER_RESTART_CALL,
           OSOS_AUDIO_RESAMPLER_RESTART_BL,
           OSOS_ARM_NOP);

#endif

/* ------------------------------------------------------------------ */
/* Shim 3: codec class vtable override for set_rate                   */
/* ------------------------------------------------------------------ */

/* Every stock rate-change path reaches 0x080a7838 through this one
 * vtable slot (exhaustive scan confirmed the slot word 0x089cd964 is
 * the only reference anywhere in the image). The shim forces 44100
 * into the caller's rate variable while the lock is active, so
 * stock's surrounding soft-mute / drain code stays intact and the
 * final clock programming always lands on 44.1 kHz. When the lock
 * is inactive we pass the pointer through untouched and the codec
 * clock programs to whatever stock asked for. */
PATCH_ARM uint32_t cfw_codec_rate_shim(uint32_t *rate_ptr)
{
    if (rate_ptr && cfw_resampler_lock_active())
        *rate_ptr = CFW_FORCED_OUTPUT_RATE;
    codec_set_rate_fn real_set_rate =
        (codec_set_rate_fn)OSOS_AUDIO_CODEC_SET_RATE;
    return real_set_rate(rate_ptr);
}

PATCH_POINTER(OSOS_AUDIO_CODEC_SET_RATE_SLOT,
              OSOS_AUDIO_CODEC_SET_RATE,
              cfw_codec_rate_shim);

/* ------------------------------------------------------------------ */
/* Stub so other translation units that still include                 */
/* resampler_lock.h link without changes. Not referenced by the       */
/* surgical patches above.                                            */
/* ------------------------------------------------------------------ */

int cfw_resampler_lock_hook(void *ctx, uint32_t fs, uint32_t bits,
                            uint32_t ch, uint32_t flag)
{
    (void)ctx;
    (void)fs;
    (void)bits;
    (void)ch;
    (void)flag;
    return 0;
}

#else

int cfw_resampler_lock_hook(void *ctx, uint32_t fs, uint32_t bits,
                            uint32_t ch, uint32_t flag)
{
    (void)ctx;
    (void)fs;
    (void)bits;
    (void)ch;
    (void)flag;
    return 0;
}

#endif
