/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Short stretches no interrupt may cut into (irq.c). They nest:
 *     uint32_t flags = cfw_irq_save();
 *     ...
 *     cfw_irq_restore(flags); */
#ifndef CFW_IRQ_H
#define CFW_IRQ_H
#include <stdint.h>

uint32_t cfw_irq_save(void);          /* both IRQ and FIQ off; what they were */
void cfw_irq_restore(uint32_t flags); /* as cfw_irq_save found them */
#endif
