/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Simple iAP: NOP the three conditional branches at the head of the iAP
 * Extended Interface lingo (0x04) command dispatcher (OSOS_SIMPLEIAP_EI_BR*),
 * so the iPod runs Extended Interface commands (library browse / Now Playing)
 * for any host instead of NAKing them until the accessory completes the iAP
 * identification handshake. The dispatcher is the shared lingo handler, so
 * this serves a USB host and a dock accessory alike. Build-time only, no
 * payload code. See sites.h for the branch addresses and stock words. */
#include <stdint.h>
#include "bindings.h"
#include "patch.h"
#include "sites.h"

#if defined(OSOS_SIMPLEIAP_EI_BR1)
PATCH_WORD(OSOS_SIMPLEIAP_EI_BR1, OSOS_SIMPLEIAP_EI_BR1_BEFORE, OSOS_SIMPLEIAP_NOP);
PATCH_WORD(OSOS_SIMPLEIAP_EI_BR2, OSOS_SIMPLEIAP_EI_BR2_BEFORE, OSOS_SIMPLEIAP_NOP);
PATCH_WORD(OSOS_SIMPLEIAP_EI_BR3, OSOS_SIMPLEIAP_EI_BR3_BEFORE, OSOS_SIMPLEIAP_NOP);
#endif
