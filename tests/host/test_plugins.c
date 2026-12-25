/* SPDX-License-Identifier: GPL-3.0-or-later */
/* The plugin loader's OSOS-free half (src/core/plugins.c) on the host: the
 * checksum, the header's refusals, relocation, and the hooks checked and
 * installed into a pretend address space. */
#include <assert.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>

/* Two windows of pretend memory: OSOS's code and, within a BL of it, the
 * core's trampoline pool. */
#define OSOS 0x08000000u
#define POOL 0x083e4000u
static uint32_t osos[256], pool[128];

static volatile uint32_t *pretend(uint32_t address)
{
    if (address >= OSOS && address - OSOS < sizeof osos)
        return &osos[(address - OSOS) / 4];
    if (address >= POOL && address - POOL < sizeof pool)
        return &pool[(address - POOL) / 4];
    fprintf(stderr, "access outside the pretend memory: %#x\n", address);
    abort();
}
#define CFW_SITE(address) pretend(address)
#include "../../src/core/plugins.c"
#include "../../src/core/plugin_log.c"

static struct cfw_plugin_header good_header(void)
{
    struct cfw_plugin_header header = {
        .magic = CFW_PLUGIN_MAGIC, .format = CFW_PLUGIN_FORMAT, .header_size = sizeof header,
        .firmware = 0xf4368251u, .api = CFW_PLUGIN_API, .id = 16, .image_size = 0x40,
        .bss_size = 8, .init = CFW_PLUGIN_NONE, .ready = 0x21, .resources = CFW_PLUGIN_NONE,
        .reloc_count = 3, .hook_count = 2,
    };
    return header;
}

static void test_crc(void)
{
    assert(cfw_plugin_crc(0, "123456789", 9) == 0xcbf43926u); /* zlib's check value */
    assert(cfw_plugin_crc(cfw_plugin_crc(0, "1234", 4), "56789", 5) == 0xcbf43926u);
    assert(cfw_plugin_crc(0, "", 0) == 0);
}

static void test_header(void)
{
    struct cfw_plugin_header header = good_header();
    assert(cfw_plugin_header_check(&header, 0xf4368251u, 16, 0, 0) == 0);
    assert(cfw_plugin_header_check(&header, 0xf4368251u, 16, 1u << 8, 0) == 0);
    /* Another firmware's, another core's, another plugin's, one loaded already. */
    assert(cfw_plugin_header_check(&header, 0x12345678u, 16, 0, 0) == CFW_PLUGIN_BAD_FIRMWARE);
    assert(cfw_plugin_header_check(&header, 0xf4368251u, 8, 0, 0) == CFW_PLUGIN_BAD_ID);
    assert(cfw_plugin_header_check(&header, 0xf4368251u, 16, 1u << 16, 0) == CFW_PLUGIN_BAD_ID);
    header.api++;
    assert(cfw_plugin_header_check(&header, 0xf4368251u, 16, 0, 0) == CFW_PLUGIN_BAD_API);

    struct {
        size_t offset;
        uint32_t value;
    } bad[] = {
        {offsetof(struct cfw_plugin_header, magic), 0x58574643u},
        {offsetof(struct cfw_plugin_header, image_size), 0x42},        /* not whole words */
        {offsetof(struct cfw_plugin_header, bss_size), 0x7fffffffu},
        {offsetof(struct cfw_plugin_header, image_size), 0x7ffffffcu},
        {offsetof(struct cfw_plugin_header, reloc_count), 0x11},       /* more than words */
        {offsetof(struct cfw_plugin_header, hook_count), 100000},
        {offsetof(struct cfw_plugin_header, init), 0x40},              /* past the image */
        {offsetof(struct cfw_plugin_header, ready), 0x41},
    };
    for (size_t i = 0; i < sizeof bad / sizeof bad[0]; i++) {
        header = good_header();
        memcpy((char *)&header + bad[i].offset, &bad[i].value, 4);
        assert(cfw_plugin_header_check(&header, 0xf4368251u, 16, 0, 0) == CFW_PLUGIN_BAD_HEADER);
    }
    header = good_header();
    header.format = 2;
    assert(cfw_plugin_header_check(&header, 0xf4368251u, 16, 0, 0) == CFW_PLUGIN_BAD_HEADER);
    header = good_header();
    header.header_size = 64;
    assert(cfw_plugin_header_check(&header, 0xf4368251u, 16, 0, 0) == CFW_PLUGIN_BAD_HEADER);
    header = good_header();
    header.id = 40; /* asked for by that id too: no such bit */
    assert(cfw_plugin_header_check(&header, 0xf4368251u, 40, 0, 0) == CFW_PLUGIN_BAD_ID);
    header = good_header();
    header.resources = 0x20;
    assert(cfw_plugin_header_check(&header, 0xf4368251u, 16, 0, 0) == 0);
    header.resources = 0x22; /* a struct of words */
    assert(cfw_plugin_header_check(&header, 0xf4368251u, 16, 0, 0) == CFW_PLUGIN_BAD_HEADER);
    header.resources = 0x40;
    assert(cfw_plugin_header_check(&header, 0xf4368251u, 16, 0, 0) == CFW_PLUGIN_BAD_HEADER);

    /* A sidecar loads only as its feature's, built with that very file; a
     * feature never where a sidecar is asked for. */
    const uint32_t feature = 0x1234abcdu, other = 0x1234abceu;
    header = good_header();
    assert(cfw_plugin_header_check(&header, 0xf4368251u, 16, 1u << 16, &feature) ==
           CFW_PLUGIN_BAD_PARENT);
    header.flags = CFW_PLUGIN_SIDECAR;
    header.parent = feature;
    assert(cfw_plugin_header_check(&header, 0xf4368251u, 16, 1u << 16, &feature) == 0);
    assert(cfw_plugin_header_check(&header, 0xf4368251u, 16, 1u << 16, &other) ==
           CFW_PLUGIN_BAD_PARENT);
    assert(cfw_plugin_header_check(&header, 0xf4368251u, 8, 1u << 8, &feature) ==
           CFW_PLUGIN_BAD_ID);
    assert(cfw_plugin_header_check(&header, 0xf4368251u, 16, 0, 0) == CFW_PLUGIN_BAD_ID);
}

static void test_relocate(void)
{
    uint32_t image[4] = {0x10, 0x08001234u, 0xfffffffcu, 0};
    const uint32_t relocs[] = {0, 8};
    assert(cfw_plugin_relocate(image, sizeof image, 0x0a000000u, relocs, 2) == 0);
    assert(image[0] == 0x0a000010u && image[1] == 0x08001234u);
    assert(image[2] == 0x09fffffcu && image[3] == 0); /* wraps like the link's addend */

    /* A list that points outside the image, or between words, touches nothing there. */
    uint32_t guarded[3] = {1, 2, 3};
    const uint32_t outside[] = {8}, unaligned[] = {2};
    assert(cfw_plugin_relocate(guarded, 8, 0x100, outside, 1) == CFW_PLUGIN_BAD_RELOC);
    assert(cfw_plugin_relocate(guarded, 8, 0x100, unaligned, 1) == CFW_PLUGIN_BAD_RELOC);
    assert(guarded[0] == 1 && guarded[1] == 2 && guarded[2] == 3);
}

/* The ARM branch at `address`: where it goes. */
static uint32_t branch_target(uint32_t address)
{
    uint32_t word = *pretend(address);
    int32_t offset = (int32_t)(word << 8) >> 6;
    return address + 8 + (uint32_t)offset;
}

static void stock(void)
{
    memset(osos, 0, sizeof osos);
    memset(pool, 0, sizeof pool);
    osos[0x10 / 4] = 0xe1a00000u;  /* a word to replace */
    osos[0x20 / 4] = 0x08123454u;  /* a pointer slot */
    osos[0x30 / 4] = 0xeb000100u;  /* bl */
    osos[0x40 / 4] = 0x1b000200u;  /* blne */
    osos[0x50 / 4] = 0xe92d4010u;  /* a function's first two words */
    osos[0x54 / 4] = 0xe1a04000u;
    osos[0x60 / 4] = 0xe3a00001u;  /* an instruction a wrapper takes over */
}

static const struct cfw_plugin_hook hooks[] = {
    {HOOK_WORD, OSOS + 0x10, 0xe1a00000u, 0, 0xe3a00000u},
    {HOOK_POINTER, OSOS + 0x20, 0x08123454u, 0, 0x100},
    {HOOK_CALL, OSOS + 0x30, 0xeb000100u, 0, 0x104},
    {HOOK_CALL, OSOS + 0x40, 0x1b000200u, 0, 0x108},
    {HOOK_JUMP, OSOS + 0x50, 0xe92d4010u, 0xe1a04000u, 0x10c},
    {HOOK_BRANCH, OSOS + 0x60, 0xe3a00001u, 0, 0x110},
};
#define HOOKS (sizeof hooks / sizeof hooks[0])
#define IMAGE 0x200u

static void test_hooks(void)
{
    const uint32_t base = 0x0b400000u; /* a heap block out of a BL's reach */
    stock();
    assert(cfw_plugin_hooks_check(hooks, HOOKS, IMAGE, POOL, 5) == 0);
    uint32_t before[256];
    memcpy(before, osos, sizeof osos);
    assert(cfw_plugin_hooks_apply(hooks, HOOKS, base, POOL, 5) == 8);

    assert(osos[0x10 / 4] == 0xe3a00000u);
    assert(osos[0x20 / 4] == base + 0x100);
    /* The calls keep their conditions and go through trampolines 5 and 6. */
    assert(osos[0x30 / 4] >> 24 == 0xeb && branch_target(OSOS + 0x30) == POOL + 5 * 8);
    assert(osos[0x40 / 4] >> 24 == 0x1b && branch_target(OSOS + 0x40) == POOL + 6 * 8);
    assert(pool[5 * 2] == 0xe51ff004u && pool[5 * 2 + 1] == base + 0x104);
    assert(pool[6 * 2] == 0xe51ff004u && pool[6 * 2 + 1] == base + 0x108);
    assert(osos[0x50 / 4] == 0xe51ff004u && osos[0x54 / 4] == base + 0x10c);
    assert(osos[0x60 / 4] >> 24 == 0xea && branch_target(OSOS + 0x60) == POOL + 7 * 8);
    assert(pool[7 * 2 + 1] == base + 0x110);
    /* Nothing else moved: the first five trampolines, the rest of the code. */
    for (unsigned i = 0; i < 10; i++)
        assert(pool[i] == 0);
    for (unsigned i = 0; i < 256; i++)
        if (i < 0x10 / 4 || i > 0x60 / 4 || (i * 4) % 0x10 > 4)
            assert(osos[i] == before[i]);

    /* A second load of the same plugin finds its sites taken. */
    assert(cfw_plugin_hooks_check(hooks, HOOKS, IMAGE, POOL, 8) == CFW_PLUGIN_BAD_HOOK);
}

static void test_hook_refusals(void)
{
    struct cfw_plugin_hook hook;
    stock();
    /* Each alone passes; the same with one thing wrong does not, and writes nothing. */
    for (unsigned i = 0; i < HOOKS; i++)
        assert(cfw_plugin_hooks_check(&hooks[i], 1, IMAGE, POOL, 0) == 0);

    hook = hooks[0];
    hook.before ^= 1; /* another firmware, or another plugin got there */
    assert(cfw_plugin_hooks_check(&hook, 1, IMAGE, POOL, 0) == CFW_PLUGIN_BAD_HOOK);
    hook = hooks[4];
    hook.before2 ^= 1; /* a jump's second word */
    assert(cfw_plugin_hooks_check(&hook, 1, IMAGE, POOL, 0) == CFW_PLUGIN_BAD_HOOK);
    hook = hooks[1];
    hook.value = 0x101; /* Thumb code: a native caller can't enter it */
    assert(cfw_plugin_hooks_check(&hook, 1, IMAGE, POOL, 0) == CFW_PLUGIN_BAD_HOOK);
    hook.value = IMAGE; /* past the image */
    assert(cfw_plugin_hooks_check(&hook, 1, IMAGE, POOL, 0) == CFW_PLUGIN_BAD_HOOK);
    hook = hooks[0];
    hook.kind = 6;
    assert(cfw_plugin_hooks_check(&hook, 1, IMAGE, POOL, 0) == CFW_PLUGIN_BAD_HOOK);
    hook.kind = 0;
    assert(cfw_plugin_hooks_check(&hook, 1, IMAGE, POOL, 0) == CFW_PLUGIN_BAD_HOOK);
    hook = hooks[0];
    hook.address += 2;
    assert(cfw_plugin_hooks_check(&hook, 1, IMAGE, POOL, 0) == CFW_PLUGIN_BAD_HOOK);

    /* Trampolines: the last one is usable, one more is not; two calls need two. */
    assert(cfw_plugin_hooks_check(&hooks[2], 1, IMAGE, POOL, CFW_TRAMPOLINES - 1) == 0);
    assert(cfw_plugin_hooks_check(&hooks[2], 1, IMAGE, POOL, CFW_TRAMPOLINES) ==
           CFW_PLUGIN_BAD_HOOK);
    assert(cfw_plugin_hooks_check(&hooks[2], 2, IMAGE, POOL, CFW_TRAMPOLINES - 1) ==
           CFW_PLUGIN_BAD_HOOK);
    /* A pool a BL can't reach from the site (33 MiB up). */
    assert(cfw_plugin_hooks_check(&hooks[2], 1, IMAGE, OSOS + 0x2100000u, 0) ==
           CFW_PLUGIN_BAD_HOOK);
    assert(cfw_plugin_hooks_check(&hooks[0], 1, IMAGE, OSOS + 0x2100000u, 0) == 0);

    /* One bad hook among good ones refuses them all. */
    struct cfw_plugin_hook all[HOOKS];
    memcpy(all, hooks, sizeof hooks);
    all[HOOKS - 1].before ^= 4;
    assert(cfw_plugin_hooks_check(all, HOOKS, IMAGE, POOL, 0) == CFW_PLUGIN_BAD_HOOK);
    uint32_t reference[256];
    memcpy(reference, osos, sizeof osos);
    stock();
    assert(!memcmp(reference, osos, sizeof osos));
}

static void test_store(void)
{
    struct cfw_store store = {.disabled = 1u << 6, .flags = CFW_STORE_LOADING};
    assert(!cfw_store_valid(&store));
    cfw_store_seal(&store);
    assert(cfw_store_valid(&store));
    assert(store.magic == CFW_STORE_MAGIC && store.size == 20 && store.disabled == 1u << 6);
    /* Any change without a new seal, another version, a torn write. */
    struct cfw_store bad = store;
    bad.flags = 0;
    assert(!cfw_store_valid(&bad));
    bad = store;
    bad.version++;
    assert(!cfw_store_valid(&bad));
    memset(&bad, 0, sizeof bad);
    assert(!cfw_store_valid(&bad));

    /* The block may be written while it is empty or holds a record and
     * nothing else; never when anything else is in it. */
    uint8_t block[0x1000] = {0};
    assert(cfw_store_block_ours(block, sizeof block));
    assert(cfw_store_block_ours(block, 0x200));
    memcpy(block, &store, sizeof store);
    assert(cfw_store_block_ours(block, sizeof block));
    block[sizeof store] = 1; /* something after the record */
    assert(!cfw_store_block_ours(block, sizeof block));
    block[sizeof store] = 0;
    block[0xfff] = 1;
    assert(!cfw_store_block_ours(block, sizeof block));
    block[0xfff] = 0;
    block[8] ^= 1; /* a torn record of ours is still ours to replace */
    assert(cfw_store_block_ours(block, sizeof block));
    memcpy(&bad, block, sizeof bad);
    assert(!cfw_store_valid(&bad));
    memset(block, 0, sizeof block);
    memcpy(block, "]ih[", 4); /* some other block of the partition */
    assert(!cfw_store_block_ours(block, sizeof block));
    assert(!cfw_store_block_ours(block, 8)); /* no room for a record */

    /* The watchdog. A start: everything, under LOADING. */
    uint32_t flags = 0xdead;
    assert(cfw_store_start(0, 0, &flags) == CFW_SAFE_NO && flags == CFW_STORE_LOADING);
    /* After one that did not clear it: the menu alone, under SAFE_LOADING. */
    assert(cfw_store_start(CFW_STORE_LOADING, 0, &flags) == CFW_SAFE_MENU &&
           flags == CFW_STORE_SAFE_LOADING);
    /* After a safe one that failed too: nothing, and the flags gone, so the
     * start after that tries everything again. */
    assert(cfw_store_start(CFW_STORE_SAFE_LOADING, 0, &flags) == CFW_SAFE_NOTHING && flags == 0);
    assert(cfw_store_start(CFW_STORE_SAFE_LOADING | CFW_STORE_LOADING, 0, &flags) ==
           CFW_SAFE_NOTHING && flags == 0);
    /* NoPlugins: nothing, whatever the flags, which it clears; other flags stay. */
    assert(cfw_store_start(0, 1, &flags) == CFW_SAFE_NOTHING && flags == 0);
    assert(cfw_store_start(CFW_STORE_LOADING | 0x100, 1, &flags) == CFW_SAFE_NOTHING &&
           flags == 0x100);
    assert(cfw_store_start(0x100, 0, &flags) == CFW_SAFE_NO &&
           flags == (0x100 | CFW_STORE_LOADING));
}

static struct cfw_trace traced(uint8_t phase, uint8_t id, uint8_t sidecar)
{
    struct cfw_trace trace = {0, phase, id, sidecar, 0, 7, {CFW_FAILED_NO, 0, 0, 0}, 0};
    cfw_trace_seal(&trace);
    return trace;
}

static void test_failure(void)
{
    struct cfw_trace trace = traced(CFW_PHASE_INIT, 4, 0), other;
    assert(cfw_trace_valid(&trace));
    /* Noise, as after a power loss: any bit that differs. */
    for (unsigned bit = 0; bit < sizeof trace * 8; bit++) {
        other = trace;
        ((uint8_t *)&other)[bit / 8] ^= (uint8_t)(1u << bit % 8);
        assert(!cfw_trace_valid(&other));
    }
    memset(&other, 0, sizeof other);
    assert(!cfw_trace_valid(&other));
    memset(&other, 0xff, sizeof other);
    assert(!cfw_trace_valid(&other));

    /* The trace counts only when the store says that the last start failed. */
    assert(cfw_failure_of(0, &trace).kind == CFW_FAILED_NO);
    assert(cfw_failure_of(0x100, &trace).kind == CFW_FAILED_NO);
    struct cfw_failure failed = cfw_failure_of(CFW_STORE_LOADING, &trace);
    assert(failed.kind == CFW_FAILED_PLUGIN && failed.id == 4 && !failed.sidecar &&
           failed.phase == CFW_PHASE_INIT);
    trace = traced(CFW_PHASE_READY, 31, 1);
    failed = cfw_failure_of(CFW_STORE_SAFE_LOADING, &trace);
    assert(failed.kind == CFW_FAILED_PLUGIN && failed.id == 31 && failed.sidecar == 1 &&
           failed.phase == CFW_PHASE_READY);
    /* No one to name: the trace is gone, everything was loaded, or it makes no sense. */
    assert(cfw_failure_of(CFW_STORE_LOADING, 0).kind == CFW_FAILED_UNKNOWN);
    for (unsigned phase = 0; phase < 256; phase++) {
        trace = traced((uint8_t)phase, 3, 0);
        int named = phase >= CFW_PHASE_LOAD && phase <= CFW_PHASE_READY;
        assert(cfw_failure_of(CFW_STORE_LOADING, &trace).kind ==
               (named ? CFW_FAILED_PLUGIN : CFW_FAILED_UNKNOWN));
    }
    trace = traced(CFW_PHASE_INIT, 32, 0);
    assert(cfw_failure_of(CFW_STORE_LOADING, &trace).kind == CFW_FAILED_UNKNOWN);

    assert(!cfw_plugin_refused(CFW_PLUGIN_ABSENT) && !cfw_plugin_refused(CFW_PLUGIN_LOADED) &&
           !cfw_plugin_refused(CFW_PLUGIN_DISABLED));
    assert(cfw_plugin_refused(CFW_PLUGIN_REFUSED) && cfw_plugin_refused(CFW_PLUGIN_BAD_HOOK));
}

static void line_is(const struct cfw_failure failure, const char *title, const char *expected)
{
    char out[CFW_LOG_LINE];
    cfw_log_failure(out, title, &failure, "v1.2.3");
    if (strcmp(out, expected)) {
        printf("%s\nnot\n%s\n", out, expected);
        assert(0);
    }
}

static void test_log(void)
{
    char out[CFW_LOG_LINE], file[256];
    const struct cfw_date date = {2026, 12, 5, 338, 4, 0, 9, 7, 59, 0};
    assert(cfw_log_date(out, &date) == 18 && !strcmp(out, "2026-12-05 09:07  "));
    const struct cfw_date never = {65535, 255, 255, 0, 0, 0, 255, 255, 255, 0};
    assert(cfw_log_date(out, &never) <= 20 && strlen(out) <= 20); /* a clock that is noise */

    line_is((struct cfw_failure){CFW_FAILED_PLUGIN, 4, 0, CFW_PHASE_INIT}, "Clicker",
            "Clicker failed as it started (v1.2.3)");
    line_is((struct cfw_failure){CFW_FAILED_PLUGIN, 4, 1, CFW_PHASE_READY}, "Clicker",
            "Clicker's debug file failed once all were loaded (v1.2.3)");
    line_is((struct cfw_failure){CFW_FAILED_PLUGIN, 4, 0, CFW_PHASE_RUN}, "Clicker",
            "Unknown plugin, the start failed (v1.2.3)");
    line_is((struct cfw_failure){CFW_FAILED_UNKNOWN, 0, 0, 0}, "Clicker",
            "Unknown plugin, the start failed (v1.2.3)");
    cfw_log_refusal(out, "Support for FLAC/Opus/Vorbis", 12, "v1.2.3");
    assert(!strcmp(out, "Support for FLAC/Opus/Vorbis was not loaded, reason 12 (v1.2.3)"));
    char longest[200];
    memset(longest, 'v', sizeof longest);
    longest[199] = 0;
    memset(out, 0x55, sizeof out);
    cfw_log_failure(out, longest, &(struct cfw_failure){CFW_FAILED_PLUGIN, 4, 1, CFW_PHASE_HOOKS},
                    longest);
    assert(strlen(out) == CFW_LOG_LINE - 24); /* the date goes before it */

    /* A new file, then lines until the oldest go. Whole ones, and never past the end. */
    memset(file, 0, sizeof file);
    uint32_t used = cfw_log_length(file, sizeof file);
    assert(used == 0 && !cfw_log_has(file, used, "x"));
    for (int n = 0; n < 100; n++) {
        char line[40];
        snprintf(line, sizeof line, "line %d%.*s", n, n % 20, "....................");
        used = cfw_log_add(file, sizeof file, used, line);
        assert(used <= sizeof file && used >= strlen(line));
        assert(!memcmp(file + used - strlen(line), line, strlen(line)));
        assert(!memcmp(file, "line ", 5));
        assert(cfw_log_has(file, used, line));
        memset(file + used, '\n', sizeof file - used); /* as it is written, and read again */
        assert(cfw_log_length(file, sizeof file) == used);
    }
    assert(!cfw_log_has(file, used, "line 0") && used > 180);
    /* Only the end of a line counts, and all of it. */
    strcpy(file, "2026-12-05 09:07  Clicker was not loaded, reason 10 (v1.2.3)\r\nx");
    used = cfw_log_length(file, sizeof file);
    assert(cfw_log_has(file, used, "Clicker was not loaded, reason 10 (v1.2.3)"));
    assert(!cfw_log_has(file, used, "Clicker was not loaded, reason 1"));
    assert(cfw_log_has(file, used, "x"));
    /* One longer than the file is left out; one as long takes its place. */
    char big[300];
    memset(big, 'b', sizeof big);
    big[256] = 0;
    assert(cfw_log_add(file, sizeof file, used, big) == used);
    big[255] = 0;
    assert(cfw_log_add(file, sizeof file, used, big) == 255);
}

static void test_wanted(void)
{
    const uint32_t menu = CFW_PLUGIN_ALWAYS, debug = CFW_PLUGIN_DEBUG;
    for (int failed = 0; failed < 2; failed++) {
        assert(cfw_plugin_wanted(0, 0, CFW_SAFE_NO, failed) && !cfw_plugin_wanted(0, 1, CFW_SAFE_NO, failed));
        assert(cfw_plugin_wanted(menu, 1, CFW_SAFE_NO, failed) && cfw_plugin_wanted(menu, 1, CFW_SAFE_MENU, failed));
        assert(cfw_plugin_wanted(debug, 0, CFW_SAFE_NO, failed) && !cfw_plugin_wanted(debug, 1, CFW_SAFE_NO, failed));
        assert(!cfw_plugin_wanted(0, 0, CFW_SAFE_MENU, failed) && !cfw_plugin_wanted(debug, 1, CFW_SAFE_MENU, failed));
        assert(!cfw_plugin_wanted(menu, 0, CFW_SAFE_NOTHING, failed) &&
               !cfw_plugin_wanted(debug, 0, CFW_SAFE_NOTHING, failed));
    }
    /* After a failed start: the debug plugin too, unless it was the one. */
    assert(cfw_plugin_wanted(debug, 0, CFW_SAFE_MENU, 0) && !cfw_plugin_wanted(debug, 0, CFW_SAFE_MENU, 1));
}

/* A file toolkit/plugin.py wrote, taken as the loader takes it: the header
 * for this firmware and id, the checksum over the rest, every relocation
 * inside the image, and the hooks' kinds and targets (their sites are the
 * build's to check: this memory is not OSOS). */
static int check_file(const char *path, uint32_t firmware, uint32_t id)
{
    static uint32_t file[1 << 18];
    FILE *in = fopen(path, "rb");
    size_t size = in ? fread(file, 1, sizeof file, in) : 0;
    if (in)
        fclose(in);
    struct cfw_plugin_header header;
    if (size < sizeof header)
        return 100;
    memcpy(&header, file, sizeof header);
    uint32_t parent = header.parent;
    int status = cfw_plugin_header_check(&header, firmware, id, 0,
                                         header.flags & CFW_PLUGIN_SIDECAR ? &parent : 0);
    if (status)
        return status;
    size_t body = header.image_size + header.reloc_count * 4 +
                  header.hook_count * sizeof(struct cfw_plugin_hook);
    if (size != sizeof header + body)
        return 101;
    uint32_t *image = file + sizeof header / 4, *relocs = image + header.image_size / 4;
    if (cfw_plugin_crc(0, image, (uint32_t)body) != header.crc32)
        return CFW_PLUGIN_BAD_FILE;
    const struct cfw_plugin_hook *list = (const void *)(relocs + header.reloc_count);
    for (uint32_t i = 0; i < header.hook_count; i++) {
        if (list[i].kind < HOOK_WORD || list[i].kind > HOOK_BRANCH || list[i].address & 3)
            return CFW_PLUGIN_BAD_HOOK;
        if (list[i].kind != HOOK_WORD && (list[i].value & 3 || list[i].value >= header.image_size))
            return CFW_PLUGIN_BAD_HOOK;
    }
    return cfw_plugin_relocate(image, header.image_size, 0x0b400000u, relocs, header.reloc_count);
}

int main(int argc, char **argv)
{
    if (argc == 3) { /* the record for a disabled mask and flags, in hex */
        struct cfw_store store = {.disabled = (uint32_t)strtoul(argv[1], 0, 0),
                                  .flags = (uint32_t)strtoul(argv[2], 0, 0)};
        cfw_store_seal(&store);
        for (size_t i = 0; i < sizeof store; i++)
            printf("%02x", ((const uint8_t *)&store)[i]);
        puts("");
        return 0;
    }
    if (argc == 4) {
        int status = check_file(argv[1], (uint32_t)strtoul(argv[2], 0, 0),
                                (uint32_t)strtoul(argv[3], 0, 0));
        printf("%s: %d\n", argv[1], status);
        return status;
    }
    test_crc();
    test_header();
    test_relocate();
    test_hooks();
    test_hook_refusals();
    test_store();
    test_failure();
    test_wanted();
    test_log();
    puts("plugins: ok");
    return 0;
}
