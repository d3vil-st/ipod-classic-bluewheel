/* SPDX-License-Identifier: GPL-3.0-or-later */
/* The dock UART on the iPod Video, SER0,
 * behind src/bt/bt_uart.h, the interface the Classic's bt_uart.c gives the
 * Bluetooth worker.
 *
 * OSOS runs SER0 for iAP: its interrupt handler parses iAP frames and drops
 * everything else, the module's AT lines included. While the port is open
 * here, the dispatcher's call of that handler comes to cfw_ser0_irq instead
 * and received bytes go to a ring; closing puts the registers and Apple's
 * receive state back the way its bring-up leaves them.
 *
 * A dock accessory takes the port back: its restart event (port +0x20) reruns
 * RunSerialAccessoryManagerTask's bring-up, which the worker sees as
 * cfw_bt_uart_taken, and the worker then hands the port over. The worker's
 * idle wait is a kernel semaphore the receive interrupt signals. */

#include "bt_uart.h"
#include "pp.h"
#include "sites.h"

/* PP502x SER0 (Rockbox export/pp5020.h): 16550-style, one register per word. */
#define SER0 ((volatile uint32_t *)0x70006000)
enum { RBR = 0, THR = 0, DLL = 0, IER = 1, DLM = 1, FCR = 2, LCR = 3, LSR = 5, ABR = 15 };
#define CPU_HI_INT_EN  (*(volatile uint32_t *)0x60004124)
#define CPU_HI_INT_DIS (*(volatile uint32_t *)0x60004128)
#define SER0_MASK  0x10u /* IRQ 36 */
#define LSR_DATA   0x01u
#define LSR_ERRORS 0x9eu /* overrun, parity, framing, break, FIFO error */
#define LSR_THRE   0x20u /* the TX FIFO is empty */
#define TX_FIFO    16

/* A 24 MHz UART clock / 16 / divisor (ApplySerialAutoBaudDivisor). */
static const uint8_t divisors[] = {[CFW_BT_BAUD_9600] = 156, [CFW_BT_BAUD_115200] = 13};

/* What RunSerialAccessoryManagerTask programs, and its receive state in the
 * port object: autobaud on (+0x28 = 2), waiting for a frame (+0xa5e = 0),
 * divisor in use (+0xa64). */
#define APPLE_DIVISOR 0x12
#define APPLE_IER     5   /* receive data, line status */
#define APPLE_FCR     0xf
#define PORT_AUTOBAUD (*(volatile uint8_t *)(OSOS_SER0_PORT + 0x28))
#define PORT_RECEIVE  (*(volatile uint8_t *)(OSOS_SER0_PORT + 0xa5e))
#define PORT_DIVISOR  (*(volatile uint32_t *)(OSOS_SER0_PORT + 0xa64))

volatile struct cfw_bt_uart_stats cfw_bt_uart_stats;
static volatile int ours; /* the port is open here */
static unsigned int tx_room;
static uint8_t ring[256];
static volatile uint8_t head, tail; /* the interrupt moves head, the reader tail */
/* The worker's wake-up: a kernel semaphore of ours (bindings.h), 0 without
 * one; `waiting` while the worker waits on it. */
static int32_t semaphore;
static volatile uint8_t waiting, woken;

/* The interrupt while the port is ours (ser0.c calls it): received bytes
 * into the ring. Returns the semaphore to signal when bytes came in while
 * the worker waits, else -1 (no kernel event). */
static int receive(void)
{
    int got = 0;
    cfw_bt_uart_stats.irqs++;
    for (;;) {
        uint32_t lsr = SER0[LSR];
        cfw_bt_uart_stats.errors |= (uint8_t)(lsr & LSR_ERRORS);
        if (!(lsr & LSR_DATA))
            return got && waiting && semaphore ? semaphore : -1;
        got = 1;
        uint8_t byte = (uint8_t)SER0[RBR];
        if ((uint8_t)(head + 1) == tail) {
            cfw_bt_uart_stats.ring_overruns++;
        } else {
            ring[head] = byte;
            head = (uint8_t)(head + 1);
        }
    }
}


static void set_divisor(unsigned int divisor)
{
    SER0[LCR] = 0x80; /* divisor latch */
    SER0[DLL] = divisor & 0xff;
    SER0[DLM] = divisor >> 8;
    SER0[LCR] = 3;    /* 8N1 */
}

/* SER0 masked while the divisor latch is open: RBR and DLL share an address,
 * so a receive interrupt there reads DLL, the FIFO never drains and
 * receive() spins (Rockbox a858040976, the same 16550 on the PP502x). The
 * open and the hand-back mask it already. */
void cfw_bt_uart_set_baud(enum cfw_bt_baud baud)
{
    if (ours) {
        CPU_HI_INT_DIS = SER0_MASK;
        set_divisor(divisors[baud]);
        cfw_bt_uart_stats.baud = (uint8_t)baud;
        CPU_HI_INT_EN = SER0_MASK;
    }
}

void cfw_bt_uart_open(enum cfw_bt_baud baud)
{
    CPU_HI_INT_DIS = SER0_MASK;
    ours = 1;
    cfw_ser0_handler = receive;
    set_divisor(divisors[baud]);
    cfw_bt_uart_stats.baud = (uint8_t)baud;
    SER0[FCR] = 0x07; /* FIFOs on, both emptied */
    head = tail = 0;
    tx_room = 0;
    SER0[IER] = 1;    /* receive data */
    CPU_HI_INT_EN = SER0_MASK;
}

/* iAP's bring-up has run since the open: it leaves IER 5 (ours is 1), as the
 * Classic sees iAP's UCON. */
int cfw_bt_uart_taken(void)
{
    return ours && SER0[IER] != 1;
}

/* Apple's handler back and, unless iAP has set the port up itself since, the
 * registers and receive state the way its bring-up leaves them. If the
 * bring-up runs in between, it writes the same values. */
static void give_back(void)
{
    if (!ours)
        return;
    CPU_HI_INT_DIS = SER0_MASK;
    if (!cfw_bt_uart_taken()) {
        set_divisor(APPLE_DIVISOR);
        SER0[FCR] = APPLE_FCR;
        SER0[ABR] = 0;
        PORT_DIVISOR = APPLE_DIVISOR;
        PORT_AUTOBAUD = 2;
        PORT_RECEIVE = 0;
        SER0[IER] = APPLE_IER;
    }
    ours = 0;
    cfw_ser0_handler = 0;
    CPU_HI_INT_EN = SER0_MASK;
}

void cfw_bt_uart_close(void)
{
    give_back();
}

/* Dock hold: the same, the accessory's frames go to iAP from here on. */
void cfw_bt_uart_hand_to_iap(void)
{
    give_back();
}

int cfw_bt_uart_is_open(void)
{
    return ours;
}

int cfw_bt_uart_read(void)
{
    if (tail == head)
        return -1;
    uint8_t byte = ring[tail];
    tail = (uint8_t)(tail + 1);
    cfw_bt_uart_stats.rx++;
    return byte;
}

int cfw_bt_uart_write(uint8_t byte)
{
    if (!ours)
        return 1; /* dropped, as the Classic drops writes to a port it lost */
    if (!tx_room) {
        if (!(SER0[LSR] & LSR_THRE))
            return 0;
        tx_room = TX_FIFO;
    }
    SER0[THR] = byte;
    tx_room--;
    cfw_bt_uart_stats.tx++;
    return 1;
}

/* Receive is interrupt-driven while the port is ours. */
int cfw_bt_uart_rx_buffered(void)
{
    return ours;
}

/* The worker's idle wait: until bytes come in, cfw_bt_uart_wake, or the
 * time is up; 1 when the time ran out, 0 when woken (or bytes were
 * waiting). `waiting` is set before the last look at the ring, so a byte
 * in between signals; a signal that comes after a look that found bytes
 * ends the next wait early, once (the semaphore holds one). Without a
 * semaphore, 10 ms polls. */
void cfw_bt_uart_wake_init(void)
{
    woken = 0;
    if (!semaphore)
        semaphore = OSOS_CALL(OSOS_SEMAPHORE_NEW, int32_t (*)(void))();
}

/* Task context (a UI request). */
void cfw_bt_uart_wake(void)
{
    woken = 1;
    if (semaphore)
        OSOS_CALL(OSOS_SEMAPHORE_SIGNAL, void (*)(int32_t))(semaphore);
}

int cfw_bt_uart_wait(uint32_t ticks)
{
    uint32_t ms = ticks ? ticks * 10 : 1; /* the Classic's 10 ms ticks */
    if (semaphore) {
        waiting = 1;
        if (woken || (ours && head != tail)) {
            waiting = 0;
            woken = 0;
            return 0;
        }
        int result = OSOS_CALL(OSOS_SEMAPHORE_WAIT_MS, int (*)(int32_t, uint32_t))(semaphore, ms);
        waiting = 0;
        if (result == OSOS_WAIT_TIMEOUT && !woken && !(ours && head != tail)) {
            cfw_bt_uart_stats.timeouts++;
            return 1;
        }
        if (woken || (ours && head != tail))
            cfw_bt_uart_stats.wakes++;
        else
            cfw_bt_uart_stats.spurious++; /* a signal left from a look that found bytes */
        woken = 0;
        return 0;
    }
    for (uint32_t tick = 0; tick < ticks; tick++) {
        if (woken || (ours && head != tail)) {
            woken = 0;
            return 0;
        }
        OSOS_CALL(OSOS_TASK_SLEEP, void (*)(int))(10);
    }
    return 1;
}

/* For the Debug page, in the Classic's three slots: LCR, IER, LSR. */
void cfw_bt_uart_regs(uint32_t *ucon, uint32_t *pcon0, uint32_t *ufstat)
{
    *ucon = SER0[LCR];
    *pcon0 = SER0[IER];
    *ufstat = SER0[LSR];
}
