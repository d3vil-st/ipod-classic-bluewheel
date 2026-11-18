/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Framework hooks every 1.3 profile installs: the resource lookup (our
 * rows' texts) and the settings object's get / set (our rows' values and
 * actions). With no rows they only pass through. */

#include "pp.h"
#include "sites.h"

PATCH_BRANCH(OSOS_RESOURCE_LOOKUP, OSOS_RESOURCE_LOOKUP_ENTRY, cfw_lookup);
PATCH_POINTER(OSOS_SETTINGS_GET_SLOT, OSOS_SETTINGS_GET, cfw_settings_get);
PATCH_POINTER(OSOS_SETTINGS_SET_SLOT, OSOS_SETTINGS_SET, cfw_settings_set);
