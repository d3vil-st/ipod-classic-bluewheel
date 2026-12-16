/* SPDX-License-Identifier: GPL-3.0-or-later */

/* Clicker tri-state toggle. Replaces Apple's 0x081e21e4 so tapping
 * the Clicker row cycles Off -> Clicker -> Both -> Off instead of the
 * stock Off <-> On flip.
 *
 * From the disassembly of 0x081659bc (chain's vtable[0x68]), the Clicker-key
 * branch reads the cached pref, picks a 4-value state symbol, and
 * masks pref bits 0 and 1 accordingly:
 *   state 0  = Both       pref |= 3            (bits 0 and 1 set)
 *   state 1  = Off        pref &= ~3           (bits cleared)
 *   state 2  = Headphones pref = (pref&~1)|2   (bit 1 only)
 *   state 3  = Clicker    pref = (pref&~2)|1   (bit 0 only, speaker)
 * Then obj[0x42] is set to (pref>>1)&1 (headphone-click gate) and
 * obj[0x43] to pref&1 (piezo gate), and the pref is committed via
 * 0x0805beb4.
 *
 * The dispatcher picks state via its direction arg (*arg4):
 *   if *arg4 == 0x60BF: state = (state+1)&0xff; if (state>1) state=0;
 *   else                 : state = (char)*arg4 + 's';
 * Stock 0x081e21e4 passes r3=0x60BF, so Apple always hits the first
 * branch and can only reach states 0 and 1 (= stock On/Off). We take
 * the direct-set branch by crafting a direction word with low byte
 * (next_state - 's') & 0xff, so the dispatcher writes exactly the
 * state we want. No new audio code: state 3 clears bit 1, which
 * clears obj[0x42], which mutes the SoundEffect gate.
 *
 * CFW Info sentinel: 'T NN p=XXXXXXXX n=XXXXXXXX' where p = state
 * symbol read from chain[0x56] on entry and n = the state symbol
 * we asked the dispatcher to switch to.
 *
 * As a plugin (src/core/plugin.h) it has no page to write to: the same
 * three numbers are its published interface (clicker.h), for a debug
 * sidecar to show. */

#include "clicker.h"
#include "osos.h"
#include "patch.h"
#include "sites.h"


#if defined(CFW_PLUGIN)
#include "plugin.h"

static struct cfw_clicker_state state;

static void cfw_clicker_stamp(char stage, uint32_t cur, uint32_t nxt)
{
    (void)stage;
    state.from = cur;
    state.to = nxt;
}

int cfw_plugin_init(const struct cfw_core_api *api)
{
    api->publish(CFW_PLUGIN_ID, &state);
    return 0;
}
#define cfw_clicker_tap_count state.taps
#else
/* --- diagnostic sentinel (surfaced via Settings -> CFW Info) ------------- */

extern char cfw_x_slot[30];
extern void cfw_x_push_to_bank(void);
static volatile uint32_t cfw_clicker_tap_count;

static inline void write_hex8(char *dst, uint32_t v)
{
    static const char hex[] = "0123456789ABCDEF";
    for (int i = 0; i < 8; i++)
        dst[7 - i] = hex[(v >> (i * 4)) & 0xfu];
}

static void cfw_clicker_stamp(char stage, uint32_t cur, uint32_t nxt)
{
    static const char hex[] = "0123456789ABCDEF";
    for (unsigned i = 0; i < 30u; i++)
        cfw_x_slot[i] = ' ';
    cfw_x_slot[0]  = stage;
    cfw_x_slot[1]  = ' ';
    uint32_t n = cfw_clicker_tap_count;
    cfw_x_slot[2]  = hex[(n >> 4) & 0xf];
    cfw_x_slot[3]  = hex[n & 0xf];
    cfw_x_slot[4]  = ' ';
    cfw_x_slot[5]  = 'p';
    cfw_x_slot[6]  = '=';
    write_hex8(&cfw_x_slot[7], cur);
    cfw_x_slot[15] = ' ';
    cfw_x_slot[16] = 'n';
    cfw_x_slot[17] = '=';
    write_hex8(&cfw_x_slot[18], nxt);
    cfw_x_slot[29] = '\0';
    cfw_x_push_to_bank();
}

/* --- init -- kept as a no-op so settings.c's gated call still links ----- */

void cfw_clicker_init(void) {}
#endif

/* --- hook ---------------------------------------------------------------- */

/* State-symbol values the dispatcher recognises. The letter 's' == 0x73
 * is Apple's bias; (char)dir_byte + 's' == state_sym.
 *
 * Apple's compiled OSOS ships the state 2 and state 3 pref-mask code
 * swapped relative to the label table (state 3 writes pref bit 0 but
 * state 3's label slot is "Headphones"). We patch the dispatcher and
 * the sync function (see PATCH_WORD records at the end of this file)
 * so the audio bits line up with the label: state 2 → pref bit 0
 * (piezo, "Speaker" label), state 3 → pref bit 1 (headphone click,
 * "Headphones" label). With the patch applied, the constants here
 * match the audio semantics the labels suggest. */
#define CLK_STATE_BOTH    0u
#define CLK_STATE_OFF     1u
#define CLK_STATE_CLICKER 2u  /* post-patch: piezo-only (pref bit 0) */
#define CLK_STATE_HP      3u  /* post-patch: headphones click (pref bit 1) */

/* dir byte that makes 0x081659bc land on the given state_sym via
 * the direct-set branch. (state - 's') truncated to 8 bits. */
static inline uint8_t clk_dir_byte_for(uint32_t state)
{
    return (uint8_t)((int32_t)state - 0x73);
}

/* 4-mode cycle: Off -> Clicker -> Headphones -> Both -> Off.
 *   state 1 (Off)        : pref bits 00  silent
 *   state 3 (Clicker)    : pref bits 01  piezo only
 *   state 2 (Headphones) : pref bits 10  audio-side click only
 *   state 0 (Both)       : pref bits 11  piezo + audio
 * Unexpected values normalise to Clicker so the first tap produces
 * sound. */
static inline uint32_t clk_next_state(uint32_t cur)
{
    switch (cur) {
    case CLK_STATE_OFF:     return CLK_STATE_CLICKER;
    case CLK_STATE_CLICKER: return CLK_STATE_HP;
    case CLK_STATE_HP:      return CLK_STATE_BOTH;
    case CLK_STATE_BOTH:    return CLK_STATE_OFF;
    default:                return CLK_STATE_CLICKER;
    }
}

/* Replaces 0x081e21e4 via PATCH_JUMP. */
PATCH_ARM void cfw_clicker_toggle_hook(void *controller)
{
    cfw_clicker_tap_count++;

    uint8_t *obj = (uint8_t *)controller;
    void *chain = *(void **)(obj + 0x378);         /* controller[0xDE] */
    uint32_t cur_state = 0xFFu;
    if (chain)
        cur_state = ((uint8_t *)chain)[OSOS_CHAIN_STATE_SYM];
    uint32_t nxt_state = clk_next_state(cur_state);

    /* Build the 4-byte direction word the dispatcher reads via
     * *arg4. Only the low byte matters for the direct-set path;
     * the upper 24 bits can be anything that is NOT the increment
     * sentinel 0x60BF. We use 0 for clarity. */
    uint32_t dir = (uint32_t)clk_dir_byte_for(nxt_state);

    cfw_clicker_stamp('T', cur_state, nxt_state);

    if (chain) {
        typedef int (*disp_fn)(void *, uint32_t, uint32_t, uint32_t *, uint32_t);
        ((disp_fn)OSOS_PREF_DISPATCH)(chain,
                                      OSOS_CLICKER_PREF_BANK,
                                      OSOS_CLICKER_PREF_KEY,
                                      &dir,
                                      0u);
    }

    /* Mirror stock 0x081e21e4's tail-call to ShowSetting so Apple's
     * TC observers refresh the row rendering. */
    typedef void (*show_fn)(void *);
    ((show_fn)OSOS_CLICKER_SHOW)(controller);
}

PATCH_JUMP(OSOS_CLICKER_TOGGLE_ENTRY,
           OSOS_CLICKER_TOGGLE_ENTRY_WORD0,
           OSOS_CLICKER_TOGGLE_ENTRY_WORD1,
           cfw_clicker_toggle_hook);

/* Swap the state-2 and state-3 pref-mask instructions inside the
 * dispatcher (0x081659bc on 2.0.4) so state 2 writes pref bit 0 (piezo) and state 3
 * writes pref bit 1 (headphones click). Four one-word patches:
 *   state 2: bic r0,r0,#1 / orr r0,r0,#2  →  bic r0,r0,#2 / orr r0,r0,#1
 *   state 3: bic r0,r0,#2 / orr r0,r0,#1  →  bic r0,r0,#1 / orr r0,r0,#2 */
PATCH_WORD(OSOS_CLICKER_STATE2_BIC, 0x03C00001u, 0x03C00002u);
PATCH_WORD(OSOS_CLICKER_STATE2_ORR, 0x03800002u, 0x03800001u);
PATCH_WORD(OSOS_CLICKER_STATE3_BIC, 0x03C00002u, 0x03C00001u);
PATCH_WORD(OSOS_CLICKER_STATE3_ORR, 0x03800001u, 0x03800002u);

/* Swap the sync function's state_sym assignment (0x08167d94 on
 * 2.0.4) so pref bit 0 (piezo) maps to state 2 (="Speaker" label slot) and
 * pref bit 1 (HP) maps to state 3 (="Headphones" label slot). Two
 * one-word patches on the moveq immediates. */
PATCH_WORD(OSOS_CLICKER_SYNC_STATE2, 0x03A00002u, 0x03A00003u);
PATCH_WORD(OSOS_CLICKER_SYNC_STATE3, 0x03A00003u, 0x03A00002u);

