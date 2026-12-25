/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Additional formats (formats.c): the DSP driver's entry, its load of the AAC program and its memory-map call; and
 * both calls to OSOS's audio source factory, which get our sources for the files they play; and the decoded sound's
 * write into the mixer's ring. */
#include "patch.h"
#include "bindings.h"
#include "sites.h"

#if defined(OSOS_SM1_SUBMIT) && defined(OSOS_SM1_MEMMAP_CALL) && defined(OSOS_SM1_LOAD_AAC_MAIN_CALL)
PATCH_CALL(OSOS_SM1_LOAD_AAC_MAIN_CALL, OSOS_SM1_LOAD_IMAGE, cfw_formats_load_main);
PATCH_BRANCH(OSOS_SM1_SUBMIT, OSOS_SM1_SUBMIT_ENTRY, cfw_formats_submit_entry);
PATCH_CALL(OSOS_SM1_MEMMAP_CALL, OSOS_SM1_SET_MEMMAP, cfw_formats_set_memmap);
PATCH_CALL(OSOS_AUDIO_RING_WRITE_CALL, OSOS_AUDIO_RING_WRITE, cfw_formats_ring_write);
PATCH_CALL(OSOS_SOURCE_FACTORY_CALL_A, OSOS_SOURCE_FACTORY, cfw_formats_source_factory);
PATCH_CALL(OSOS_SOURCE_FACTORY_CALL_B, OSOS_SOURCE_FACTORY, cfw_formats_source_factory);
/* What the iPod tells a computer it plays (codecs.c). */
PATCH_CALL(OSOS_SYSINFO_CODECS_CLOSE_CALL, OSOS_PLIST_CLOSE_DICT, cfw_formats_codecs_close);
#endif
