/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Changes to the stock image, declared next to the code they are for:
 *
 *     PATCH_CALL(OSOS_SOME_CALL, OSOS_SOMETHING, cfw_something);
 *
 * None of this is in the payload. Each one leaves a record in its object's
 * .cfw.hook section, which the build reads (toolkit/compile.py) and the linker
 * drops. A record says what the site holds in the stock osos.bin, and the
 * build refuses to change anything else: a wrong address fails there and not
 * on the iPod. */
#ifndef CFW_PATCH_H
#define CFW_PATCH_H
#include <stdint.h>

/* For a function OSOS calls: its code is ARM, and calls without a switch. */
#define PATCH_ARM __attribute__((target("arm")))

/* toolkit/compile.py RECORD, and its kinds (6 is src/pp/pp.h's). */
struct cfw_hook {
    uint32_t kind;
    uint32_t address;
    uint32_t before, before2; /* the stock word there, and the next */
    uint32_t value;           /* what to put there, */
    char symbol[44];          /* or the function it leads to */
};
_Static_assert(sizeof(struct cfw_hook) == 64, "toolkit/compile.py RECORD");

#define CFW_HOOK_NAME(number) CFW_HOOK_NAME_(number)
#define CFW_HOOK_NAME_(number) cfw_hook_##number
#define CFW_HOOK(what, site, stock, stock2, word, function)                         \
    _Static_assert(sizeof(function) <= sizeof(((struct cfw_hook *)0)->symbol),      \
                   function " is too long a name for a hook");                      \
    __attribute__((section(".cfw.hook"), used, aligned(4)))                         \
    static const struct cfw_hook CFW_HOOK_NAME(__COUNTER__) = {                     \
        .kind = (what), .address = (site), .before = (stock), .before2 = (stock2),  \
        .value = (word), .symbol = function}

/* An ARM BL as it stands at `from`; `condition` is 0xe for always. */
#define CFW_ARM_BL(condition, from, to)                                             \
    ((uint32_t)(condition) << 28 | 0x0b000000u | (((to) - (from) - 8u) >> 2 & 0xffffffu))

/* One word for another. */
#define PATCH_WORD(site, stock, word) CFW_HOOK(1, site, stock, 0, word, "")
/* A pointer in the image (a method in a vtable, a literal) to `function`. */
#define PATCH_POINTER(site, stock, function) CFW_HOOK(2, site, stock, 0, 0, #function)
/* A BL that calls `callee`, to `function`. */
#define PATCH_CALL(site, callee, function) PATCH_CALL_COND(site, 0xe, callee, function)
/* The same of a conditional one (0x1: blne), which keeps its condition. */
#define PATCH_CALL_COND(site, condition, callee, function)                          \
    CFW_HOOK(3, site, CFW_ARM_BL(condition, site, callee), 0, 0, #function)
/* Overwrite a function's first two words (`first`, `second` in stock) with
 * `ldr pc, [pc, #-4]; .word function`. */
#define PATCH_JUMP(site, first, second, function) CFW_HOOK(4, site, first, second, 0, #function)
/* Replace the word at `site` (`stock` there) with a `b` to `function`.
 * On a function's first instruction this makes a wrapper, which runs that
 * instruction itself before it goes on into the stock code. */
#define PATCH_BRANCH(site, stock, function) CFW_HOOK(5, site, stock, 0, 0, #function)

#endif
