/* SPDX-License-Identifier: GPL-3.0-or-later */
/* The DSP's Vorbis program as the ARM sees it: where a block's residues go, the operation list's codes and
   addresses. Written by the program's generator (python3 -m toolkit.sm1 layout vorbis <this file>): the
   two must come from the same run. */
#ifndef VORBIS_LAYOUT_H
#define VORBIS_LAYOUT_H
enum { SM1V_OP_END = 0, SM1V_OP_IMDCT = 1, SM1V_OP_OUTPUT = 2, SM1V_OP_COPY = 3, SM1V_OP_YSET = 4, SM1V_OP_ZERO = 5, SM1V_OP_COUPLE = 6, SM1V_OP_FLOOR = 7 };
#define SM1V_SHIFT 3               /* the residues are the decoded values >> this, rounded */
#define SM1V_LEAD 32               /* sample pairs of silence from a start whose block follows no other */
#define SM1V_X_DATA0 0x40
#define SM1V_X_DATA1 0x440
#define SM1V_X_AREA0 0x840
#define SM1V_X_AREA1 0xe40
#define SM1V_AREA_WORDS 1536
#define SM1V_Y_PCM0 0x80
#define SM1V_Y_PCM1 0x880
#define SM1V_Y_LIST 0x29a2
#define SM1V_LIST_MAX 1024
#define SM1V_X_D 0x1500                /* the transform's input: FLOOR writes it, IMDCT reads it */
#define SM1V_X_LEVELS 0x1900           /* the floor's 256 levels (the program sets them up) */
#define SM1V_Y_SCATTER_SHORT 0x2322   /* FLOOR's tables: where a block's coefficients go in SM1V_X_D */
#define SM1V_Y_SCATTER_LONG 0x23a2
#define SM1V_DESC_SHORT 0x16b8        /* 128 coefficients, overlap 128 */
#define SM1V_DESC_LONG 0x22ce         /* 1,024 coefficients, overlap 1,024 */
#define SM1V_DESC_MIXED 0x22f8        /* 1,024 coefficients behind a short block: overlap 128 */
/* The transform's input order: the words 2 i and 2 i + 1 of a channel's data take the coefficients
   2 order[i] and N - 1 - 2 order[i]. */
#ifdef SM1V_ORDER_TABLES
static const unsigned short sm1v_order_128[64] = {
    0, 16, 32, 48, 4, 20, 36, 52, 8, 24, 40, 56, 12, 28, 44, 60,
    1, 17, 33, 49, 5, 21, 37, 53, 9, 25, 41, 57, 13, 29, 45, 61,
    2, 18, 34, 50, 6, 22, 38, 54, 10, 26, 42, 58, 14, 30, 46, 62,
    3, 19, 35, 51, 7, 23, 39, 55, 11, 27, 43, 59, 15, 31, 47, 63,
};
static const unsigned short sm1v_order_1024[512] = {
    0, 128, 256, 384, 32, 160, 288, 416, 64, 192, 320, 448, 96, 224, 352, 480,
    8, 136, 264, 392, 40, 168, 296, 424, 72, 200, 328, 456, 104, 232, 360, 488,
    16, 144, 272, 400, 48, 176, 304, 432, 80, 208, 336, 464, 112, 240, 368, 496,
    24, 152, 280, 408, 56, 184, 312, 440, 88, 216, 344, 472, 120, 248, 376, 504,
    2, 130, 258, 386, 34, 162, 290, 418, 66, 194, 322, 450, 98, 226, 354, 482,
    10, 138, 266, 394, 42, 170, 298, 426, 74, 202, 330, 458, 106, 234, 362, 490,
    18, 146, 274, 402, 50, 178, 306, 434, 82, 210, 338, 466, 114, 242, 370, 498,
    26, 154, 282, 410, 58, 186, 314, 442, 90, 218, 346, 474, 122, 250, 378, 506,
    4, 132, 260, 388, 36, 164, 292, 420, 68, 196, 324, 452, 100, 228, 356, 484,
    12, 140, 268, 396, 44, 172, 300, 428, 76, 204, 332, 460, 108, 236, 364, 492,
    20, 148, 276, 404, 52, 180, 308, 436, 84, 212, 340, 468, 116, 244, 372, 500,
    28, 156, 284, 412, 60, 188, 316, 444, 92, 220, 348, 476, 124, 252, 380, 508,
    6, 134, 262, 390, 38, 166, 294, 422, 70, 198, 326, 454, 102, 230, 358, 486,
    14, 142, 270, 398, 46, 174, 302, 430, 78, 206, 334, 462, 110, 238, 366, 494,
    22, 150, 278, 406, 54, 182, 310, 438, 86, 214, 342, 470, 118, 246, 374, 502,
    30, 158, 286, 414, 62, 190, 318, 446, 94, 222, 350, 478, 126, 254, 382, 510,
    1, 129, 257, 385, 33, 161, 289, 417, 65, 193, 321, 449, 97, 225, 353, 481,
    9, 137, 265, 393, 41, 169, 297, 425, 73, 201, 329, 457, 105, 233, 361, 489,
    17, 145, 273, 401, 49, 177, 305, 433, 81, 209, 337, 465, 113, 241, 369, 497,
    25, 153, 281, 409, 57, 185, 313, 441, 89, 217, 345, 473, 121, 249, 377, 505,
    3, 131, 259, 387, 35, 163, 291, 419, 67, 195, 323, 451, 99, 227, 355, 483,
    11, 139, 267, 395, 43, 171, 299, 427, 75, 203, 331, 459, 107, 235, 363, 491,
    19, 147, 275, 403, 51, 179, 307, 435, 83, 211, 339, 467, 115, 243, 371, 499,
    27, 155, 283, 411, 59, 187, 315, 443, 91, 219, 347, 475, 123, 251, 379, 507,
    5, 133, 261, 389, 37, 165, 293, 421, 69, 197, 325, 453, 101, 229, 357, 485,
    13, 141, 269, 397, 45, 173, 301, 429, 77, 205, 333, 461, 109, 237, 365, 493,
    21, 149, 277, 405, 53, 181, 309, 437, 85, 213, 341, 469, 117, 245, 373, 501,
    29, 157, 285, 413, 61, 189, 317, 445, 93, 221, 349, 477, 125, 253, 381, 509,
    7, 135, 263, 391, 39, 167, 295, 423, 71, 199, 327, 455, 103, 231, 359, 487,
    15, 143, 271, 399, 47, 175, 303, 431, 79, 207, 335, 463, 111, 239, 367, 495,
    23, 151, 279, 407, 55, 183, 311, 439, 87, 215, 343, 471, 119, 247, 375, 503,
    31, 159, 287, 415, 63, 191, 319, 447, 95, 223, 351, 479, 127, 255, 383, 511,
};
#endif
/* The floor's levels as the program holds them (Q23), for a model of it. */
#ifdef SM1V_LEVEL_TABLE
static const unsigned sm1v_levels[256] = {
    0x1, 0x1, 0x1, 0x1, 0x1, 0x1, 0x1, 0x1,
    0x1, 0x2, 0x2, 0x2, 0x2, 0x2, 0x2, 0x2,
    0x2, 0x3, 0x3, 0x3, 0x3, 0x3, 0x4, 0x4,
    0x4, 0x4, 0x5, 0x5, 0x5, 0x6, 0x6, 0x6,
    0x7, 0x7, 0x8, 0x8, 0x9, 0x9, 0xa, 0xa,
    0xb, 0xc, 0xd, 0xd, 0xe, 0xf, 0x10, 0x11,
    0x12, 0x14, 0x15, 0x16, 0x18, 0x19, 0x1b, 0x1d,
    0x1e, 0x20, 0x22, 0x25, 0x27, 0x2a, 0x2c, 0x2f,
    0x32, 0x36, 0x39, 0x3d, 0x41, 0x45, 0x49, 0x4e,
    0x53, 0x59, 0x5e, 0x64, 0x6b, 0x72, 0x79, 0x81,
    0x8a, 0x93, 0x9c, 0xa6, 0xb1, 0xbc, 0xc9, 0xd6,
    0xe4, 0xf2, 0x102, 0x113, 0x125, 0x138, 0x14c, 0x162,
    0x179, 0x191, 0x1ab, 0x1c7, 0x1e5, 0x204, 0x226, 0x249,
    0x26f, 0x298, 0x2c3, 0x2f1, 0x322, 0x356, 0x38e, 0x3c9,
    0x408, 0x44b, 0x492, 0x4de, 0x52f, 0x585, 0x5e1, 0x643,
    0x6ab, 0x71a, 0x790, 0x80e, 0x894, 0x923, 0x9bb, 0xa5d,
    0xb09, 0xbc1, 0xc84, 0xd54, 0xe32, 0xf1e, 0x101a, 0x1126,
    0x1243, 0x1373, 0x14b6, 0x160f, 0x177e, 0x1905, 0x1aa5, 0x1c60,
    0x1e38, 0x202f, 0x2246, 0x2481, 0x26e0, 0x2967, 0x2c17, 0x2ef5,
    0x3202, 0x3542, 0x38b8, 0x3c68, 0x4055, 0x4483, 0x48f7, 0x4db5,
    0x52c1, 0x5822, 0x5ddc, 0x63f6, 0x6a75, 0x7160, 0x78be, 0x8096,
    0x88f2, 0x91d8, 0x9b52, 0xa56a, 0xb02a, 0xbb9d, 0xc7ce, 0xd4ca,
    0xe29e, 0xf158, 0x10107, 0x111bb, 0x12385, 0x13677, 0x14aa4, 0x16021,
    0x17703, 0x18f62, 0x1a956, 0x1c4fa, 0x1e26a, 0x201c3, 0x22326, 0x246b5,
    0x26c93, 0x294e7, 0x2bfda, 0x2ed98, 0x31e4e, 0x3522f, 0x3896f, 0x3c446,
    0x402f0, 0x445ac, 0x48cbf, 0x4d870, 0x5290c, 0x57ee6, 0x5da53, 0x63bb2,
    0x6a365, 0x711d4, 0x78771, 0x804b3, 0x88a18, 0x91828, 0x9af74, 0xa5095,
    0xafc2f, 0xbb2ef, 0xc7590, 0xd44d7, 0xe2196, 0xf0cad, 0x10070b, 0x1111af,
    0x122da6, 0x135c12, 0x149e25, 0x15f526, 0x176271, 0x18e779, 0x1a85ca, 0x1c3f07,
    0x1e14f0, 0x200964, 0x221e5d, 0x2455f8, 0x26b277, 0x29363e, 0x2be3db, 0x2ebe07,
    0x31c7a5, 0x3503cd, 0x3875c6, 0x3c210f, 0x400963, 0x4432b9, 0x48a14a, 0x4d5996,
    0x526067, 0x57bad9, 0x5d6e59, 0x6380b3, 0x69f80f, 0x70dafe, 0x78307d, 0x7fffff,
};
#endif
/* The program's own packet decoder: the packet's bytes go to SM1V_Y_PKT (two a halfword, the first one low,
   three halfwords of 0 behind them), its length to SM1V_Y_BYTES, then SM1V_Y_FLAG = 1. The block before
   (its coefficients, 0: none) and the output buffer's turn are the decoder's, in SM1V_Y_BEFORE and
   SM1V_Y_RING. The stream's setup table lies in program memory, behind the code's SM1V_P_CODE bytes of each
   of the four banks: the SM1V_BANK_PAGES pages of bank b are the halfword pages SM1V_TABLE / 0x80 +
   b * SM1V_BANK_PAGES .. of the memory map's entry SM1V_MAP_ENTRY + b. */
#define SM1V_Y_PKT 0x2da2
#define SM1V_PKT_BYTES 4096
#define SM1V_Y_FLAG 0x35a5
#define SM1V_Y_BYTES 0x36f0
#define SM1V_Y_BEFORE 0x370c
#define SM1V_Y_RING 0x3744
#define SM1V_P_CODE 0x1400
#define SM1V_BANK_PAGES 0x2c
#define SM1V_TABLE 0x4000
#define SM1V_TABLE_WORDS 0x5800
#define SM1V_MAP_ENTRY 13
#define SM1V_BOOKS_AT 7           /* the table: where the books' entries begin */
#define SM1V_FAST 5               /* bits of a book's fast table */
#endif
