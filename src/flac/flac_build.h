/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Included first by every decoder translation unit. On the iPod, payload C is
 * Thumb at -Os; the decoder's bit reader and filters are built as ARM at -O2
 * instead (Thumb-1 on the ARM926 has no CLZ and half the registers). The host
 * tests build the same files with their own flags. */
#ifndef CFW_FLAC_BUILD_H
#define CFW_FLAC_BUILD_H

#if defined(__arm__)
#pragma GCC target("arm")
#pragma GCC optimize("O2")
/* No libc: keep -O2 from turning loops into memset/memcpy calls. */
#pragma GCC optimize("no-tree-loop-distribute-patterns")
#endif

#endif
