/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Now Playing without the album art page and the lyrics (1.3, `nowplaying`): Select cycles the
 * scrubber, seeking, the rating and back, the pages the Classic has there.
 * Three tests in the UI script become jumps past them (sites.h). No code. */
#include "pp.h"
#include "sites.h"

PATCH_WORD(OSOS_NP_ART_TEST_A, OSOS_NP_ART_TEST_A_STOCK, OSOS_NP_ART_TEST_A_SKIP);
PATCH_WORD(OSOS_NP_ART_TEST_B, OSOS_NP_ART_TEST_B_STOCK, OSOS_NP_ART_TEST_B_SKIP);
PATCH_WORD(OSOS_NP_LYRICS_TEST_1, OSOS_NP_LYRICS_TEST_1_STOCK, OSOS_NP_LYRICS_TEST_1_SKIP);
PATCH_WORD(OSOS_NP_LYRICS_TEST_2A, OSOS_NP_LYRICS_TEST_2A_STOCK, OSOS_NP_LYRICS_TEST_2A_SKIP);
PATCH_WORD(OSOS_NP_LYRICS_TEST_2B, OSOS_NP_LYRICS_TEST_2B_STOCK, OSOS_NP_LYRICS_TEST_2B_SKIP);
