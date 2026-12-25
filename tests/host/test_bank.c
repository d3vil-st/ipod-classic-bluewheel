/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Our resources in OSOS's bank (src/core/bank.c) and the menu rows the
 * payload changes there (src/core/ui.c), over a bank of the test's own. */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "bindings.h"

static void open_overrides(void *bank);
static const void *stock_next(void *bank, uint32_t *id, uint32_t *size);
static void register_type(uint32_t type);
static int set_visible(uint32_t item, uint32_t visible);
struct osos_string;
static uint32_t *name_slot(uintptr_t map, struct osos_string *name);
static uintptr_t manager_word;
#define OSOS_RESOURCE_BANK_INIT_OVERRIDES ((uintptr_t)open_overrides)
#define OSOS_RESOURCE_NEXT ((uintptr_t)stock_next)
#define OSOS_MENU_ITEMS_REGISTER_TYPE ((uintptr_t)register_type)
#define OSOS_MENU_ITEM_SET_VISIBLE ((uintptr_t)set_visible)
#define OSOS_RESOURCE_NAME_SLOT ((uintptr_t)name_slot)
#define OSOS_RESOURCE_NAME_MAP 0x1234u
#define OSOS_RESOURCE_MANAGER ((uintptr_t)&manager_word)
/* The host has no ARM mode. */
#define CFW_PATCH_H
#define PATCH_ARM
#include "../../src/core/bank.c"
#include "../../src/core/ui.c"

/* --- the bank ---------------------------------------------------------------- */

enum { VIEW = 0x56696577, SLST = 0x534c7374 };
static struct entry {
    void *bank;
    uint32_t type, id, size;
    _Alignas(8) uint8_t data[1024];
} entries[64];
static unsigned int entry_count, refuse; /* refuse: an ID that does not go in */
static char main_bank[64];

static struct entry *find(void *bank, uint32_t type, uint32_t id)
{
    for (unsigned int i = 0; i < entry_count; i++)
        if (entries[i].bank == bank && entries[i].type == type && entries[i].id == id)
            return &entries[i];
    return 0;
}

void *fake_resource_bank(void) { return main_bank; }

void *fake_resource_get(void *bank, uint32_t type, uint32_t id, uint32_t *size)
{
    struct entry *entry = find(bank, type, id);
    if (entry)
        *size = entry->size;
    return entry ? entry->data : 0;
}

void fake_resource_set(void *bank, uint32_t type, uint32_t id, const void *data, uint32_t size)
{
    if (id == refuse)
        return;
    struct entry *entry = find(bank, type, id);
    if (!entry)
        entry = &entries[entry_count++];
    assert(size <= sizeof entry->data && entry_count <= 64);
    *entry = (struct entry){bank, type, id, size, {0}};
    memcpy(entry->data, data, size);
}

static const uint32_t stock_ids[] = {5, 9};
static const void *stock_next(void *bank, uint32_t *id, uint32_t *size)
{
    assert(bank == main_bank);
    for (unsigned int i = 0; i < 2; i++)
        if (stock_ids[i] > *id) {
            *id = stock_ids[i];
            *size = 1;
            return "s";
        }
    return 0;
}

static unsigned int registered, ready;
static void register_type(uint32_t type) { registered += type == ITEM_TYPE; }
void cfw_bank_ready(void *bank) { ready += bank == main_bank && ((void **)bank)[6] != 0; }

static uint32_t slots[4];
static char names[4][32];
static unsigned int name_count, strings_alive;
void fake_string_init(struct osos_string *string, const char *text)
{
    string->heap = strcpy(names[name_count], text);
    strings_alive++;
}
void fake_string_destroy(struct osos_string *string) { strings_alive--; (void)string; }
static uint32_t *name_slot(uintptr_t map, struct osos_string *name)
{
    assert(map == 0x1234 && name->heap == names[name_count]);
    return &slots[name_count++];
}

/* --- its languages -------------------------------------------------------------- */

static void *banks[9][8];
static unsigned int opened;
static void open_overrides(void *bank)
{
    assert(!((void **)bank)[6]);
    ((void **)bank)[6] = bank;
    opened++;
}

static struct language map, nodes[9];

/* A balanced tree of nodes[first..last], in order. */
static struct language *grow(int first, int last, struct language *parent)
{
    if (first > last)
        return 0;
    int middle = (first + last) / 2;
    struct language *node = &nodes[middle];
    node->parent = parent;
    node->left = grow(first, middle - 1, node);
    node->right = grow(middle + 1, last, node);
    return node;
}

static void test_translations(void)
{
    static const char *const locales[9] = {"cs_CZ", "da_DK", "de_DE", "en_US", "es_ES",
                                           "fr_FR", "it_IT", "ja_JP", "zh_TW"};
    static uintptr_t resource_manager[8];
    const struct cfw_l10n_entry german[] = {{100, "Ja"}, {101, ""}}, chinese[] = {{100, "\346\230\257"}};
    const struct cfw_l10n_entry czech[] = {{100, "Ano"}}, none[] = {{100, "?"}};
    const struct cfw_l10n_locale tables[] = {
        {"zh_TW", chinese, 1}, {"de_DE", german, 2}, {"cs_CZ", czech, 1}, {"xx_XX", none, 1}};

    cfw_bank_translate(tables, 4); /* no manager yet */
    manager_word = (uintptr_t)resource_manager;
    cfw_bank_translate(tables, 4); /* no map */
    *(struct language **)(manager_word + 0x20) = &map;
    map.left = &map;
    cfw_bank_translate(tables, 4); /* an empty one */
    assert(!opened);

    for (int count = 1; count <= 9; count++) {
        entry_count = opened = 0;
        memset(banks, 0, sizeof banks);
        for (int i = 0; i < 9; i++)
            nodes[i] = (struct language){.locale = locales[i], .bank = banks[i]};
        banks[2][6] = banks[2]; /* has its overrides already */
        /* The map's own root pointer is not relied on. */
        map.parent = (struct language *)1;
        struct language *root = grow(0, count - 1, &map);
        while (root->left)
            root = root->left;
        map.left = root;
        cfw_bank_translate(tables, 4);
        assert(entry_count == 1u + (count > 2 ? 2 : 0) + (count > 8 ? 1 : 0));
        assert(opened == 1u + (count > 8));
        struct entry *entry = find(banks[0], STR_TYPE, 100);
        assert(entry && entry->size == 4 && !strcmp((char *)entry->data, "Ano"));
        if (count > 2) {
            assert(find(banks[2], STR_TYPE, 100)->size == 3);
            assert(find(banks[2], STR_TYPE, 101)->size == 1);
        }
        if (count > 8)
            assert(!strcmp((char *)find(banks[8], STR_TYPE, 100)->data, "\346\230\257"));
    }
    cfw_bank_translate(tables, 0);
}

/* --- resources ------------------------------------------------------------------- */

#define OURS CFW_RESOURCE_FIRST_ID
/* A resource by its position in the table is told by its bytes. */
static const struct cfw_resource table[] = {
    {VIEW, OURS + 1, 2, (const uint8_t *)"v1", 0, 0},
    {SLST, OURS + 2, 2, (const uint8_t *)"s2", 0, 0},
    {VIEW, 9, 2, (const uint8_t *)"o9", 0, 0}, /* in a stock one's place */
    {VIEW, OURS + 3, 2, (const uint8_t *)"v3", 0, 0},
    {SLST, OURS + 4, 2, (const uint8_t *)"s4", 0, 0},
    {VIEW, OURS + 5, 2, (const uint8_t *)"v5", 0, 0},
};
static const struct cfw_resource *table_at(uint32_t n)
{
    return n < sizeof table / sizeof table[0] ? &table[n] : 0;
}

static void walk(uint32_t type, const char *expected)
{
    char seen[64] = "";
    uint32_t id = 0, size = 0;
    const char *data;
    while ((data = cfw_bank_next(main_bank, type, &id, &size, table_at))) {
        strncat(seen, data, size);
        strcat(seen, " ");
        assert(strlen(seen) < 40);
    }
    assert(!strcmp(seen, expected));
}

static void test_walks(void)
{
    struct cfw_room none = {0, 0};
    entry_count = 0;
    refuse = OURS + 3;
    cfw_bank_add(main_bank, table, 6, none);
    refuse = 0;
    walk(VIEW, "s s v1 v5 "); /* v3 did not go in */
    walk(SLST, "s s s2 s4 ");
    walk(STR_TYPE, "s s ");
}

static void test_assemble(void)
{
    static uint8_t bytes[16];
    struct cfw_room room = {bytes, sizeof bytes}, small = {bytes, 7}, none = {0, 0};
    const struct cfw_resource whole = {VIEW, 1, 3, (const uint8_t *)"abc", 0, 0};
    assert(cfw_bank_assemble(&whole, none) == whole.data);

    /* Addresses are 32 bits: only zeros can be copied on a 64-bit host, or a
     * place it lends us below 4 GiB. */
    static const uint32_t segments[] = {2, 3 | CFW_SEGMENT_COPY, 0, 1, 2 | CFW_SEGMENT_COPY, 0};
    struct cfw_resource parts = {VIEW, 2, 8, (const uint8_t *)"xyz", segments, 4};
    memset(bytes, 0xee, sizeof bytes);
    assert(cfw_bank_assemble(&parts, room) == bytes);
    assert(!memcmp(bytes, "xy\0\0\0z\0\0\xee", 9));
    assert(!cfw_bank_assemble(&parts, small) && !cfw_bank_assemble(&parts, none));
    parts.size = 9; /* the segments make less */
    assert(!cfw_bank_assemble(&parts, room));
    parts.size = 7; /* and more: nothing is written past it */
    memset(bytes, 0xee, sizeof bytes);
    assert(!cfw_bank_assemble(&parts, room) && bytes[7] == 0xee);
}

static void test_names(void)
{
    const struct cfw_resource_name list[] = {{"CFW_A", 7}, {"CFW_B", 8}};
    cfw_bank_name(list, 2);
    assert(name_count == 2 && slots[0] == 7 && slots[1] == 8 && !strings_alive);
    assert(!strcmp(names[1], "CFW_B"));
    cfw_bank_opened(main_bank);
    assert(ready == 1); /* after the overrides table is there */
    cfw_bank_rows_added();
    assert(registered == 1);
}

/* --- rows -------------------------------------------------------------------------- */

static unsigned int list_changed, item_changed, setter_knows;
static void notify(void *model, uint32_t type, uint32_t item)
{
    (void)model;
    assert(item == 77);
    list_changed += type == LIST_TYPE;
    item_changed += type == OSOS_NOTIFY_NONE;
}
void *fake_ui_resources(void)
{
    static void *methods[0x58 / 4 + 1];
    static void **object = methods;
    methods[0x58 / 4] = (void *)notify;
    return &object;
}
static int set_visible(uint32_t item, uint32_t visible) { (void)visible; return item == 77 && setter_knows; }

static void test_rows(void)
{
    static uint32_t items[1 + 2 * 0xa0 / 4] = {2};
    const uint32_t labels[] = {0x111, 0x222};
    const struct cfw_ui_action row = {50, 1, 77, 2, labels}, past = {50, 2, 77, 2, labels};
    entry_count = 0;
    fake_resource_set(main_bank, ITEM_TYPE, 50, items, sizeof items);
    const uint32_t *second = (uint32_t *)find(main_bank, ITEM_TYPE, 50)->data + 1 + 0xa0 / 4 + 2;

    cfw_ui_status(&row, 1);
    assert(second[0x68 / 4] == 0x222 && item_changed == 1);
    cfw_ui_status(&row, 2); /* no such status */
    assert(second[0x68 / 4] == 0x222 && item_changed == 1);

    cfw_ui_show(&row, 0); /* hidden already */
    assert(!list_changed && item_changed == 1);
    cfw_ui_show(&row, 5);
    assert(second[0x64 / 4] == 1 && list_changed == 1 && item_changed == 2);
    setter_knows = 1; /* it writes the word and tells the lists itself */
    cfw_ui_show(&row, 0);
    assert(second[0x64 / 4] == 1 && list_changed == 1 && item_changed == 2);

    cfw_ui_show(0, 1);
    cfw_ui_show(&past, 1);
    struct entry *table_entry = find(main_bank, ITEM_TYPE, 50);
    for (unsigned int i = sizeof items; i < sizeof table_entry->data; i++)
        assert(!table_entry->data[i]);
}

int main(void)
{
    assert(cfw_string_equal("CFW_A", "CFW_A") && cfw_string_equal("", ""));
    assert(!cfw_string_equal("CFW_A", "CFW_AB") && !cfw_string_equal("CFW_AB", "CFW_A"));
    assert(!cfw_string_equal(0, "") && !cfw_string_equal("", "x"));
    test_translations();
    test_walks();
    test_assemble();
    test_names();
    test_rows();
    puts("ok");
    return 0;
}
