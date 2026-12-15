/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Waveform seek bar (waveform.c): ProgressBar's draw, Now Playing's position bars lifted 6 rows and made 6 taller,
 * and, without the additional formats (whose factory notes the paths itself), both calls of the audio source
 * factory. */
#include "patch.h"
#include "bindings.h"
#include "sites.h"

#if defined(OSOS_PROGRESS_BAR_DRAW_SLOT)
PATCH_POINTER(OSOS_PROGRESS_BAR_DRAW_SLOT, OSOS_PROGRESS_BAR_DRAW, cfw_waveform_bar_draw);
PATCH_WORD(OSOS_NP_PROGRESS_BAR_TOP, 207, 201);
PATCH_WORD(OSOS_NP_PROGRESS_BAR_HEIGHT, 28, 34);
PATCH_WORD(OSOS_NP_SCRUB_BAR_TOP, 207, 201);
PATCH_WORD(OSOS_NP_SCRUB_BAR_HEIGHT, 28, 34);
#if !defined(CFW_FEATURE_FORMATS)
PATCH_CALL(OSOS_SOURCE_FACTORY_CALL_A, OSOS_SOURCE_FACTORY, cfw_waveform_source_factory);
PATCH_CALL(OSOS_SOURCE_FACTORY_CALL_B, OSOS_SOURCE_FACTORY, cfw_waveform_source_factory);
#endif
#endif
