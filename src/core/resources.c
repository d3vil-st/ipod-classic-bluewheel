/* SPDX-License-Identifier: GPL-3.0-or-later */
/* The payload's own UI resources, all in one table it is built with. A
 * plugins' base has plugin_ui.c in this file's place. */
#include "bank.h"
#include "patch.h"

#if defined(CFW_FEATURE_BT_STATUSBAR)
void cfw_statusbar_reset(void); /* statusbar.c */
#endif

void cfw_bank_ready(void *bank)
{
    struct cfw_room room = {0, 0};
#if defined(CFW_RESOURCE_SCRATCH)
    room = (struct cfw_room){(uint8_t *)CFW_RESOURCE_SCRATCH, CFW_RESOURCE_SCRATCH_BYTES};
#endif
#if defined(CFW_FEATURE_BT_STATUSBAR)
    cfw_statusbar_reset();
#endif
    cfw_bank_name(cfw_resource_names, cfw_resource_name_count);
    cfw_bank_add(bank, cfw_resources, cfw_resource_count, room);
    cfw_bank_translate(cfw_l10n_locales, cfw_l10n_locale_count);
    cfw_bank_rows_added();
}

static const struct cfw_resource *resource_at(uint32_t n)
{
    return n < cfw_resource_count ? &cfw_resources[n] : 0;
}

/* OSOS registers its View templates by walking them. */
PATCH_ARM const void *cfw_next_template(void *bank, uint32_t *id, uint32_t *size)
{
    return cfw_bank_next(bank, 0x56696577 /* 'View' */, id, size, resource_at);
}

/* FontPreflight_Step builds every SLst screen once, so each font learns the
 * characters its text can show, then bakes the fonts: a character no visited
 * screen needs is never drawn (UI.md "Characters OSOS draws"). */
PATCH_ARM const void *cfw_next_screen(void *bank, uint32_t *id, uint32_t *size)
{
    return cfw_bank_next(bank, 0x534c7374 /* 'SLst' */, id, size, resource_at);
}
