/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "bank.h"
#include "cfw.h"
#include "osos.h"
#include "patch.h"

#define ITEM_TYPE 0x4954454du /* 'ITEM' */
#define STR_TYPE  0x53747220u /* 'Str ' */

/* In place of the bank's own call (hooks.c), which makes the table that
 * resources added at runtime are kept in: after it, ours can go in. */
PATCH_ARM void cfw_bank_opened(void *bank)
{
    osos_resource_open_overrides(bank);
    cfw_bank_ready(bank);
}

const uint8_t *cfw_bank_assemble(const struct cfw_resource *resource, struct cfw_room room)
{
    if (!resource->segments)
        return resource->data;
    if (!room.bytes || resource->size > room.size)
        return 0;
    const uint8_t *ours = resource->data;
    const uint32_t *segment = resource->segments;
    uint8_t *out = room.bytes, *end = out + resource->size;
    for (uint32_t left = resource->segment_count; left; left--) {
        uint32_t size = *segment & ~CFW_SEGMENT_COPY;
        int copied = size != *segment++;
        const uint8_t *from = copied ? (const uint8_t *)(uintptr_t)*segment++ : ours;
        if (size > (uint32_t)(end - out))
            return 0;
        if (!copied)
            ours += size;
        while (size--)
            *out++ = from ? *from++ : 0;
    }
    return out == end ? room.bytes : 0;
}

void cfw_bank_add(void *bank, const struct cfw_resource *resources, uint32_t count,
                  struct cfw_room room)
{
    for (const struct cfw_resource *resource = resources; resource < resources + count; resource++) {
        const uint8_t *bytes = cfw_bank_assemble(resource, room);
        if (bytes)
            osos_resource_set(bank, resource->type, resource->id, bytes, resource->size);
    }
}

void cfw_bank_name(const struct cfw_resource_name *names, uint32_t count)
{
    while (count--) {
        osos_resource_register(names->name, names->id);
        names++;
    }
}

void cfw_bank_rows_added(void)
{
    osos_menu_items_register(ITEM_TYPE);
}

/* --- translations ---------------------------------------------------------- */

/* A node of the resource manager's std::map from a language to its bank, as
 * the C++ library lays it out. The map's own node (`manager` + 0x20) is the
 * root's parent, and its `left` is the first language's. */
struct language {
    uint32_t colour;
    struct language *parent, *left, *right;
    const char *locale;
    void *bank;
};
#define LANGUAGE_DEPTH 16 /* far more than the 20-odd languages make */

/* Resource_Get looks into a bank's overrides (+0x18) before the bank's own
 * strings, and the language's bank comes before the main one: with our
 * translations there, our rows follow Settings > Language as Apple's do. What
 * a language lacks stays English, the main bank's. */
static void translate_bank(void *bank, const struct cfw_l10n_locale *locale)
{
    if (!((void **)bank)[0x18 / 4])
        osos_resource_open_overrides(bank);
    for (uint32_t i = 0; i < locale->count; i++) {
        const char *text = locale->entries[i].text;
        uint32_t size = 0;
        while (text[size++])
            ;
        osos_resource_set(bank, STR_TYPE, locale->entries[i].id, text, size);
    }
}

static void translate_languages(const struct language *language, unsigned int depth,
                                const struct cfw_l10n_locale *locales, uint32_t count)
{
    if (!language || !depth)
        return;
    translate_languages(language->left, depth - 1, locales, count);
    for (uint32_t i = 0; language->bank && i < count; i++)
        if (cfw_string_equal(language->locale, locales[i].locale))
            translate_bank(language->bank, &locales[i]);
    translate_languages(language->right, depth - 1, locales, count);
}

void cfw_bank_translate(const struct cfw_l10n_locale *locales, uint32_t count)
{
    uintptr_t manager = *(volatile uintptr_t *)OSOS_RESOURCE_MANAGER;
    const struct language *map = manager ? *(struct language **)(manager + 0x20) : 0;
    const struct language *root = map ? map->left : 0;
    if (!count || !root || root == map) /* no language is there */
        return;
    for (unsigned int up = 0; root->parent != map; up++) {
        root = root->parent;
        if (!root || up == LANGUAGE_DEPTH)
            return;
    }
    translate_languages(root, LANGUAGE_DEPTH, locales, count);
}

/* --- walks ------------------------------------------------------------------ */

static int is_ours(uint32_t id)
{
    return id >= CFW_RESOURCE_FIRST_ID && id < CFW_RESOURCE_END_ID;
}

const void *cfw_bank_next(void *bank, uint32_t type, uint32_t *id, uint32_t *size,
                          cfw_bank_list *ours)
{
    const struct cfw_resource *resource;
    uint32_t last = is_ours(*id) ? *id : 0; /* the one of ours the walk is at */
    if (!last) {
        const void *stock = osos_resource_next(bank, id, size);
        if (stock)
            return stock;
    }
    for (uint32_t n = 0; (resource = ours(n)); n++) {
        /* One with a stock ID came with the stock ones. */
        if (resource->type != type || !is_ours(resource->id))
            continue;
        if (last) { /* seen already, up to and with the last */
            if (resource->id == last)
                last = 0;
            continue;
        }
        uint32_t bytes = 0;
        const void *data = osos_resource_get(bank, type, resource->id, &bytes);
        if (data) { /* else it did not go in: OSOS aborts on a screen it can't load */
            *id = resource->id;
            *size = bytes;
            return data;
        }
    }
    return 0;
}
