/* SPDX-License-Identifier: GPL-3.0-or-later */
/* The plugins' UI resources (plugin_ui.h): the base's stand-in for
 * resources.c, which installs one table the payload is built with. Here the
 * tables come with the plugins as they load. */
#include "plugin_ui.h"

static uint32_t word(const uint8_t *at)
{
    return at[0] | (uint32_t)at[1] << 8 | (uint32_t)at[2] << 16 | (uint32_t)at[3] << 24;
}

uint32_t cfw_splice_apply(const uint8_t *current, uint32_t size, const struct cfw_splice *splice,
                          const uint8_t *block, uint32_t block_size, uint8_t *out)
{
    if (size < 4 || (splice->op != CFW_SPLICE_INSERT && splice->op != CFW_SPLICE_APPEND))
        return 0;
    uint32_t at = size;
    if (splice->op == CFW_SPLICE_INSERT) {
        /* Walk the blocks once per anchor, the anchors in their order, and
         * once more to see the blocks add up to the resource. */
        int found = 0;
        for (uint32_t a = 0; a <= splice->anchor_count && !found; a++) {
            uint32_t position = 4;
            for (uint32_t i = 0; i < word(current); i++) {
                if (position + 8 > size)
                    return 0;
                uint32_t bytes = word(current + position), start = position + 8;
                uint32_t next = (start + bytes + 3) & ~3u;
                if (bytes > size || start + bytes > size || next > size)
                    return 0;
                if (a < splice->anchor_count && bytes >= 0x34 &&
                    word(current + start + 0x30) == splice->anchors[a]) {
                    at = next;
                    found = 1;
                    break;
                }
                position = next;
            }
            if (!found && position != size)
                return 0;
        }
    }
    uint32_t count = word(current) + splice->count;
    for (uint32_t i = 0; i < at; i++)
        out[i] = current[i];
    for (uint32_t i = 0; i < block_size; i++)
        out[at + i] = block[i];
    for (uint32_t i = at; i < size; i++)
        out[block_size + i] = current[i];
    out[0] = (uint8_t)count;
    out[1] = (uint8_t)(count >> 8);
    out[2] = (uint8_t)(count >> 16);
    out[3] = (uint8_t)(count >> 24);
    return size + block_size;
}

#ifndef CFW_HOST_TEST
#include "bank.h"
#include "osos.h"
#include "patch.h"

struct io_buffer {
    uint8_t *data;
    void *allocation;
};

static void buffer_alloc(struct io_buffer *buffer, uint32_t bytes)
{
    OSOS_CALL(OSOS_IO_BUFFER_ALLOC, void *(*)(struct io_buffer *, uint32_t))(buffer, bytes);
}

static void buffer_free(struct io_buffer *buffer)
{
    OSOS_CALL(OSOS_IO_BUFFER_FREE, void *(*)(struct io_buffer *))(buffer);
}

static const struct cfw_plugin_resources *tables[CFW_UI_TABLES];
static uint32_t table_count;

static void splice(void *bank, const struct cfw_splice *item, struct cfw_room room)
{
    uint32_t size = 0;
    const uint8_t *current = osos_resource_get(bank, item->type, item->id, &size);
    const uint8_t *block = cfw_bank_assemble(&item->block, room);
    struct io_buffer out;
    if (!current || !block)
        return;
    buffer_alloc(&out, size + item->block.size);
    if (out.data) {
        uint32_t made = cfw_splice_apply(current, size, item, block, item->block.size, out.data);
        if (made)
            osos_resource_set(bank, item->type, item->id, out.data, made);
        buffer_free(&out);
    }
}

void cfw_ui_add(const struct cfw_plugin_resources *table)
{
    void *bank = osos_resource_bank();
    struct io_buffer scratch = {0, 0};
    if (!bank || table_count >= CFW_UI_TABLES)
        return;
    if (table->scratch)
        buffer_alloc(&scratch, table->scratch);
    struct cfw_room room = {scratch.data, table->scratch};
    cfw_bank_name(table->names, table->name_count);
    cfw_bank_add(bank, table->resources, table->resource_count, room);
    cfw_bank_translate(table->locales, table->locale_count);
    for (uint32_t i = 0; i < table->splice_count; i++)
        splice(bank, &table->splices[i], room);
    if (scratch.data)
        buffer_free(&scratch);
    tables[table_count++] = table;
    cfw_bank_rows_added();
}

/* The n-th resource of all the loaded tables together. */
static const struct cfw_resource *resource_at(uint32_t n)
{
    const struct cfw_plugin_resources *const *table = tables;
    while (table < tables + table_count && n >= (*table)->resource_count)
        n -= (*table++)->resource_count;
    return table < tables + table_count ? &(*table)->resources[n] : 0;
}

/* OSOS's walks over its View templates and, for the fonts' glyphs, over its
 * screens go on through the plugins' (hooks.c), which are all in by then. */
PATCH_ARM const void *cfw_next_template(void *bank, uint32_t *id, uint32_t *size)
{
    return cfw_bank_next(bank, 0x56696577 /* 'View' */, id, size, resource_at);
}

PATCH_ARM const void *cfw_next_screen(void *bank, uint32_t *id, uint32_t *size)
{
    return cfw_bank_next(bank, 0x534c7374 /* 'SLst' */, id, size, resource_at);
}

/* The bank is there, the plugins are not yet: each brings its own. */
void cfw_bank_ready(void *bank)
{
    (void)bank;
}
#endif
