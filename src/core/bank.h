/* SPDX-License-Identifier: GPL-3.0-or-later */
/* OSOS's resource bank: putting our resources (resources.h) in, and OSOS's
 * walks over it going on through them. Shared by the payload's table
 * (resources.c) and the plugins' (plugin_ui.c). */
#ifndef CFW_BANK_H
#define CFW_BANK_H
#include "resources.h"

/* resources.c, plugin_ui.c: OSOS has just opened its bank, and our resources
 * can go in. */
void cfw_bank_ready(void *bank);

/* Room to put segmented resources together in. */
struct cfw_room {
    uint8_t *bytes;
    uint32_t size;
};

/* All of `resource`'s bytes: its own, or put together in `room`. 0 when they
 * do not fit there or its segments do not add up. */
const uint8_t *cfw_bank_assemble(const struct cfw_resource *resource, struct cfw_room room);

void cfw_bank_add(void *bank, const struct cfw_resource *resources, uint32_t count,
                  struct cfw_room room);
void cfw_bank_name(const struct cfw_resource_name *names, uint32_t count);
void cfw_bank_translate(const struct cfw_l10n_locale *locales, uint32_t count);
/* After ITEM tables came or changed: OSOS looks up again which rows show. */
void cfw_bank_rows_added(void);

/* The n-th of our resources, 0 past the last. */
typedef const struct cfw_resource *cfw_bank_list(uint32_t n);

/* OSOS's Resource_Next, for one type: from *id to the next resource, first
 * the stock ones and then `ours`, as the bank has them. */
const void *cfw_bank_next(void *bank, uint32_t type, uint32_t *id, uint32_t *size,
                          cfw_bank_list *ours);
#endif
