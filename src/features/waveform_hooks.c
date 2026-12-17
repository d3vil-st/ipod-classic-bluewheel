/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Waveform seek bar (waveform.c): ProgressBar's draw, Now Playing's position bars lifted 6 rows and made 6 taller, and the
 * artwork task's call of its queue, which loads the waveforms first, and (without Bluetooth, which does it) disk mode's
 * exit, after which the waveforms are read again. */
#include "patch.h"
#include "bindings.h"
#include "sites.h"

#if defined(OSOS_PROGRESS_BAR_DRAW_SLOT)
PATCH_POINTER(OSOS_PROGRESS_BAR_DRAW_SLOT, OSOS_PROGRESS_BAR_DRAW, cfw_waveform_bar_draw);
PATCH_WORD(OSOS_NP_PROGRESS_BAR_TOP, 207, 201);
PATCH_WORD(OSOS_NP_PROGRESS_BAR_HEIGHT, 28, 34);
PATCH_WORD(OSOS_NP_SCRUB_BAR_TOP, 207, 201);
PATCH_WORD(OSOS_NP_SCRUB_BAR_HEIGHT, 28, 34);
PATCH_CALL(OSOS_ARTWORK_PROCESS_CALL, OSOS_ARTWORK_PROCESS, cfw_waveform_artwork_wake);
#if !defined(CFW_FEATURE_USBDAC) && !defined(CFW_PLUGIN)
/* The I2S device's fill, for the waveform learnt from playback (with the USB DAC, its fill wrapper is the one; a
 * plugin watches the core's). */
PATCH_POINTER(OSOS_I2S_SET_FILL_SLOT, OSOS_I2S_SET_FILL, cfw_waveform_set_fill);
#endif
#if !defined(CFW_LOAD_EXTRA) && !defined(CFW_PLUGIN)
/* DiskMode_Exit's two calls (the disk-mode exit, the database load); with Bluetooth, its wrappers there call us, and
 * a plugin is told by the core */
PATCH_CALL(OSOS_DISK_MODE_EXIT_CALL, OSOS_DISK_MODE_EXIT, cfw_waveform_disk_mode_exit);
PATCH_CALL(OSOS_DISK_MODE_LOAD_CALL, OSOS_DISK_MODE_EXIT, cfw_waveform_disk_mode_exit);
#endif
#endif
