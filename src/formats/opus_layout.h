/* SPDX-License-Identifier: GPL-3.0-or-later */
/* The Opus program's memory as the ARM sees it: where a packet goes and where the decoder keeps its state.
   Written by the program's generator (python3 -m toolkit.sm1 layout opus <this file>): the two must come
   from the same run. */
#ifndef OPUS_LAYOUT_H
#define OPUS_LAYOUT_H
#define SM1P_MAGIC 0x51314d53u
#define SM1P_MAX_BYTES 1275
#define SM1P_Y_FLAG 0x1d8f
#define SM1P_X_PKT 0x50
#define SM1P_PKT_PAD 16
#define SM1P_PKT_AFTER 32
#define SM1P_X_LENGTH 0x1eab
#define SM1P_X_END 0x1eb7
#define SM1P_Y_CH 0x2055  /* the channels the frame codes: 1 or 2 */
#define SM1P_Y_PF_PERIOD 0x206b
#define SM1P_Y_PF_GAIN 0x206e
#define SM1P_Y_PF_TAPSET 0x2070
#define SM1P_Y_PF_PERIOD_OLD 0x206c
#define SM1P_Y_PF_GAIN_OLD 0x206d
#define SM1P_Y_PF_TAPSET_OLD 0x206f
#define SM1P_Y_ST_RNG_LO 0x2071
#define SM1P_Y_ST_RNG_HI 0x2072
#define SM1P_Y_PREV_N 0x208a
#define SM1P_Y_RING 0x2089
#define SM1P_Y_CHAN 0x208d
#define SM1P_X_OLD_E 0x1e02  /* 42 words */
#define SM1P_X_OLD_LOGE 0x1e2c  /* 42 words */
#define SM1P_X_OLD_LOGE2 0x1e56  /* 42 words */
#endif
