/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Additional formats on the iPod classic: FLAC, Ogg Opus and Ogg Vorbis tracks, decoded by programs of ours on the
 * audio DSP (the processor that runs Apple's own codecs).
 *
 * OSOS plays a compressed track by handing each of its packets to the DSP driver's one entry, which sets the DSP up
 * for a track's first packet (memory map, Apple's program for the codec, its tables) and then queues the packet and
 * starts the DSP. Our audio sources (source_flac.c, source_ogg.c) describe their tracks as AAC, so the driver takes
 * that path; this file sits on three of its steps:
 *   - the entry (cfw_formats_submit_entry): which program a track runs is read off its first packet; every packet
 *     is put into the DSP's memory for the program;
 *   - the load of Apple's AAC program (cfw_formats_load_main): our program's words go over it, with its tables;
 *   - the memory map (cfw_formats_set_memmap): our programs use more of the DSP's data memory than the AAC map gives.
 * and on the write of the decoded sound into the mixer's ring (cfw_formats_ring_write), for a start without a
 * dropout (reserve.h).
 * A track that is not ours is not touched.
 *
 * The programs (made by their generators in toolkit/sm1 when the firmware is built) decode on their own: FLAC
 * frames from the DSP's input, CELT frames of Opus and Vorbis packets from its data memory, where the ARM puts them.
 * The ARM's only part is Vorbis's setup table, which it makes of the stream's headers (vorbis_setup.c).
 *
 * A track that the DSP decodes in time only above OSOS's 27 MHz (pace.h: Opus above 176 kb/s, FLAC frames of a high
 * predictor order) gets 36 or 54 MHz before each of its packets (clock_fast); the next packet of any other track
 * puts OSOS's divider back. */
#include <stddef.h>
#include <stdint.h>
#include "bindings.h"
#include "sites.h"
#if defined(OSOS_SM1_SUBMIT) && defined(OSOS_SM1_MEMMAP_CALL) && defined(OSOS_SM1_LOAD_AAC_MAIN_CALL)
#include "osos.h"
#include "patch.h"
#include "formats.h"
#include "gapless.h"
#include "reserve.h"
#include "source_ogg.h"
#include "opus_layout.h"
#include "vorbis_layout.h"
#include "vorbis_setup.h"
#include "pace.h"

#define ARM_CODE __attribute__((target("arm"), noinline))
#define STRINGIFY_(x) #x
#define STRINGIFY(x) STRINGIFY_(x)

/* The DSP's memories as the ARM sees them: 128 KiB at IRAM1 - four program banks of 16 KiB, then the data memory
 * as 24-bit words (X, four bytes each) and as halfwords (Y). */
#define DSP_MEMORY        0x22020000u
#define DSP_MEMORY_BYTES  0x20000u
#define DSP_X             ((volatile unsigned *)(DSP_MEMORY + 0x10000u))
#define DSP_Y             ((volatile unsigned short *)(DSP_MEMORY + 0x18000u))
#define PROGRAM_WORDS     0x4000u
#define MAP_WORDS         72u          /* the driver's memory map: 18 entries of {flags, base, first page, last page} */
#define CONTINUE_ENTRY    4u           /* a program's second entry, in words: a start without new input */
#define MAGIC_FLAC        0x44314d53u  /* the program images: 'SM1D' {magic, words} program */
#define MAGIC_VORBIS      0x56314d53u  /* 'SM1V' {magic, words, Y units, 0} program, Y blocks */
/* the Opus image is SM1P_MAGIC: {magic, words, Y units, X units} program, Y blocks, X blocks */
#define LIVE              0x666d7473u

typedef uint32_t (*fn0)(void);
typedef uint32_t (*fn2)(uint32_t, uint32_t);
typedef uint32_t (*fn3)(uint32_t, uint32_t, uint32_t);
typedef uint32_t (*fn4)(uint32_t, uint32_t, uint32_t, uint32_t);

enum { NONE = 0, FLAC = 1, OPUS = 2, VORBIS = 3 };
struct program {
    const uint32_t *words;
    uint32_t count;
    const uint16_t *y;                /* Y blocks: {address, count, halfwords} ..., a zero count ends them */
    uint32_t y_units;
    const uint32_t *x;                /* X blocks: {address, count, words} ... */
    uint32_t x_units;
};

/* (The high section's BSS is not zeroed when the firmware starts: cfw_formats_boot clears it.) */
static struct {
    uint32_t live;
    struct program programs[4];       /* by kind */
    uint32_t kind;                    /* the program of the track the DSP is set up for (NONE: not ours) */
    uint32_t loaded;                  /* that program is in the DSP's memory */
    uint32_t base;                    /* where it starts */
    uint32_t turn;                    /* Opus, Vorbis: the output buffer the next packet fills (0, 1) */
    uint32_t fresh;                   /* Vorbis: the next packet follows no other */
    uint32_t waiting;                 /* Opus, Vorbis: a set-up's packet waits for the driver's load */
    uint32_t waiting_bytes;
    unsigned short *table;            /* Vorbis: the stream's setup table, from the set-up to the load */
    uint32_t table_words;
    uint32_t speed;                   /* the DSP's speed the track needs (pace.h; Opus: its packets say; FLAC: the
                                         highest a frame needed so far) */
    uint32_t clock_ours;              /* SM1's divider value we wrote (0: none) ... */
    uint32_t clock_osos;              /* ... in place of OSOS's value */
    uint32_t map[MAP_WORDS];
} state;
/* a set-up's packet (the load comes after the driver's entry and would overwrite it): Opus's TOC and frame, or a
 * Vorbis packet */
static uint8_t waiting[SM1P_MAX_BYTES + 1 > SM1V_PKT_BYTES ? SM1P_MAX_BYTES + 1 : SM1V_PKT_BYTES];

extern const uint32_t cfw_formats_flac_image[], cfw_formats_opus_image[], cfw_formats_vorbis_image[];
#if !defined(CFW_PLUGIN)
extern uint8_t __high_end[], __high_bss_end[];
#endif

static void *heap_new(size_t bytes)
{
    return OSOS_CALL(OSOS_CPP_NEW, void *(*)(uint32_t))((uint32_t)bytes);
}

static void heap_delete(void *block)
{
    if (block)
        OSOS_CALL(OSOS_CPP_DELETE, void (*)(void *))(block);
}

static void programs_find(void)
{
    const uint32_t *image = cfw_formats_flac_image;
    if (image[0] == MAGIC_FLAC && image[1] && image[1] <= PROGRAM_WORDS) {
        state.programs[FLAC].words = image + 2;
        state.programs[FLAC].count = image[1];
    }
    image = cfw_formats_opus_image;
    if (image[0] == SM1P_MAGIC && image[1] && image[1] <= PROGRAM_WORDS && !(image[2] & 1)) {
        struct program *p = &state.programs[OPUS];
        p->words = image + 4;
        p->count = image[1];
        p->y = (const uint16_t *)(image + 4 + image[1]);
        p->y_units = image[2];
        p->x = image + 4 + image[1] + image[2] / 2;
        p->x_units = image[3];
    }
    image = cfw_formats_vorbis_image;
    if (image[0] == MAGIC_VORBIS && image[1] && image[1] <= PROGRAM_WORDS && !(image[2] & 1)) {
        struct program *p = &state.programs[VORBIS];
        p->words = image + 4;
        p->count = image[1];
        p->y = (const uint16_t *)(image + 4 + image[1]);
        p->y_units = image[2];
    }
}

void cfw_formats_boot(void)
{
#if !defined(CFW_PLUGIN) /* a plugin's .bss is cleared when it is loaded */
    for (volatile uint8_t *byte = __high_end; byte < (volatile uint8_t *)__high_bss_end; byte++)
        *byte = 0;
#endif
    programs_find();
    state.live = LIVE;
}

#if defined(CFW_PLUGIN)
/* As a plugin (src/core/plugin.h): the DSP programs are part of its file and stay in OSOS's heap with it, where the
 * driver's load copies them from at every set-up. */
#include "plugin.h"
#include "plugin_interfaces.h"

/* The last tracks the sources described. Many: OSOS opens tracks as far ahead as its buffer goes, a dozen short ones
 * at once, and asks what one is when it comes to play. */
#define DESCRIBED 64u
static volatile struct {
    uint32_t duration_ms, bit_rate;
    struct cfw_formats_track track;
} described[DESCRIBED];
static volatile uint32_t describes;

void cfw_formats_describe(uint32_t kind, uint32_t bits, uint32_t true_rate, uint32_t duration_ms, uint32_t bit_rate)
{
    uint32_t slot = describes % DESCRIBED;
    described[slot].track.kind = 0;
    described[slot].duration_ms = duration_ms;
    described[slot].bit_rate = bit_rate;
    described[slot].track.bits = bits;
    described[slot].track.bit_rate = true_rate;
    described[slot].track.kind = kind;
    describes = describes + 1;
}

static int was_described(uint32_t duration_ms, uint32_t bit_rate, struct cfw_formats_track *track)
{
    for (uint32_t i = 0; i < DESCRIBED; i++) {
        uint32_t slot = (describes - 1 - i) % DESCRIBED;
        if (described[slot].track.kind && described[slot].duration_ms == duration_ms &&
            described[slot].bit_rate == bit_rate) {
            track->kind = described[slot].track.kind;
            track->bits = described[slot].track.bits;
            track->bit_rate = described[slot].track.bit_rate;
            return 1;
        }
    }
    return 0;
}

static const struct cfw_formats_interface interface = { .described = was_described };

int cfw_plugin_init(const struct cfw_core_api *api)
{
    cfw_formats_boot();
    api->publish(CFW_ID_FORMATS, &interface);
    return 0;
}
#endif

static int live(void)
{
    return state.live == LIVE;
}

int cfw_formats_flac(void)
{
    return live() && state.programs[FLAC].count != 0;
}

int cfw_formats_opus(void)
{
    return live() && state.programs[OPUS].count != 0;
}

int cfw_formats_vorbis(void)
{
    return live() && state.programs[VORBIS].count != 0;
}

/* --- the DSP's memory and the data cache --------------------------------------------------------------------------
 * The DSP changes its memory under the ARM, and what the ARM writes must be there before a start. Where OSOS maps
 * that memory uncached (1.1.2 does) only the write buffer is drained; otherwise the lines of the ranges written
 * (noted) are cleaned and invalidated, or all of them. */
static uint32_t cache_state;                  /* 0 = not looked at yet, else cached() + 1 */
static uint32_t cache_all = 1;                /* something read or wrote the memory at large */
static uint32_t noted_from[4], noted_to[4], noted;

ARM_CODE static void sweep(void)
{
    for (uint32_t line = DSP_MEMORY; line < DSP_MEMORY + DSP_MEMORY_BYTES; line += 32)
        __asm__ volatile("mcr p15, 0, %0, c7, c14, 1" : : "r"(line) : "memory");
    __asm__ volatile("mcr p15, 0, %0, c7, c10, 4" : : "r"(0) : "memory");
}

static void sync_all(void)
{
    sweep();
    cache_all = 1;
}

static int table_place(uint32_t at, uint32_t bytes)
{
    /* (the translation tables are read only where OSOS's RAM or its first internal RAM is) */
    return (at >= 0x08000000u && at + bytes <= 0x0c000000u) || (at >= 0x22000000u && at + bytes <= DSP_MEMORY);
}

/* Is the DSP's memory in the data cache? The MMU's answer: 0 no, 1 yes, 2 could not tell. */
ARM_CODE static uint32_t cached(void)
{
    uint32_t control, base;
    __asm__ volatile("mrc p15, 0, %0, c1, c0, 0" : "=r"(control));
    __asm__ volatile("mrc p15, 0, %0, c2, c0, 0" : "=r"(base));
    if (!(control & 1u) || !(control & 4u))
        return 0;
    base &= ~0x3fffu;
    if (!table_place(base, 0x4000u))
        return 2;
    uint32_t word = ((const volatile uint32_t *)(uintptr_t)base)[DSP_MEMORY >> 20];
    if ((word & 3u) == 2u)                    /* a section: its megabyte mapped onto itself */
        return (word & 0xfff00000u) == (DSP_MEMORY & 0xfff00000u) ? (word >> 3) & 1u : 2;
    if ((word & 3u) != 1u)
        return 2;
    uint32_t pages = word & ~0x3ffu;
    if (!table_place(pages, 0x400u))
        return 2;
    const volatile uint32_t *second = (const volatile uint32_t *)(uintptr_t)pages;
    uint32_t any = 0;
    for (uint32_t at = DSP_MEMORY; at < DSP_MEMORY + DSP_MEMORY_BYTES; at += 0x1000u) {
        uint32_t page = second[(at >> 12) & 0xffu];
        if ((page & 3u) != 2u || (page & 0xfffff000u) != at)
            return 2;
        any |= (page >> 3) & 1u;
    }
    return any;
}

static void note(uint32_t from, uint32_t to)
{
    if (noted < 4) {
        noted_from[noted] = from;
        noted_to[noted++] = to;
    } else {
        cache_all = 1;
    }
}

ARM_CODE static void sync_for_start(void)
{
    uint32_t all = cache_all, ranges = noted;
    cache_all = 0;
    noted = 0;
    if (cache_state == 1 || (cache_state == 2 && !all)) {
        if (cache_state == 2)
            for (uint32_t k = 0; k < ranges; k++)
                for (uint32_t line = noted_from[k] & ~31u; line < noted_to[k]; line += 32)
                    __asm__ volatile("mcr p15, 0, %0, c7, c14, 1" : : "r"(line) : "memory");
        __asm__ volatile("mcr p15, 0, %0, c7, c10, 4" : : "r"(0) : "memory");
        return;
    }
    sweep();
}

/* --- pieces ----------------------------------------------------------------------------------------------------- */
static void y_blocks(const uint16_t *units, uint32_t count)
{
    uint32_t at = 0;
    while (units && at + 2 <= count && units[at + 1]) {
        uint32_t address = units[at], n = units[at + 1];
        if (at + 2 + n > count || address + n > 0x3f80u)
            break;
        for (uint32_t k = 0; k < n; k++)
            DSP_Y[address + k] = units[at + 2 + k];
        at += 2 + n;
    }
}

/* The X blocks; returns the highest address written + 1 (at least the packet area's end). */
static uint32_t x_blocks(const uint32_t *units, uint32_t count)
{
    uint32_t at = 0, end = SM1P_X_PKT + SM1P_MAX_BYTES + SM1P_PKT_AFTER;
    while (units && at + 2 <= count && units[at + 1]) {
        uint32_t address = units[at], n = units[at + 1];
        if (at + 2 + n > count || address + n > 0x2000u)
            break;
        for (uint32_t k = 0; k < n; k++)
            DSP_X[address + k] = units[at + 2 + k];
        if (address + n > end)
            end = address + n;
        at += 2 + n;
    }
    return end;
}

static uint32_t driver(void)
{
    return *(volatile uint8_t *)OSOS_SM1_HANDLE_BYTE;
}

/* What the driver does to the DSP's input at a track's start, done between packets too: stop the input channel,
 * drain the mailbox, the interrupt set-up. It empties the DSP's bitstream reader (the unread tail of the last
 * frame) and leaves the channel idle, so that this call's packet is taken. */
static void input_reset(void)
{
    static uint32_t drained[0x14];
    static uint32_t count;
    ((fn3)OSOS_SM1_DMA_COMMAND)(driver(), 4, 0x70);
    ((fn4)OSOS_SM1_FIFO_DRAIN)(driver(), (uint32_t)(uintptr_t)drained, 0x14, (uint32_t)(uintptr_t)&count);
    ((fn2)OSOS_SM1_IRQ_SETUP)(driver(), 3);
}

/* Our programs have two entries, chosen through the start address before each start: the first word for a start
 * with a new packet, CONTINUE_ENTRY for one without (FLAC: the next 1,024 samples of the frame it has). */
static void entry(int packet)
{
    ((fn2)OSOS_SM1_REG_988)(driver(), state.base + (packet ? 0 : CONTINUE_ENTRY));
}

static uint32_t word_at(const uint8_t *p)
{
    return p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

/* --- Opus -------------------------------------------------------------------------------------------------------
 * A packet is one CELT frame, which the program parses from its bytes in X and renders. The decoder's state between
 * frames (band energies, the post-filter, the range decoder's seed, the output's history) stays in the DSP's memory;
 * at a track's start, a seek and a set-up that keeps the program, the ARM writes the state a decoder starts from. */
static void opus_x(uint32_t at, uint32_t value)
{
    DSP_X[at] = value & 0xffffffu;
}

static void opus_start_state(void)
{
    for (uint32_t i = 0; i < 42; i++) {
        opus_x(SM1P_X_OLD_E + i, 0);
        opus_x(SM1P_X_OLD_LOGE + i, (uint32_t)-28672);
        opus_x(SM1P_X_OLD_LOGE2 + i, (uint32_t)-28672);
    }
    DSP_Y[SM1P_Y_PF_PERIOD] = DSP_Y[SM1P_Y_PF_GAIN] = DSP_Y[SM1P_Y_PF_TAPSET] = 0;
    DSP_Y[SM1P_Y_PF_PERIOD_OLD] = DSP_Y[SM1P_Y_PF_GAIN_OLD] = DSP_Y[SM1P_Y_PF_TAPSET_OLD] = 0;
    DSP_Y[SM1P_Y_ST_RNG_LO] = DSP_Y[SM1P_Y_ST_RNG_HI] = 0;
    DSP_Y[SM1P_Y_PREV_N] = 0;
    DSP_Y[SM1P_Y_CHAN] = 0xffff;
    DSP_Y[SM1P_Y_RING] = (unsigned short)state.turn;
    cache_all = 1;
}

/* The packet (TOC, frame) for the program: its tables (the renderer has used their X area since), the frame's
 * bytes with zeros around them, its length, end band and channels, the word that says "parse". A packet the
 * program does not parse (no CELT frame of 20 ms, one to a packet: the source takes no other) goes as an empty
 * frame, which plays as silence. */
static void opus_to_dsp(const uint8_t *packet, uint32_t bytes)
{
    const struct program *p = &state.programs[OPUS];
    uint32_t config = bytes ? packet[0] >> 3 : 0, length = bytes ? bytes - 1 : 0;
    if (config < 16 || (config & 3) != 3 || (packet[0] & 3) != 0 || length > SM1P_MAX_BYTES)
        config = length = 0;
    static const uint8_t end_bands[4] = { 13, 17, 19, 21 };
    uint32_t x_end = x_blocks(p->x, p->x_units);
    note((uint32_t)(uintptr_t)&DSP_X[SM1P_X_PKT - SM1P_PKT_PAD], (uint32_t)(uintptr_t)&DSP_X[x_end]);
    note((uint32_t)(uintptr_t)&DSP_X[SM1P_X_LENGTH], (uint32_t)(uintptr_t)&DSP_X[SM1P_X_END + 1]);
    note((uint32_t)(uintptr_t)&DSP_Y[SM1P_Y_CH], (uint32_t)(uintptr_t)&DSP_Y[SM1P_Y_FLAG + 1]);
    volatile unsigned *x = &DSP_X[SM1P_X_PKT - SM1P_PKT_PAD];
    for (uint32_t i = 0; i < SM1P_PKT_PAD; i++)
        *x++ = 0;
    for (uint32_t i = 0; i < length; i++)
        *x++ = packet[1 + i];
    for (uint32_t i = 0; i < SM1P_PKT_AFTER; i++)
        *x++ = 0;
    DSP_X[SM1P_X_LENGTH] = length;
    DSP_X[SM1P_X_END] = length ? end_bands[(config - 16) >> 2] : 21;
    DSP_Y[SM1P_Y_CH] = length && !(packet[0] >> 2 & 1) ? 1 : 2;
    DSP_Y[SM1P_Y_FLAG] = 1;
    state.turn ^= 1;                          /* (every frame fills one output buffer) */
}

static void opus_packet(uint32_t *args, int setup)
{
    const uint8_t *data = *(const uint8_t *const *)(uintptr_t)args[0];
    uint32_t size = args[1];
    int ours = data && size > SM1OPUS_PREFIX && word_at(data) == SM1OPUS_MARK;
    const uint8_t *packet = ours ? data + SM1OPUS_PREFIX : 0;
    uint32_t bytes = ours ? size - SM1OPUS_PREFIX : 0;
    if (setup) {
        if (!ours) {
            state.kind = NONE;
            return;
        }
        state.waiting_bytes = bytes <= SM1P_MAX_BYTES + 1 ? bytes : 0;
        for (uint32_t k = 0; k < state.waiting_bytes; k++)
            waiting[k] = packet[k];
        state.waiting = 1;
        args[1] = 4;                          /* a set-up wants a packet: the mark will do, the program reads none */
        return;
    }
    if (ours && (data[4] & SM1OPUS_FRESH))
        opus_start_state();                   /* the stream jumped (a seek): no history */
    opus_to_dsp(packet, bytes);
    input_reset();
    sync_for_start();
    entry(1);
    args[1] = 0;                              /* the driver starts the DSP and queues nothing */
}

/* --- Vorbis -----------------------------------------------------------------------------------------------------
 * A packet is one block; its yield is one output buffer. The program decodes the packet's bytes with the stream's
 * setup table, which the ARM makes of the headers (vorbis_setup.c) at the track's set-up and puts into the program
 * banks behind the code at the load. A packet that follows no other (a track's first, a seek's) carries the two
 * headers in front and starts the decoder without a block before. A packet longer than the decoder's buffer goes as
 * one that is not sound: a moment of silence. */
static void y_note(uint32_t from, uint32_t to)
{
    note((uint32_t)(uintptr_t)&DSP_Y[from], (uint32_t)(uintptr_t)&DSP_Y[to]);
}

static void vorbis_table_free(void)
{
    heap_delete(state.table);
    state.table = 0;
}

/* The setup table into the program banks: two halfwords a word, bank after bank behind the code. */
static void vorbis_table_out(void)
{
    const unsigned short *table = state.table;
    const uint32_t count = state.table_words, bank_words = SM1V_BANK_PAGES * 0x80u;
    for (uint32_t k = 0; k < count; k += 2) {
        uint32_t word = table[k] | (k + 1 < count ? (uint32_t)table[k + 1] << 16 : 0);
        *(volatile uint32_t *)(DSP_MEMORY + (k / bank_words) * 0x4000u + SM1V_P_CODE + (k % bank_words) * 2) = word;
    }
    vorbis_table_free();
}

/* A packet for the DSP's decoder: its bytes, three halfwords of 0, its length, the buffer's turn, the flag. */
static void vorbis_to_dsp(const uint8_t *packet, uint32_t bytes)
{
    static const uint8_t not_sound = 1;       /* (a packet's first bit set: not audio) */
    if (!packet || bytes > SM1V_PKT_BYTES) {
        packet = &not_sound;
        bytes = 1;
    }
    uint32_t units = (bytes + 1) / 2;
    for (uint32_t k = 0; k < units; k++)
        DSP_Y[SM1V_Y_PKT + k] = (unsigned short)(packet[2 * k] | (2 * k + 1 < bytes ? packet[2 * k + 1] << 8 : 0));
    for (uint32_t k = 0; k < 3; k++)
        DSP_Y[SM1V_Y_PKT + units + k] = 0;
    DSP_Y[SM1V_Y_BYTES] = (unsigned short)bytes;
    DSP_Y[SM1V_Y_RING] = (unsigned short)state.turn;
    state.turn ^= 1;
    if (state.fresh)
        DSP_Y[SM1V_Y_BEFORE] = 0;
    state.fresh = 0;
    DSP_Y[SM1V_Y_FLAG] = 1;
    uint32_t low = SM1V_Y_BYTES < SM1V_Y_BEFORE ? SM1V_Y_BYTES : SM1V_Y_BEFORE;
    uint32_t high = SM1V_Y_BYTES > SM1V_Y_BEFORE ? SM1V_Y_BYTES : SM1V_Y_BEFORE;
    y_note(SM1V_Y_PKT, SM1V_Y_PKT + units + 3);
    y_note(SM1V_Y_FLAG, SM1V_Y_FLAG + 1);
    y_note(low < SM1V_Y_RING ? low : SM1V_Y_RING, (high > SM1V_Y_RING ? high : SM1V_Y_RING) + 1);
}

static void vorbis_packet(uint32_t *args, int setup)
{
    const uint8_t *data = *(const uint8_t *const *)(uintptr_t)args[0];
    uint32_t size = args[1];
    int ours = data && size > SM1OPUS_PREFIX && word_at(data) == SM1VORB_MARK;
    uint32_t flags = ours ? data[4] : 0;
    const uint8_t *packet = data + SM1OPUS_PREFIX, *id = 0, *books = 0;
    uint32_t left = ours ? size - SM1OPUS_PREFIX : 0, id_bytes = 0, books_bytes = 0;
    if (ours && (flags & SM1VORB_HEADERS)) {
        /* {size, identification header, size, setup header}, each padded to four bytes */
        uint32_t at = 0;
        if (left >= 4) {
            id_bytes = word_at(packet);
            id = packet + 4;
            at = 4 + ((id_bytes + 3) & ~3u);
        }
        if (id && at + 4 <= left) {
            books_bytes = word_at(packet + at);
            books = packet + at + 4;
            at += 4 + ((books_bytes + 3) & ~3u);
        }
        if (!books || at > left) {
            ours = 0;
        } else {
            packet += at;
            left -= at;
        }
    }
    if (setup) {
        struct vorbis_setup read;
        state.table = ours && id && books ? heap_new((SM1V_TABLE_WORDS + VORBIS_SETUP_SCRATCH) * 2u) : 0;
        if (state.table && !vorbis_setup_read(id, id_bytes, books, books_bytes, state.table, SM1V_TABLE_WORDS, &read))
            vorbis_table_free();
        state.table_words = state.table ? read.words : 0;
        if (!state.table) {
            state.kind = NONE;                /* (the source refuses such streams when it opens them) */
            return;
        }
        state.waiting_bytes = left <= SM1V_PKT_BYTES ? left : 0;
        for (uint32_t k = 0; k < state.waiting_bytes; k++)
            waiting[k] = packet[k];
        state.waiting = 1;
        args[1] = 4;
        return;
    }
    if (ours && (flags & SM1VORB_FRESH))
        state.fresh = 1;
    vorbis_to_dsp(ours && left ? packet : 0, left);
    input_reset();
    sync_for_start();
    entry(1);
    args[1] = 0;
}

/* --- the DSP's clock ---------------------------------------------------------------------------------------------
 * SM1 runs at 216 MHz / (clock 2's divider x its own). OSOS sets both from its power level's row of a table: on
 * 1.1.2 levels 0 and 1 give 27 MHz (clock 2 /2 and SM1 /4, or /4 and /2), lower levels less. Our 36 and 54 MHz are
 * level 0's clock 2 with SM1 /3 or /2 (/2 is what 2.0.4's and 2.0.5's tables set at level 0 on the same board):
 * OSOS's own request (Power_BoostAtLeast) holds level 0 for ~200 ms, renewed before every packet, and the divider
 * is written after it. OSOS writes its value again whenever it changes level, so this runs before each start. Where
 * OSOS's divider is already as fast (2.0.x) it stays as it is. */
#if SM1_FAST
#define CLKCON1      (*(volatile uint32_t *)0x3c500004u)  /* bits 16-23: clock 2's divider (0x40: /2) */
#define SM1_DIV      (*(volatile uint32_t *)0x38501000u)  /* SM1's divider - 1 */
#define CLOCK2_HALF  0x40u
#define DIV_36       2u                                   /* /3: 216 / (2 x 3) = 36 MHz */
#define DIV_54       1u                                   /* /2: 216 / (2 x 2) = 54 MHz */
#define BOOST_UNITS  100u                                 /* ~200 ms of level 0 (the profile thread takes 50 / 100 ms) */

static int clock2_half(void)
{
    return ((CLKCON1 >> 16) & 0xffu) == CLOCK2_HALF;
}

static void clock_fast(uint32_t speed)
{
    OSOS_CALL(OSOS_POWER_BOOST, void (*)(uint32_t))(BOOST_UNITS);
    if (!clock2_half())
        return;                               /* (not at level 0 yet: OSOS's divider stays) */
    uint32_t divider = SM1_DIV, want = speed >= SPEED_54 ? DIV_54 : DIV_36;
    if (divider <= want)
        return;                               /* ours already, or OSOS's is as fast */
    if (divider != state.clock_ours)
        state.clock_osos = divider;           /* (not ours from an earlier packet: OSOS's) */
    state.clock_ours = want;
    SM1_DIV = want;
}

/* OSOS's divider back, unless OSOS has changed level since (it wrote its own then). */
static void clock_restore(void)
{
    if (!state.clock_ours)
        return;
    if (clock2_half() && SM1_DIV == state.clock_ours)
        SM1_DIV = state.clock_osos;
    state.clock_ours = 0;
}
#else
static void clock_fast(uint32_t speed)
{
    (void)speed;
}

static void clock_restore(void)
{
}
#endif

/* --- the driver's steps -------------------------------------------------------------------------------------------- */
/* The entry, once per packet: args[0] = the pointer to the packet's data pointer, args[1] = its size, as the driver
 * was called; either may be changed. Returns the DSP's speed the packet needs (pace.h; SPEED_27: OSOS's). */
static int submit(uint32_t *args)
{
    uint8_t *context = (uint8_t *)(uintptr_t)OSOS_CALL(OSOS_SM1_CONTEXT, fn0)();
    if (!context || context[0x58] != 0)
        return 0;                             /* (not the AAC path) */
    /* context[0x47]: this call sets the DSP up first (a track's first packet); the load and the map come after */
    int setup = context[0x47] != 0;
    const uint8_t *data = *(const uint8_t *const *)(uintptr_t)args[0];
    uint32_t size = args[1];
    if (setup) {
        /* whose track: the Ogg source marks its packets; a FLAC frame starts with its sync code */
        state.kind = NONE;
        state.loaded = 0;
        state.waiting = 0;
        state.speed = SPEED_27;
        vorbis_table_free();                  /* (a set-up's that no load took) */
        if (data && size > SM1OPUS_PREFIX && word_at(data) == SM1VORB_MARK)
            state.kind = VORBIS;
        else if (data && size > SM1OPUS_PREFIX && word_at(data) == SM1OPUS_MARK)
            state.kind = OPUS;
        else if (data && size >= 2 && data[0] == 0xff && (data[1] & 0xfe) == 0xf8)
            state.kind = FLAC;
        if (state.kind != NONE && !state.programs[state.kind].count)
            state.kind = NONE;
        if (state.kind == NONE)
            return 0;
        cache_state = cached() + 1;
        cache_all = 1;
    } else if (state.kind == NONE || !state.loaded) {
        return 0;
    }
    if (state.kind != FLAC && data && size > SM1OPUS_PREFIX &&
        (word_at(data) == SM1OPUS_MARK || word_at(data) == SM1VORB_MARK))
        gapless_packet(context, data);        /* (OSOS takes this packet's sound from the DSP after this call) */
    if (state.kind == VORBIS) {
        vorbis_packet(args, setup);
    } else if (state.kind == OPUS) {
        state.speed = data && size > SM1OPUS_PREFIX && word_at(data) == SM1OPUS_MARK ?
                      (data[4] & SM1OPUS_SPEED_MASK) >> SM1OPUS_SPEED_SHIFT : SPEED_27;
        opus_packet(args, setup);
    } else {
        /* FLAC: a frame goes to the DSP's input as it is; a filler is a start without input. From a frame that needs
         * a speed on, the track has it. */
        int frame = data && size >= 2 && data[0] == 0xff && (data[1] & 0xfe) == 0xf8;
        if (frame && state.speed < SPEED_54) {
            uint32_t need = flac_frame_speed(data, size);
            if (need > state.speed)
                state.speed = need;
        }
        if (!setup) {
            input_reset();
            entry(frame);
            if (!frame)
                args[1] = 0;
        }
    }
    return state.kind != NONE ? state.speed : SPEED_27;
}

PATCH_ARM void cfw_formats_submit_args(uint32_t *args)
{
    if (!live())
        return;
    uint32_t speed = submit(args);
    if (speed != SPEED_27)
        clock_fast(speed);
    else
        clock_restore();
}

/* Branched to from the driver entry's first instruction: the arguments may be replaced, then that instruction runs
 * here and the function goes on from its second. */
__attribute__((naked, target("arm"))) void cfw_formats_submit_entry(void)
{
    __asm__("push {r0, r1, r2, r3, r12, lr}\n"
            "mov r0, sp\n"
            "bl cfw_formats_submit_args\n"
            "pop {r0, r1, r2, r3, r12, lr}\n"
            "push {r0, r1, r4, r5, r6, r7, r8, r9, r10, r11, lr}\n"
            "ldr r12, 1f\n"
            "bx r12\n"
            "1: .word " STRINGIFY(OSOS_SM1_SUBMIT_RESUME) "\n");
}
_Static_assert(OSOS_SM1_SUBMIT + 4 == OSOS_SM1_SUBMIT_RESUME, "the entry wrapper's return address");

/* The memory map our program runs under: OSOS's AAC table with all of X (entry 2: pages 0..0x3f) and, for FLAC,
 * more X words behind it on memory the AAC map leaves alone (entry 3). For Opus and Vorbis the halfword view of Y
 * over all pages below the parameter page (entry 10), and entries 3..9 lay the rest of the word address space over
 * X again, 0x2000 words an entry: the instruction their programs read Y through (the bundle with a Y load) also
 * reads the word space, at the address that bits 5-20 of the instruction word run before it spell - anywhere. A
 * read outside the map sets the DSP's address-fault register (nothing else; but a program should not), a read of
 * X does nothing. An entry maps page p to IRAM1 + base * 0x100 + p * 0x200; the bases below zero wrap. */
static void our_map(uint32_t table)
{
    const uint32_t *theirs = (const uint32_t *)(uintptr_t)table;
    for (uint32_t k = 0; k < MAP_WORDS; k++)
        state.map[k] = theirs[k];
    state.map[8] = 1;
    state.map[9] = 0x100;
    state.map[10] = 0;
    state.map[11] = 0x3f;
    state.map[12] = 1;
    state.map[13] = 0x160;
    state.map[14] = 0x40;
    state.map[15] = 0x4e;
    if (state.kind != FLAC) {
        for (uint32_t block = 1; block < 8; block++) {
            uint32_t *entry = &state.map[8 + 4 * block];
            entry[0] = 1;
            entry[1] = 0x100u - 0x80u * block;
            entry[2] = 0x40u * block;
            entry[3] = 0x40u * block + 0x3fu;
        }
        state.map[40] = 0x101;
        state.map[41] = 0x180;
        state.map[42] = 0;
        state.map[43] = 0x7e;
        state.map[44] = 0;
        state.map[45] = 0;
        state.map[46] = 0;
        state.map[47] = 0;
    }
    if (state.kind == VORBIS) {
        /* the setup table of the program's packet decoder: halfword pages on the banks' space behind the code */
        for (uint32_t bank = 0; bank < 4; bank++) {
            uint32_t *entry = &state.map[4 * (SM1V_MAP_ENTRY + bank)], first = SM1V_TABLE / 0x80u + SM1V_BANK_PAGES * bank;
            entry[0] = 0x101;
            entry[1] = 0x40u * bank + SM1V_P_CODE / 0x100u - first;
            entry[2] = first;
            entry[3] = first + SM1V_BANK_PAGES - 1;
        }
    }
}

/* What our program needs in the DSP's data memory before its first start; `loaded`: after the driver's load, a
 * track's start (a set-up that keeps the program goes on from the output buffer the last packet left). Opus and
 * Vorbis: the decoder starts without history, and the set-up's packet is put in place for the start the driver
 * makes. */
static void program_data(int loaded)
{
    const struct program *p = &state.programs[state.kind];
    DSP_Y[0x3f94] = 1;                        /* the status word: output ready, as Apple's programs leave it */
    DSP_Y[0x3f95] = 0;
    for (uint32_t k = 0x40; k < 0x80; k++)    /* the program's variables */
        DSP_Y[k] = 0;
    if (loaded)
        state.turn = 0;
    if (state.kind == OPUS) {
        y_blocks(p->y, p->y_units);
        opus_start_state();
        if (state.waiting)
            opus_to_dsp(waiting, state.waiting_bytes);
    } else if (state.kind == VORBIS) {
        y_blocks(p->y, p->y_units);
        if (loaded)
            vorbis_table_out();               /* (a set-up that keeps the program keeps it too: it is in the banks) */
        state.fresh = 1;
        if (state.waiting)
            vorbis_to_dsp(state.waiting_bytes ? waiting : 0, state.waiting_bytes);
    }
    state.waiting = 0;
}

/* The driver's call of the memory map, in every set-up. */
PATCH_ARM uint32_t cfw_formats_set_memmap(uint32_t handle, uint32_t table)
{
    const uint8_t *context = live() ? (const uint8_t *)(uintptr_t)OSOS_CALL(OSOS_SM1_CONTEXT, fn0)() : 0;
    int wanted = context && context[0x58] == 0 && state.kind != NONE;
    /* context[0x48]: a set-up that keeps the loaded program (no load follows; the driver copies saved memory back) */
    int resume = wanted && context[0x48] != 0;
    if (!wanted || (resume && !state.loaded))
        return ((fn2)OSOS_SM1_SET_MEMMAP)(handle, table);
    our_map(table);
    if (resume) {
        ((fn2)OSOS_SM1_IRQ_SETUP)(handle, 3);
        program_data(0);
        sync_all();
    }
    return ((fn2)OSOS_SM1_SET_MEMMAP)(handle, (uint32_t)(uintptr_t)state.map);
}

/* The decoded sound's way into the mixer's ring, at the output's rate: the one call of the ring's write. */
PATCH_ARM uint32_t cfw_formats_ring_write(volatile struct audio_ring *ring, uint32_t unused, const void *pcm,
                                          uint32_t pairs, uint32_t unused2, uint32_t ms, uint32_t flags, uint32_t track)
{
    static const uint32_t silence[RESERVE_BLOCK];
    /* (The calls are spelled out here: GCC 15.2 at -Os drops this loop when the address comes through an inline
     * function's parameter.) */
    if (live() && state.kind != NONE && reserve_wanted(ring, pairs))
        for (uint32_t done = 0; done < RESERVE_PAIRS; done += RESERVE_BLOCK)
            OSOS_CALL(OSOS_AUDIO_RING_WRITE, audio_ring_write)(ring, 0, silence, RESERVE_BLOCK, 0, ms, 0, track);
    return OSOS_CALL(OSOS_AUDIO_RING_WRITE, audio_ring_write)(ring, unused, pcm, pairs, unused2, ms, flags, track);
}

/* The driver has just loaded Apple's AAC program and its data and will start it: for a track of ours our program's
 * words go over it from the load's address, which is where the DSP starts. Word i of a program is half i & 1 of the
 * 64-bit unit i / 2, the units dealt round-robin over the four banks. */
PATCH_ARM uint32_t cfw_formats_load_main(uint32_t handle, uint32_t image, uint32_t table, uint32_t param)
{
    uint32_t result = OSOS_CALL(OSOS_SM1_LOAD_IMAGE, fn4)(handle, image, table, param);
    if (!live() || state.kind == NONE)
        return result;
    const struct program *p = &state.programs[state.kind];
    uint32_t first = *(const uint32_t *)(uintptr_t)param;
    if (!p->count || first + p->count > (state.kind == VORBIS ? SM1V_P_CODE : PROGRAM_WORDS)) {
        state.kind = NONE;                    /* (not with the load's address our programs are built for) */
        return result;
    }
    for (uint32_t k = 0; k < p->count; k++) {
        uint32_t i = first + k, unit = i >> 1;
        *(volatile uint32_t *)(DSP_MEMORY + (unit & 3) * 0x4000u + 4 * (2 * (unit >> 2) + (i & 1))) = p->words[k];
    }
    state.base = first;
    state.loaded = 1;
    program_data(1);
    sync_all();
    return result;
}
#endif
