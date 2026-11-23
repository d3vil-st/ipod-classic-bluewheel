/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Simple iAP: run the iAP Extended Interface lingo (0x04) -- library browse /
 * Now Playing -- for any host or accessory, not only ones that complete the iAP
 * identification handshake. Two refusals stand in the way and both are lifted:
 *
 *   1. The incoming-packet router (CIapIncomingProcess_RouteCommand) calls an
 *      access check before dispatching any lingo command. Over USB that check
 *      NAKs lingo 0x04 (status 4) -- it is never in the transport's identified
 *      set without the handshake -- so the command never reaches its handler.
 *      cfw_iap_access_shim, spliced into the router's single call to the check,
 *      passes lingo 0x04 unconditionally and leaves every other lingo alone.
 *
 *   2. The dispatcher itself (IapExtInterface_HandleCommand) NAKs through three
 *      conditional branches at its head (OSOS_SIMPLEIAP_EI_BR*) before its
 *      command jump table; each is NOP'd so the command runs.
 *
 * The dispatcher and the router are both shared singletons, so this serves a USB
 * host and a dock accessory alike. See sites.h for the addresses and stock words. */
#include <stdint.h>
#include "bindings.h"
#include "patch.h"
#include "sites.h"

#if defined(OSOS_SIMPLEIAP_EI_BR1)
PATCH_WORD(OSOS_SIMPLEIAP_EI_BR1, OSOS_SIMPLEIAP_EI_BR1_BEFORE, OSOS_SIMPLEIAP_NOP);
PATCH_WORD(OSOS_SIMPLEIAP_EI_BR2, OSOS_SIMPLEIAP_EI_BR2_BEFORE, OSOS_SIMPLEIAP_NOP);
PATCH_WORD(OSOS_SIMPLEIAP_EI_BR3, OSOS_SIMPLEIAP_EI_BR3_BEFORE, OSOS_SIMPLEIAP_NOP);
#endif

#if defined(OSOS_SIMPLEIAP_ROUTER_ACCESS_CALL)
/* iAP Extended Interface lingo. */
#define CFW_IAP_LINGO_EXT_INTERFACE 0x04u

/* Iap_CheckCommandAccess(state, transport, lingo, cmd): 0 lets the router
 * dispatch the command, nonzero makes it NAK the lingo. */
typedef int (*cfw_iap_access_check_fn)(void *state, void *transport,
                                       unsigned lingo, unsigned cmd);

/* Spliced into the router's one call to the access check. Extended Interface
 * always passes (the three NOPs above then let the dispatcher run it); every
 * other lingo keeps the stock decision, so only lingo 0x04 is opened up. */
PATCH_ARM int cfw_iap_access_shim(void *state, void *transport,
                                  unsigned lingo, unsigned cmd)
{
    if (lingo == CFW_IAP_LINGO_EXT_INTERFACE)
        return 0;
    return ((cfw_iap_access_check_fn)OSOS_IAP_CHECK_COMMAND_ACCESS)(
        state, transport, lingo, cmd);
}

PATCH_CALL(OSOS_SIMPLEIAP_ROUTER_ACCESS_CALL, OSOS_IAP_CHECK_COMMAND_ACCESS,
           cfw_iap_access_shim);
#endif
