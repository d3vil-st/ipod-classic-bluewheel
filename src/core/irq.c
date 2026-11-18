/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "irq.h"
#include "patch.h"

/* The status register is out of Thumb code's reach on these cores, so both
 * are ARM. OSOS's tasks run privileged and may write it. */
#define NO_IRQ 0x80u
#define NO_FIQ 0x40u

static inline __attribute__((always_inline, target("arm"))) void set_control(uint32_t status)
{
    /* The control byte alone: the flags are the compiler's. Nothing in
     * memory may move across. */
    __asm__ volatile("msr cpsr_c, %0" : : "r"(status) : "memory");
}

PATCH_ARM uint32_t cfw_irq_save(void)
{
    uint32_t status;
    __asm__ volatile("mrs %0, cpsr" : "=r"(status));
    set_control(status | NO_IRQ | NO_FIQ);
    return status;
}

PATCH_ARM void cfw_irq_restore(uint32_t flags)
{
    set_control(flags);
}
