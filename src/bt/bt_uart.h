/* SPDX-License-Identifier: GPL-3.0-or-later */

#ifndef CFW_BT_UART_H
#define CFW_BT_UART_H
#include <stdint.h>

/* Dock UART (UARTC port 0, 30-pin pins 12/13). Receive is interrupt-driven
 * where the firmware's IRQ bindings exist (bt_uart.c), else polled. */
enum cfw_bt_baud {
    CFW_BT_BAUD_9600,
    CFW_BT_BAUD_115200,
};

void cfw_bt_uart_open(enum cfw_bt_baud baud);
void cfw_bt_uart_set_baud(enum cfw_bt_baud baud);
void cfw_bt_uart_close(void);
/* A dock accessory: release UART0 for iAP, pins and clock left on. */
void cfw_bt_uart_hand_to_iap(void);
int cfw_bt_uart_is_open(void);
/* 1 when the port is open for us but UCON no longer reads what we wrote:
 * iAP opened it for a dock accessory (F5). Writes are dropped, reads return
 * nothing and close leaves the block to iAP. */
int cfw_bt_uart_taken(void);
/* Returns the next received byte, or -1 when none is waiting. */
int cfw_bt_uart_read(void);
/* 1 while received bytes are buffered by the UART0 interrupt (bt_uart.c
 * cfw_bt_uart_isr): the BT task may then sleep several ticks between reads
 * without losing any. 0 when polled (no bindings for this firmware, or the
 * port is closed). */
int cfw_bt_uart_rx_buffered(void);

/* The worker's idle wait: blocks up to `ticks`
 * kernel ticks, returning early when the UART0 interrupt buffers bytes or
 * cfw_bt_uart_wake is called. 1 when the time ran out, 0 when woken (or
 * bytes were already waiting). Without the semaphore bindings it sleeps. */
void cfw_bt_uart_wake_init(void);
int cfw_bt_uart_wait(uint32_t ticks);
/* Task context (a UI request): end a cfw_bt_uart_wait now. */
void cfw_bt_uart_wake(void);
/* Returns 0 when the TX FIFO is full; the caller retries after sleeping. */
int cfw_bt_uart_write(uint8_t byte);

/* Debug counters for the Debug page. Written by the BT task, and the
 * ISR for errors / irqs / ring_overruns / foreign_irqs. */
struct cfw_bt_uart_stats {
    uint32_t tx, rx;     /* bytes accepted into the TX FIFO / read from RX */
    uint8_t errors;      /* OR of every UERSTAT value seen (overrun/parity/frame/break) */
    uint8_t baud;        /* enum cfw_bt_baud last programmed */
    uint8_t raw[8];      /* last received bytes, oldest first */
    uint32_t irqs;          /* UART0 interrupts our ISR handled */
    uint32_t ring_overruns; /* bytes dropped because the ring was full */
    uint32_t foreign_irqs;  /* interrupts passed to Apple's handler (iAP's UCON) */
    uint32_t wakes;         /* idle waits the ISR or a request ended early */
    uint32_t timeouts;      /* idle waits that ran their full time */
    uint32_t spurious;      /* waits the semaphore ended without our signal */
};
extern volatile struct cfw_bt_uart_stats cfw_bt_uart_stats;
/* Live UCON, PCON0 and UFSTAT, for checking that OSOS has not reclaimed port 0. */
void cfw_bt_uart_regs(uint32_t *ucon, uint32_t *pcon0, uint32_t *ufstat);
#endif
