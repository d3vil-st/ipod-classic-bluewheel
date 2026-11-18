/* SPDX-License-Identifier: GPL-3.0-or-later */

#include "bt_uart.h"
#include "bindings.h" /* OSOS_POWER_MODE, OSOS_UART_IRQ_STUB */
#include "irq.h"
#include "osos.h"
#include "patch.h" /* PATCH_ARM */

/* Register layout and values follow Rockbox uc87xx.h / uart-s5l8702.c and match
 * Apple's own port-0 setup (ULCON 3, UCON 0x405 with the 12 MHz ECLK). */
#define REG(address) (*(volatile uint32_t *)(address))

#define CLK_PWRCON1 REG(0x3c50004cu)
#define CLK_PWRCON1_UARTC (1u << 9) /* clock gate 41; set = gated */
#define GPIO_PCON0 REG(0x3cf00000u)
#define GPIO_PCON0_UART0_MASK 0x00ff0000u
#define GPIO_PCON0_UART0 0x00220000u

#define UART0 0x3cc00000u
#define ULCON REG(UART0 + 0x00)
#define UCON REG(UART0 + 0x04)
#define UFCON REG(UART0 + 0x08)
#define UMCON REG(UART0 + 0x0c)
#define UTRSTAT REG(UART0 + 0x10)
#define UERSTAT REG(UART0 + 0x14)
#define UFSTAT REG(UART0 + 0x18)
#define UTXH REG(UART0 + 0x20)
#define URXH REG(UART0 + 0x24)
#define UBRDIV REG(UART0 + 0x28)
#define UBRCONTX REG(UART0 + 0x34)
#define UBRCONRX REG(UART0 + 0x38)

#define ULCON_8N1 3u
#define UCON_POLLED 0x405u /* RX and TX polled, ECLK, no interrupt sources */
/* Interrupt receive: Apple's
 * UART_EnablePort value 0x15c85 without the autobaud interrupt (bit 16):
 * RX/TX in INT-request mode (bits 0, 2), RX timeout (7), ECLK (10), RX
 * timeout / RX / RX error interrupts (11, 12, 14). Never bit 17 (autobaud
 * start): autobaud would retune UBRDIV under us. */
#define UCON_RX_IRQ 0x5c85u
#define UTRSTAT_RX_READY 1u
#define UTRSTAT_INTS 0x178u /* RX timeout, RX, TX, error, modem, autobaud pending */
#define UFCON_RESET 0x7u   /* enable FIFOs, reset RX and TX */
#define UMCON_RTS 1u
#define UFSTAT_RX_COUNT 0xfu
#define UFSTAT_RX_FULL (1u << 8)
#define UFSTAT_TX_FULL (1u << 9)

/* OSOS power modes 1 (sleep) and 2 (off): OSOS is powering the SoC down and
 * gating peripheral clocks. Until the mode is back up nothing here touches
 * the UART block: a gated block can stall the bus, or its status can read back
 * stuck and keep a polling loop spinning. Either way the iPod never finishes
 * going to sleep (2.0.4 `full`, 2026-10-28: hung, then a flat battery). The
 * GPIO and clock-gate registers stay usable; they are always on. */
static int uart_block_usable(void)
{
    int8_t mode = *(volatile int8_t *)OSOS_POWER_MODE;
    return mode != 1 && mode != 2;
}

static struct {
    int open;
    int irq;       /* our IRQ 24 handler is installed and UCON has RX interrupts */
    uint32_t ucon; /* UCON as read back after our last write */
    uint32_t pcon0, pwrcon1;
} saved;

/* Write UCON and remember what the block reads back: iAP's InitPort writes
 * its own value (0x15c85 / 0x35c85, with autobaud), so a different reading
 * means iAP opened port 0 under us (F5). */
static void set_ucon(uint32_t value)
{
    UCON = value;
    saved.ucon = UCON;
}

/* The port is open, the block clocked and UCON still ours. */
static int uart_ours(void)
{
    return saved.open && uart_block_usable() && UCON == saved.ucon;
}

int cfw_bt_uart_taken(void)
{
    return saved.open && uart_block_usable() && UCON != saved.ucon;
}

#ifdef OSOS_UART_IRQ_STUB
/* Interrupt receive. The ISR (IRQ 24, UARTC) drains the RX FIFO into this
 * ring as bytes arrive, so the BT task can sleep for several ticks without
 * the 16-byte FIFO overrunning. Single producer (ISR), single consumer
 * (task): head and tail are each written by one side only. */
enum { RX_RING = 2048 }; /* 115200: ~180 ms of a continuous stream */
static volatile uint8_t rx_ring[RX_RING];
static volatile uint32_t rx_head, rx_tail;

/* The worker's wake-up (cfw_bt_uart_wait). `waiting` while it blocks;
 * `signalled` once per wait, so a burst of interrupts signals the
 * semaphore once instead of piling up counts. */
#if defined(OSOS_SEMAPHORE_INIT)
#define CFW_BT_WAKE 1 /* the ring and the semaphore: interrupt receive */
static struct osos_semaphore wake_semaphore;
static uint8_t wake_ready;
static volatile uint8_t waiting, signalled;
#endif

/* UCON as it read back once interrupt receive was on; the ISR's test. */
static volatile uint32_t isr_ucon;

/* IRQ 24 handler while Bluetooth owns UART0, in place of Apple's
 * UART_IrqStub (which retunes the baud on autobaud events). ARM code: the
 * kernel enters handlers in ARM state. Acks the pending bits first (write 1
 * to clear, as Apple's UART_ServicePortStatus and Rockbox do), then drains
 * the FIFO. Returns -1, as Apple's handler does.
 *
 * If iAP opened the port before the worker's dock hold put Apple's handler
 * back (F5), UCON reads iAP's value: the interrupt is iAP's, so it goes to
 * Apple's stub with the same argument (1.1.2's stub takes its context in
 * r0; 2.0.4's loads its own). */
PATCH_ARM uint32_t cfw_bt_uart_isr(void *arg)
{
    if (UCON != isr_ucon) {
        cfw_bt_uart_stats.foreign_irqs++;
        return OSOS_CALL(OSOS_UART_IRQ_STUB, uint32_t (*)(void *))(arg);
    }
    uint32_t ints = UTRSTAT & UTRSTAT_INTS;
    UTRSTAT = ints;
    for (unsigned guard = 0; guard < 32 && (UTRSTAT & UTRSTAT_RX_READY); guard++) {
        cfw_bt_uart_stats.errors |= (uint8_t)UERSTAT; /* before URXH: its byte's flags */
        uint8_t byte = (uint8_t)URXH;
        uint32_t head = rx_head;
        if (head - rx_tail >= RX_RING) {
            cfw_bt_uart_stats.ring_overruns++;
            continue;
        }
        rx_ring[head % RX_RING] = byte;
        rx_head = head + 1;
    }
    cfw_bt_uart_stats.irqs++;
#ifdef CFW_BT_WAKE
    if (waiting && !signalled && rx_head != rx_tail) {
        signalled = 1;
        osos_semaphore_signal(&wake_semaphore, 1);
    }
#endif
    return 0xffffffffu;
}

typedef void *(*irq_controller_fn)(void);
typedef void (*irq_handler_set_fn)(void *, uint32_t, void *);
typedef void (*irq_enable_fn)(void *, uint32_t);

/* What Irq_RegisterBootHandlers does at boot (IrqObject_InstallAndEnable):
 * Kernel_SetIrqHandler masks the line in the VIC before it stores the
 * handler, so Kernel_EnableIrq unmasks it again. Without that, IRQ 24 stayed
 * off after our install (device, 2026-11-01: no interrupts, no reply to AT)
 * and would have stayed off for iAP after Apple's handler went back. */
static void set_irq_handler(void *handler)
{
    void *controller = OSOS_CALL(OSOS_KERNEL_GET_IRQ_CONTROLLER, irq_controller_fn)();
    OSOS_CALL(OSOS_KERNEL_SET_IRQ_HANDLER, irq_handler_set_fn)(controller, OSOS_UART_IRQ,
                                                                 handler);
    OSOS_CALL(OSOS_KERNEL_ENABLE_IRQ, irq_enable_fn)(controller, OSOS_UART_IRQ);
}

/* Task: switch UART0 to interrupt receive. Called with the port open and
 * the block usable. */
static void irq_start(void)
{
    uint32_t flags = cfw_irq_save();
    rx_head = rx_tail = 0;
    set_ucon(UCON_POLLED);
    UTRSTAT = ~0u; /* nothing stale pending */
    set_ucon(UCON_RX_IRQ);
    isr_ucon = saved.ucon;
    set_irq_handler((void *)cfw_bt_uart_isr);
    saved.irq = 1;
    cfw_irq_restore(flags);
}

/* Task: Apple's handler back. UCON is only reset while it is ours: not in
 * power modes 1/2 (see uart_block_usable), and not once iAP has opened the
 * port. The handler swap is a kernel table write and always done. */
static void irq_stop(void)
{
    if (!saved.irq)
        return;
    uint32_t flags = cfw_irq_save();
    if (uart_ours())
        set_ucon(UCON_POLLED);
    set_irq_handler((void *)OSOS_UART_IRQ_STUB);
    saved.irq = 0;
    cfw_irq_restore(flags);
}
#else
static void irq_start(void) {}
static void irq_stop(void) {}
#endif

void cfw_bt_uart_wake_init(void)
{
#ifdef CFW_BT_WAKE
    if (!wake_ready) {
        osos_semaphore_init(&wake_semaphore);
        wake_ready = wake_semaphore.object != 0;
    }
#endif
}

int cfw_bt_uart_wait(uint32_t ticks)
{
#ifdef CFW_BT_WAKE
    /* Only while the UART0 interrupt can end the wait. With the port closed
     * a plain sleep: there the semaphore wait didn't come back on its own
     * (device, 2026-11-01: the boot hold was released only when a Settings
     * action signalled it), and nothing but a UI request could end it early. */
    if (wake_ready && saved.irq) {
        uint32_t flags = cfw_irq_save();
        if (rx_head != rx_tail) {
            cfw_irq_restore(flags);
            return 0;
        }
        signalled = 0;
        waiting = 1;
        cfw_irq_restore(flags);
        int timed_out = osos_semaphore_wait(&wake_semaphore, ticks);
        waiting = 0;
        if (timed_out) {
            cfw_bt_uart_stats.timeouts++;
        } else if (!signalled) {
            /* Back without our signal: only the race where a signal lands
             * after a timeout leaves a count behind. Sleep the time it
             * skipped, so no fault in the wait can make the worker spin at
             * its priority (2026-11-02: with a mutex for a semaphore it
             * returned at once after a deep sleep and starved the UI). */
            cfw_bt_uart_stats.spurious++;
            osos_task_sleep(ticks);
            return 1;
        } else {
            cfw_bt_uart_stats.wakes++;
        }
        return timed_out;
    }
#endif
    osos_task_sleep(ticks);
    return 1;
}

void cfw_bt_uart_wake(void)
{
#ifdef CFW_BT_WAKE
    uint32_t flags = cfw_irq_save();
    int signal = wake_ready && waiting && !signalled;
    if (signal)
        signalled = 1;
    cfw_irq_restore(flags);
    if (signal)
        osos_semaphore_signal(&wake_semaphore, 0);
#endif
}

int cfw_bt_uart_rx_buffered(void)
{
    return saved.open && saved.irq;
}

volatile struct cfw_bt_uart_stats cfw_bt_uart_stats;

void cfw_bt_uart_regs(uint32_t *ucon, uint32_t *pcon0, uint32_t *ufstat)
{
    int usable = uart_block_usable(); /* no UART register reads in modes 1/2 */
    *ucon = usable ? UCON : 0;
    *pcon0 = GPIO_PCON0;
    *ufstat = usable ? UFSTAT : 0;
}

int cfw_bt_uart_is_open(void)
{
    return saved.open;
}

void cfw_bt_uart_set_baud(enum cfw_bt_baud baud)
{
    /* Not with the port closed: a sequence cut short by a dock hold can
     * still reach its 115200 fallback, and UART0 is iAP's then. */
    if (!saved.open || !uart_block_usable() || cfw_bt_uart_taken())
        return;
    /* Rockbox BRDATA values for UCLK = 12 MHz: 9615 and 114286 baud. */
    uint32_t divisor = baud == CFW_BT_BAUD_115200 ? 6 : 77;
    uint32_t tune = baud == CFW_BT_BAUD_115200 ? 0xffffff : 0;
    cfw_bt_uart_stats.baud = (uint8_t)baud;
    /* IRQs masked: with interrupt receive on, an interrupt between UCON = 0
     * and the restore would read as iAP's and go to Apple's handler. */
    uint32_t flags = cfw_irq_save();
    UCON = 0;
    UBRDIV = divisor;
    UBRCONRX = tune;
    UBRCONTX = tune;
    UFCON = UFCON_RESET;
    set_ucon(saved.irq ? UCON_RX_IRQ : UCON_POLLED);
    cfw_irq_restore(flags);
}

void cfw_bt_uart_open(enum cfw_bt_baud baud)
{
    if (!uart_block_usable())
        return; /* stays closed; bt.c opens it again after the wake */
    if (saved.open) {
        cfw_bt_uart_set_baud(baud);
        return;
    }
    /* OSOS changes these shared registers too; update them with IRQs masked. */
    uint32_t flags = cfw_irq_save();
    saved.pwrcon1 = CLK_PWRCON1;
    saved.pcon0 = GPIO_PCON0;
    CLK_PWRCON1 = saved.pwrcon1 & ~CLK_PWRCON1_UARTC;
    GPIO_PCON0 = (saved.pcon0 & ~GPIO_PCON0_UART0_MASK) | GPIO_PCON0_UART0;
    cfw_irq_restore(flags);

    set_ucon(0);
    UTRSTAT = ~0u;
    ULCON = ULCON_8N1;
    UMCON = UMCON_RTS;
    saved.open = 1;
    cfw_bt_uart_set_baud(baud);
    irq_start();
}

/* With iAP already on the port (F5: its open landed before our dock hold),
 * only Apple's handler goes back: the UART block, the pins and the clock
 * gate are iAP's setup now. IRQs stay masked from the check to the last
 * write, so iAP's task can't open the port in between. */
void cfw_bt_uart_close(void)
{
    if (!saved.open)
        return;
    uint32_t flags = cfw_irq_save();
    int taken = cfw_bt_uart_taken();
    irq_stop();
    if (!taken) {
        if (uart_block_usable()) {
            set_ucon(0);
            UFCON = UFCON_RESET;
        }
        GPIO_PCON0 = (GPIO_PCON0 & ~GPIO_PCON0_UART0_MASK) |
                     (saved.pcon0 & GPIO_PCON0_UART0_MASK);
        if (saved.pwrcon1 & CLK_PWRCON1_UARTC)
            CLK_PWRCON1 |= CLK_PWRCON1_UARTC;
    }
    saved.open = 0;
    cfw_irq_restore(flags);
}

/* Dock hold: the port goes to iAP, which opens it next. Apple's handler
 * back and our UCON cleared, all with IRQs masked; the pins stay on the
 * UART and its clock running, because iAP's open (UART_InitPort,
 * UART_EnablePort, UART_SetIrqMode) programs only the UART block. */
void cfw_bt_uart_hand_to_iap(void)
{
    if (!saved.open)
        return;
    uint32_t flags = cfw_irq_save();
    int taken = cfw_bt_uart_taken();
    irq_stop();
    if (!taken && uart_block_usable()) {
        set_ucon(0);
        UFCON = UFCON_RESET;
    }
    saved.open = 0;
    cfw_irq_restore(flags);
}

static void count_rx(int byte)
{
    cfw_bt_uart_stats.rx++;
    for (unsigned i = 0; i + 1 < sizeof(cfw_bt_uart_stats.raw); i++)
        cfw_bt_uart_stats.raw[i] = cfw_bt_uart_stats.raw[i + 1];
    cfw_bt_uart_stats.raw[sizeof(cfw_bt_uart_stats.raw) - 1] = (uint8_t)byte;
}

int cfw_bt_uart_read(void)
{
#ifdef OSOS_UART_IRQ_STUB
    if (saved.irq) {
        /* The ring holds what the ISR drained; no register access here. */
        uint32_t tail = rx_tail;
        if (tail == rx_head)
            return -1;
        int byte = rx_ring[tail % RX_RING];
        rx_tail = tail + 1;
        count_rx(byte);
        return byte;
    }
#endif
    if (!uart_ours())
        return -1;
    uint32_t status = UFSTAT;
    if (!(status & (UFSTAT_RX_COUNT | UFSTAT_RX_FULL)))
        return -1;
    cfw_bt_uart_stats.errors |= (uint8_t)UERSTAT; /* reading clears the flags */
    int byte = URXH & 0xff;
    count_rx(byte);
    return byte;
}

int cfw_bt_uart_write(uint8_t byte)
{
    if (!saved.open || cfw_bt_uart_taken())
        return 1; /* drop silently: nothing listening, or iAP's port now */
    if (!uart_block_usable())
        return 0;
    if (UFSTAT & UFSTAT_TX_FULL)
        return 0;
    UTXH = byte;
    cfw_bt_uart_stats.tx++;
    return 1;
}
