/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Our UI resources as toolkit/menus.py writes them (ui_resources.c), for the
 * payload (resources.c) and the plugins (plugin_ui.c). bank.h puts them into
 * OSOS's bank. The generator fills the structs by position. */
#ifndef CFW_RESOURCES_H
#define CFW_RESOURCES_H
#include <stdint.h>

struct cfw_resource {
    uint32_t type; /* 'Str ', 'View', ... */
    uint32_t id;
    uint32_t size; /* in the bank */
    /* All of its bytes when it has no segments. With segments, only the bytes
     * that are ours, and the segments say how it goes together, in order: a
     * size alone takes the next of these; a size with CFW_SEGMENT_COPY and
     * then an address copies from there, Apple's bytes in the loaded OSOS
     * image; address 0 is that many zeros. */
    const uint8_t *data;
    const uint32_t *segments;
    uint32_t segment_count;
};
#define CFW_SEGMENT_COPY 0x80000000u

/* A name the bank's users look an ID up by ("CFW_BT_Screen"). */
struct cfw_resource_name {
    const char *name;
    uint32_t id;
};

/* What our Strs say in another language (<ui>.l10n), under the same IDs. */
struct cfw_l10n_entry {
    uint32_t id;
    const char *text;
};
struct cfw_l10n_locale {
    const char *locale; /* as OSOS calls the language's bank: "de_DE" */
    const struct cfw_l10n_entry *entries;
    uint32_t count;
};

/* The IDs the generator gives out (toolkit/resource.py FIRST_ID): none of
 * Apple's is among them. A resource of ours with another ID stands in for the
 * stock one that has it. */
#define CFW_RESOURCE_FIRST_ID 0x0cf00000u
#define CFW_RESOURCE_END_ID   0x0d000000u

/* The payload's tables. */
extern const struct cfw_resource cfw_resources[];
extern const uint32_t cfw_resource_count;
extern const struct cfw_resource_name cfw_resource_names[];
extern const uint32_t cfw_resource_name_count;
extern const struct cfw_l10n_locale cfw_l10n_locales[];
extern const uint32_t cfw_l10n_locale_count;

/* Where the payload puts segmented resources together: the last 64 KiB of
 * what the heap push keeps from Apple's allocator, right under the heap's new
 * start (0x08c00000). Builds without the push have no segments. */
#if defined(CFW_HEAP_PUSH_ONLY)
#ifndef CFW_RESOURCE_SCRATCH /* build.py moves it up past a high section */
#define CFW_RESOURCE_SCRATCH 0x08bf0000u
#endif
#define CFW_RESOURCE_SCRATCH_BYTES 0x10000u
#endif
#endif
