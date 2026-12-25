/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Framework hooks every profile installs. Feature hooks live with the
 * feature code. */
#include "patch.h"
#include "bindings.h"
#include "sites.h"

#if defined(CFW_HEAP_PUSH_ONLY)
/* Heap push (bt profile): both heap-base literals move from the native heap
 * base to 0x08c00000, so Apple's allocator leaves CFW_EXTRA_LOAD_ADDR ..
 * 0x08c00000 to us (extra.h, resources.h). */
#include "extra.h"
#ifndef CFW_HEAP_PUSH_TO /* build.py moves it up past a high section */
#define CFW_HEAP_PUSH_TO 0x08c00000u
#endif
PATCH_WORD(OSOS_HEAP_REGION_BASE_LITERAL, OSOS_NATIVE_HEAP_BASE, CFW_HEAP_PUSH_TO);
PATCH_WORD(OSOS_RUNTIME_HEAP_BASE_LITERAL, OSOS_NATIVE_HEAP_BASE, CFW_HEAP_PUSH_TO);
#elif defined(CFW_PLUGINS)
/* The plugins' base leaves the heap where it is, but for the loader's record
 * (plugin.h struct cfw_trace) at its old start. */
#include "plugin.h"
PATCH_WORD(OSOS_HEAP_REGION_BASE_LITERAL, OSOS_NATIVE_HEAP_BASE,
           OSOS_NATIVE_HEAP_BASE + CFW_TRACE_ROOM);
PATCH_WORD(OSOS_RUNTIME_HEAP_BASE_LITERAL, OSOS_NATIVE_HEAP_BASE,
           OSOS_NATIVE_HEAP_BASE + CFW_TRACE_ROOM);
#endif

/* The resource bank: ours go in as it opens (bank.c), and OSOS's walk over
 * the View templates goes on through them. */
PATCH_CALL(OSOS_RESOURCE_INIT_CALL, OSOS_RESOURCE_BANK_INIT_OVERRIDES, cfw_bank_opened);
PATCH_CALL(OSOS_RESOURCE_NEXT_TEMPLATE_CALL, OSOS_RESOURCE_NEXT, cfw_next_template);
#if defined(OSOS_FONT_PREFLIGHT_SCREEN_NEXT_CALL)
/* ...and so does the font preflight's over the screens: our text gets its
 * glyphs there. */
PATCH_CALL(OSOS_FONT_PREFLIGHT_SCREEN_NEXT_CALL, OSOS_RESOURCE_NEXT, cfw_next_screen);
#endif

/* Boot code of ours, where OSOS loads its preferences (settings.S). */
PATCH_CALL(OSOS_PREFERENCES_LOAD_CALL, OSOS_PREFERENCES_LOAD, cfw_preferences_hook);

/* The Settings screen: what its rows do (its class has the handler in two
 * vtables) and what its model answers. */
PATCH_POINTER(OSOS_SETTINGS_ACTION_SLOT, OSOS_SETTINGS_ACTION, cfw_settings_action);
PATCH_POINTER(OSOS_SETTINGS_SECONDARY_ACTION_SLOT, OSOS_SETTINGS_ACTION, cfw_settings_action);
PATCH_POINTER(OSOS_SETTINGS_PROPERTY_SLOT, OSOS_SETTINGS_PROPERTY, cfw_settings_property);
