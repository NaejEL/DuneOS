/*
 * hal_usj.c — the USB Serial/JTAG port (duneos/hal_usj.h) on hal/usb_serial_jtag_ll.h, for every
 * Espressif chip that has one. Received bytes go from the interrupt to a ring; when the ring is
 * full they stay in the hardware, and the host waits. A write fills the 64-byte FIFO itself and
 * sleeps on the interrupt that says the host took it.
 */
#include "duneos/hal_usj.h"

#include "sdkconfig.h"
#include "soc/soc_caps.h"

#if SOC_USB_SERIAL_JTAG_SUPPORTED

#include "duneos/osal.h"
#include "ll_idf.h"

#include <errno.h>

#include "hal/usb_serial_jtag_ll.h"
#include "soc/interrupts.h"

#define PACKET          64u
#define RX_RING         256u    /* a power of two */
#define HOST_GONE_MS    50u
#define WAKE_CHECK_MS   10u     /* a wait looks again: a lost interrupt costs a look */
#define LOCK_MS         1000u

/* Taken at the open: a board whose connector belongs to the OTG controller never opens the port. */
typedef struct {
    intr_handle_t    intr;
    osal_mutex_t     tx_lock;
    osal_sem_t       tx_empty;
    volatile unsigned head, tail;
    bool             rx_masked;
    bool             stalled;   /* the last wait ended with no host reading */
    uint8_t          ring[RX_RING];
} usj_t;

static usj_t *volatile s;                       /* set once the port works */
static osal_spinlock_t s_mux = OSAL_SPINLOCK_INIT;   /* the ring and the interrupt mask */

/* Under s_mux. A packet is read whole, or its rest would raise no interrupt of its own. */
static void drain_fifo(usj_t *u)
{
    while (RX_RING - (u->head - u->tail) >= PACKET) {
        uint8_t buf[PACKET];
        int n = usb_serial_jtag_ll_read_rxfifo(buf, PACKET);
        if (n == 0) return;
        for (int i = 0; i < n; i++) u->ring[u->head++ % RX_RING] = buf[i];
    }
    if (usb_serial_jtag_ll_rxfifo_data_available()) {
        usb_serial_jtag_ll_disable_intr_mask(USB_SERIAL_JTAG_INTR_SERIAL_OUT_RECV_PKT);
        u->rx_masked = true;
    }
}

static void usj_isr(void *arg)
{
    usj_t *u = arg;
    bool woken = false;
    osal_critical_enter_isr(&s_mux);
    uint32_t st = usb_serial_jtag_ll_get_intsts_mask();
    if (st & USB_SERIAL_JTAG_INTR_SERIAL_IN_EMPTY)
        usb_serial_jtag_ll_disable_intr_mask(USB_SERIAL_JTAG_INTR_SERIAL_IN_EMPTY);
    if (st & USB_SERIAL_JTAG_INTR_SERIAL_OUT_RECV_PKT) {
        usb_serial_jtag_ll_clr_intsts_mask(USB_SERIAL_JTAG_INTR_SERIAL_OUT_RECV_PKT);
        drain_fifo(u);
    }
    osal_critical_exit_isr(&s_mux);
    if (st & USB_SERIAL_JTAG_INTR_SERIAL_IN_EMPTY) (void)osal_sem_give_from_isr(u->tx_empty, &woken);
    osal_yield_from_isr(woken);
}

int duneos_hal_usj_open(void)
{
    if (s) return 0;
    usj_t *u = osal_mem_calloc(1, sizeof(*u), OSAL_MEM_INTERNAL);
    if (!u) return -ENOMEM;
    u->tx_lock = osal_mutex_create();
    u->tx_empty = osal_sem_create_binary();
    int rc = u->tx_lock && u->tx_empty ? 0 : -ENOMEM;

    if (rc == 0) {
        LL_PERIPH_ATOMIC() {
            usb_serial_jtag_ll_enable_bus_clock(true);
        }
#if USB_SERIAL_JTAG_LL_EXT_PHY_SUPPORTED
        usb_serial_jtag_ll_phy_enable_external(false);
        usb_serial_jtag_ll_phy_enable_pad(true);
#else
        usb_serial_jtag_ll_phy_set_defaults();
#endif
        usb_serial_jtag_ll_disable_intr_mask(USB_SERIAL_JTAG_INTR_SERIAL_IN_EMPTY |
                                             USB_SERIAL_JTAG_INTR_SERIAL_OUT_RECV_PKT);
        if (ll_intr_alloc(ETS_USB_SERIAL_JTAG_INTR_SOURCE, 0, usj_isr, u, &u->intr) != ESP_OK) rc = -ENOSPC;
    }
    if (rc != 0) {
        if (u->tx_lock) osal_mutex_destroy(u->tx_lock);
        if (u->tx_empty) osal_sem_destroy(u->tx_empty);
        osal_mem_free(u);
        return rc;
    }

    /* What came before the open is still in the FIFO, its interrupt perhaps already cleared. */
    osal_critical_enter(&s_mux);
    usb_serial_jtag_ll_ena_intr_mask(USB_SERIAL_JTAG_INTR_SERIAL_OUT_RECV_PKT);
    drain_fifo(u);
    osal_critical_exit(&s_mux);
    s = u;
    return 0;
}

bool duneos_hal_usj_is_open(void)
{
    return s != NULL;
}

int duneos_hal_usj_take(void *buf, size_t n)
{
    usj_t *u = s;
    uint8_t *out = buf;
    size_t k = 0;
    if (!u) return 0;
    osal_critical_enter(&s_mux);
    while (k < n && u->tail != u->head) out[k++] = u->ring[u->tail++ % RX_RING];
    if (u->rx_masked && RX_RING - (u->head - u->tail) >= PACKET) {
        u->rx_masked = false;
        usb_serial_jtag_ll_ena_intr_mask(USB_SERIAL_JTAG_INTR_SERIAL_OUT_RECV_PKT);
        drain_fifo(u);
    }
    osal_critical_exit(&s_mux);
    return (int)k;
}

bool duneos_hal_usj_readable(void)
{
    usj_t *u = s;
    return u && u->head != u->tail;
}

void duneos_hal_usj_write_closed(const void *buf, size_t n)
{
    static bool stalled;
    const uint8_t *in = buf;
    for (size_t i = 0; i < n; i++) {
        const uint8_t crlf[2] = { '\r', '\n' };
        const uint8_t *p = in[i] == '\n' ? crlf : &in[i];
        for (size_t k = in[i] == '\n' ? 2 : 1; k; k--, p++) {
            uint32_t t0 = osal_uptime_ms();
            while (!usb_serial_jtag_ll_txfifo_writable()) {
                if (stalled || osal_uptime_ms() - t0 >= HOST_GONE_MS) {
                    stalled = true;
                    return;
                }
            }
            stalled = false;
            (void)usb_serial_jtag_ll_write_txfifo(p, 1);
        }
    }
    usb_serial_jtag_ll_txfifo_flush();
}

/* --- Transmit, under tx_lock ------------------------------------------------- */

static void arm_empty(void)
{
    osal_critical_enter(&s_mux);
    usb_serial_jtag_ll_clr_intsts_mask(USB_SERIAL_JTAG_INTR_SERIAL_IN_EMPTY);
    usb_serial_jtag_ll_ena_intr_mask(USB_SERIAL_JTAG_INTR_SERIAL_IN_EMPTY);
    osal_critical_exit(&s_mux);
}

static bool wait_room(usj_t *u, uint32_t last_ms)
{
    while (!usb_serial_jtag_ll_txfifo_writable()) {
        if (u->stalled || osal_uptime_ms() - last_ms >= HOST_GONE_MS) {
            u->stalled = true;
            return false;
        }
        arm_empty();
        /* Emptied between the look and the clear: no interrupt will say so. */
        if (usb_serial_jtag_ll_txfifo_writable()) break;
        (void)osal_sem_take(u->tx_empty, WAKE_CHECK_MS);
    }
    u->stalled = false;
    return true;
}

int duneos_hal_usj_write(const void *buf, size_t n)
{
    usj_t *u = s;
    const uint8_t *in = buf;
    if (!u) return -ENODEV;
    if (osal_mutex_lock_timeout(u->tx_lock, LOCK_MS) != 0) return -EIO;

    size_t i = 0;
    bool cr_sent = false, full = false;
    uint32_t last = osal_uptime_ms();
    while (i < n && wait_room(u, last)) {
        uint8_t pkt[PACKET];
        size_t k = 0, from = i;
        bool from_cr = cr_sent;
        while (k < PACKET && i < n) {
            if (in[i] == '\n' && !cr_sent) {
                pkt[k++] = '\r';
                cr_sent = true;
                continue;
            }
            pkt[k++] = in[i++];
            cr_sent = false;
        }
        size_t took = (size_t)usb_serial_jtag_ll_write_txfifo(pkt, (uint32_t)k);
        usb_serial_jtag_ll_txfifo_flush();
        full = took == PACKET;
        last = osal_uptime_ms();
        if (took < k) {   /* the ROM's own output shares the FIFO: redo from what went in */
            i = from;
            cr_sent = from_cr;
            while (took--) {
                if (in[i] == '\n' && !cr_sent) cr_sent = true;
                else { i++; cr_sent = false; }
            }
        }
    }
    /* A last packet of 64 bytes stays in the host's buffer until an empty one ends the transfer. */
    if (full && wait_room(u, last)) usb_serial_jtag_ll_txfifo_flush();
    osal_mutex_unlock(u->tx_lock);
    return (int)n;
}

#else

#include <errno.h>

int  duneos_hal_usj_open(void) { return -ENODEV; }
bool duneos_hal_usj_is_open(void) { return false; }
int  duneos_hal_usj_take(void *buf, size_t n) { (void)buf; (void)n; return 0; }
bool duneos_hal_usj_readable(void) { return false; }
int  duneos_hal_usj_write(const void *buf, size_t n) { (void)buf; (void)n; return -ENODEV; }
void duneos_hal_usj_write_closed(const void *buf, size_t n) { (void)buf; (void)n; }

#endif
