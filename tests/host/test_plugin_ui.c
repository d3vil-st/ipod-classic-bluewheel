/* SPDX-License-Identifier: GPL-3.0-or-later */
/* A plugin's splices (src/core/plugin_ui.c cfw_splice_apply) on the host: a
 * block into a block list after its anchor, records onto a counted list, and
 * what is not such a list left alone. With arguments, one splice of files,
 * for tests/test_plugins.py to hold against the menu generator's own lists:
 *
 *     test_plugin_ui <op> <count> <list file> <block file> [anchor...]   -> hex
 */
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../../src/core/plugin_ui.c"

static void put(uint8_t *at, uint32_t value)
{
    memcpy(at, &value, 4);
}

/* A block list of `count` blocks of 0x38 data bytes, each with its item
 * (word 0x30) 100 + its index; one more of 5 bytes (padded) at the end. */
static uint32_t list(uint8_t *out, uint32_t count)
{
    uint32_t at = 4;
    put(out, count + 1);
    for (uint32_t i = 0; i < count; i++) {
        put(out + at, 0x38);
        put(out + at + 4, 0);
        memset(out + at + 8, (int)(0x10 + i), 0x38);
        put(out + at + 8 + 0x30, 100 + i);
        at += 8 + 0x38;
    }
    put(out + at, 5);
    put(out + at + 4, 7);
    memcpy(out + at + 8, "short\0\0", 8);
    return at + 16;
}

static void test_insert(void)
{
    uint8_t current[512], out[640], block[8 + 0x38];
    uint32_t size = list(current, 3);
    put(block, 0x38);
    put(block + 4, 0);
    memset(block + 8, 0xee, 0x38);
    put(block + 8 + 0x30, 999);

    /* After item 101: between the second and the third block. */
    const uint32_t after_101[] = {101};
    struct cfw_splice splice = {CFW_SPLICE_INSERT, 0, 0, after_101, 1, {0}, 1};
    uint32_t made = cfw_splice_apply(current, size, &splice, block, sizeof block, out);
    assert(made == size + sizeof block);
    assert(word(out) == 5);
    uint32_t second_end = 4 + 2 * 0x40;
    assert(!memcmp(out + 4, current + 4, second_end - 4));
    assert(!memcmp(out + second_end, block, sizeof block));
    assert(!memcmp(out + second_end + sizeof block, current + second_end, size - second_end));

    /* The first anchor the list has wins, in the anchors' order, not the list's. */
    const uint32_t first_of[] = {555, 102, 100};
    splice.anchors = first_of;
    splice.anchor_count = 3;
    made = cfw_splice_apply(current, size, &splice, block, sizeof block, out);
    assert(made && word(out + 4 + 3 * 0x40 + 8 + 0x30) == 999);

    /* None of them there (the other plugin is not on the iPod): at the end. */
    const uint32_t absent[] = {555, 556};
    splice.anchors = absent;
    splice.anchor_count = 2;
    made = cfw_splice_apply(current, size, &splice, block, sizeof block, out);
    assert(made == size + sizeof block && !memcmp(out + 4, current + 4, size - 4));
    assert(!memcmp(out + size, block, sizeof block) && word(out) == 5);
    splice.anchor_count = 0;
    assert(cfw_splice_apply(current, size, &splice, block, sizeof block, out) == made);

    /* The short last block's data is no item to anchor on, whatever follows it. */
    const uint32_t junk[] = {0x74726f68};
    splice.anchors = junk;
    splice.anchor_count = 1;
    made = cfw_splice_apply(current, size, &splice, block, sizeof block, out);
    assert(made && !memcmp(out + size, block, sizeof block));

    /* Not a block list: a count past the data, a block past the end, bytes
     * left over. Nothing comes out. */
    uint8_t bad[512];
    memcpy(bad, current, size);
    put(bad, 9);
    splice.anchors = after_101;
    assert(cfw_splice_apply(bad, size, &splice, block, sizeof block, out) != 0); /* anchor found first */
    splice.anchors = absent;
    splice.anchor_count = 2;
    assert(cfw_splice_apply(bad, size, &splice, block, sizeof block, out) == 0);
    memcpy(bad, current, size);
    put(bad + 4, 0x4000);
    assert(cfw_splice_apply(bad, size, &splice, block, sizeof block, out) == 0);
    assert(cfw_splice_apply(current, size + 4, &splice, block, sizeof block, out) == 0);
    assert(cfw_splice_apply(current, 2, &splice, block, sizeof block, out) == 0);
}

static void test_append(void)
{
    uint8_t current[64] = {0}, out[128];
    const uint8_t records[] = "two records";
    put(current, 3);
    memset(current + 4, 0x5a, 30);
    struct cfw_splice splice = {CFW_SPLICE_APPEND, 0, 0, 0, 0, {0}, 2};
    uint32_t made = cfw_splice_apply(current, 34, &splice, records, sizeof records, out);
    assert(made == 34 + sizeof records && word(out) == 5);
    assert(!memcmp(out + 4, current + 4, 30) && !memcmp(out + 34, records, sizeof records));
    splice.op = 3;
    assert(cfw_splice_apply(current, 34, &splice, records, sizeof records, out) == 0);
}

static uint32_t file(const char *path, uint8_t *into, uint32_t room)
{
    FILE *in = fopen(path, "rb");
    uint32_t size = in ? (uint32_t)fread(into, 1, room, in) : 0;
    if (in)
        fclose(in);
    return size;
}

int main(int argc, char **argv)
{
    if (argc >= 5) {
        static uint8_t current[1 << 16], block[1 << 16], out[1 << 17];
        uint32_t anchors[16], count = 0;
        for (int i = 5; i < argc && count < 16; i++)
            anchors[count++] = (uint32_t)strtoul(argv[i], 0, 0);
        struct cfw_splice splice = {(uint32_t)strtoul(argv[1], 0, 0), 0, 0, anchors, count, {0},
                                    (uint32_t)strtoul(argv[2], 0, 0)};
        uint32_t size = file(argv[3], current, sizeof current);
        uint32_t block_size = file(argv[4], block, sizeof block);
        uint32_t made = cfw_splice_apply(current, size, &splice, block, block_size, out);
        for (uint32_t i = 0; i < made; i++)
            printf("%02x", out[i]);
        puts("");
        return made ? 0 : 1;
    }
    test_insert();
    test_append();
    puts("plugin ui: ok");
    return 0;
}
