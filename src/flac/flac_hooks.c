/* SPDX-License-Identifier: GPL-3.0-or-later */
/* FLAC tracks: both calls to OSOS's audio source factory go through
 * cfw_flac_source_factory (flac_source.c, in the high section), which builds a
 * FLAC source for ".flac" paths and calls the factory for everything else.
 * Both firmwares (2.0.4, 1.1.2). */
#include "patch.h"
#include "bindings.h"
#include "sites.h"

#if defined(OSOS_SOURCE_FACTORY_CALL_A)
PATCH_CALL(OSOS_SOURCE_FACTORY_CALL_A, OSOS_SOURCE_FACTORY, cfw_flac_source_factory);
PATCH_CALL(OSOS_SOURCE_FACTORY_CALL_B, OSOS_SOURCE_FACTORY, cfw_flac_source_factory);
#endif
