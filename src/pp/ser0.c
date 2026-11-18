/* SPDX-License-Identifier: GPL-3.0-or-later */
/* The dock UART's interrupt (SER0):
 * DispatchIrqSources's `bl HandleSer0Interrupt` (sites.h) lands here, and
 * goes to the UART driver's handler while it has the port (uart.c, in the
 * payload or in CFW_EXTRA), else to Apple's. The handler pointer is payload
 * data, so every boot starts with Apple's. */

#include "bt_uart.h"
#include "pp.h"
#include "sites.h"

int (*volatile cfw_ser0_handler)(void);

/* Returns what Apple's handler does: a kernel event to post, or -1 for none. */
PATCH_ARM int cfw_ser0_irq(void)
{
    int (*handler)(void) = cfw_ser0_handler;
    return handler ? handler() : OSOS_CALL(OSOS_SER0_ISR, int (*)(void))();
}

PATCH_CALL(OSOS_SER0_IRQ_CALL, OSOS_SER0_ISR, cfw_ser0_irq);
