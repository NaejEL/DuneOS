/*
 * /dev/lirc0 — infrared receive and transmit, LIRC mode2 (see lirc_ioctl.h).
 *
 * A kernel driver under ADR 009 criterion 2: edge timing at microsecond
 * resolution and the carrier only exist in the RMT peripheral and its ISR.
 * Protocol encoding/decoding stays in userspace (sdk/ir).
 *
 * Registration only adds the node. The RMT channels (RX, TX, each on its own
 * pin) are claimed at open() by access mode — O_RDONLY the receiver, O_WRONLY
 * the transmitter, O_RDWR both — and released at close(): driver registration
 * runs on main_task, whose stack margin is measured per board (LEG-37), and a
 * channel nobody opened has no reason to cost a peripheral on every boot. TX
 * exists only on a board whose ir: declares tx_pin (DUNEOS_IR_TX_PIN); write()
 * returns ENODEV elsewhere. A board whose ir: declares only tx_pin links no
 * receiver and no ring, reports LIRC_CAN_SEND_PULSE alone, and refuses an open
 * that asks for read access with ENODEV.
 */
#include "duneos/dev_driver.h"
#include "duneos/driver_init.h"
#include "duneos/hal_ir.h"
#include "duneos/lirc_ioctl.h"
#include "duneos/rf_tx_pack.h"
#include "duneos/supervisor.h"
#include "board_config.h"
#include "ir_mode2.h"

#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"

#include <errno.h>
#include <fcntl.h>
#include <string.h>

#if !defined(DUNEOS_IR_RX_PIN) && !defined(DUNEOS_IR_TX_PIN)
#error "CONFIG_DUNEOS_DRV_IR needs an ir: block with rx_pin or tx_pin in board.yaml"
#endif

static portMUX_TYPE      s_mux = portMUX_INITIALIZER_UNLOCKED;
static bool              s_open;

/* The bound on the words one write() sends: the raw bound of a learned signal.
 * The HAL packs them into RMT symbols from the interrupt with unaligned-safe
 * loads, so the app's buffer is handed over as it is. */
#define IR_TX_MAX_WORDS 1024
#define IR_TX_PIECE_US     1000000u
#define IR_TX_WORD_MAX_US  4000000u

#ifdef DUNEOS_IR_RX_PIN
static uint32_t          s_ring[IR_MODE2_RING_WORDS];
static ir_mode2_t        s_m2;
static StaticSemaphore_t s_sem_buf;
static SemaphoreHandle_t s_sem;
static volatile uint32_t s_timeout_us = LIRC_DUNEOS_TIMEOUT_DEFAULT_US;
#endif

#ifdef DUNEOS_IR_TX_PIN
static uint32_t          s_carrier_hz = LIRC_DUNEOS_CARRIER_DEFAULT_HZ;
static uint32_t          s_duty_pct   = LIRC_DUNEOS_DUTY_DEFAULT_PCT;
#endif

static const duneos_dev_driver_t s_drv_ir;

static bool acc_wants_rx(int flags)
{
    int acc = flags & O_ACCMODE;
    return acc == O_RDONLY || acc == O_RDWR;
}

static bool acc_wants_tx(int flags)
{
    int acc = flags & O_ACCMODE;
    return acc == O_WRONLY || acc == O_RDWR;
}

#ifdef DUNEOS_IR_RX_PIN
static void ir_isr_run(void *ctx, int level, uint32_t duration_us)
{
    (void)ctx;
    portENTER_CRITICAL_ISR(&s_mux);
    ir_mode2_feed(&s_m2, level, duration_us);
    portEXIT_CRITICAL_ISR(&s_mux);
}

static bool ir_isr_frame_end(void *ctx)
{
    (void)ctx;
    portENTER_CRITICAL_ISR(&s_mux);
    ir_mode2_end(&s_m2, s_timeout_us);
    bool queued = ir_mode2_count(&s_m2) > 0;
    portEXIT_CRITICAL_ISR(&s_mux);
    if (!queued) return false;

    BaseType_t woken = pdFALSE;
    xSemaphoreGiveFromISR(s_sem, &woken);
    int sel_woken = 0;
    duneos_dev_select_notify_isr(&s_drv_ir, &sel_woken);
    return woken == pdTRUE || sel_woken;
}

static bool ir_isr_chunk_end(void *ctx)
{
    (void)ctx;
    portENTER_CRITICAL_ISR(&s_mux);
    bool due = ir_mode2_wake_due(&s_m2, IR_MODE2_WAKE_WORDS);
    portEXIT_CRITICAL_ISR(&s_mux);
    if (!due) return false;

    BaseType_t woken = pdFALSE;
    xSemaphoreGiveFromISR(s_sem, &woken);
    int sel_woken = 0;
    duneos_dev_select_notify_isr(&s_drv_ir, &sel_woken);
    return woken == pdTRUE || sel_woken;
}

static const duneos_hal_ir_rx_ops_t s_ops = {
    .run       = ir_isr_run,
    .frame_end = ir_isr_frame_end,
    .chunk_end = ir_isr_chunk_end,
};
#endif

static int ir_open(duneos_devfd_t *fd, int flags)
{
    (void)fd;
#ifndef DUNEOS_IR_RX_PIN
    if (acc_wants_rx(flags)) { errno = ENODEV; return -1; }
#endif
    portENTER_CRITICAL(&s_mux);
    bool busy = s_open;
    s_open = true;
    portEXIT_CRITICAL(&s_mux);
    if (busy) { errno = EBUSY; return -1; }

    int rc = 0;

#ifdef DUNEOS_IR_RX_PIN
    if (acc_wants_rx(flags)) {
        if (!s_sem) s_sem = xSemaphoreCreateBinaryStatic(&s_sem_buf);
        xSemaphoreTake(s_sem, 0);
        s_timeout_us = LIRC_DUNEOS_TIMEOUT_DEFAULT_US;
        portENTER_CRITICAL(&s_mux);
        ir_mode2_init(&s_m2, s_ring, IR_MODE2_RING_WORDS, DUNEOS_IR_ACTIVE_LOW);
        portEXIT_CRITICAL(&s_mux);

        /* Releases a channel an earlier close() failed to free. */
        rc = duneos_hal_ir_rx_stop(DUNEOS_HAL_IR_RX_REMOTE);
        if (rc == 0)
            rc = duneos_hal_ir_rx_start(DUNEOS_HAL_IR_RX_REMOTE, DUNEOS_IR_RX_PIN, s_timeout_us, &s_ops, NULL);
        if (rc < 0) {
            s_open = false;
            errno = -rc;
            return -1;
        }
    }
#endif

#ifdef DUNEOS_IR_TX_PIN
    if (acc_wants_tx(flags)) {
        s_carrier_hz = LIRC_DUNEOS_CARRIER_DEFAULT_HZ;
        s_duty_pct   = LIRC_DUNEOS_DUTY_DEFAULT_PCT;
        rc = duneos_hal_ir_tx_release();
        if (rc == 0) rc = duneos_hal_ir_tx_claim(DUNEOS_IR_TX_PIN);
        if (rc < 0) {
#ifdef DUNEOS_IR_RX_PIN
            (void)duneos_hal_ir_rx_stop(DUNEOS_HAL_IR_RX_REMOTE);
#endif
            s_open = false;
            errno = -rc;
            return -1;
        }
    }
#endif
    return 0;
}

static int ir_close(duneos_devfd_t *fd)
{
    (void)fd;
    int rc = 0;
#ifdef DUNEOS_IR_RX_PIN
    rc = duneos_hal_ir_rx_stop(DUNEOS_HAL_IR_RX_REMOTE);
#endif
#ifdef DUNEOS_IR_TX_PIN
    int tc = duneos_hal_ir_tx_release();
    if (rc == 0) rc = tc;
#endif
    s_open = false;
    if (rc < 0) { errno = -rc; return -1; }
    return 0;
}

#ifdef DUNEOS_IR_TX_PIN
static int tx_send(void *ctx, const void *words, size_t n)
{
    (void)ctx;
    return duneos_hal_ir_tx_send(s_carrier_hz, s_duty_pct, words, n);
}

static bool tx_stopped(void *ctx)
{
    (void)ctx;
    return duneos_supervisor_stop_pending() || duneos_supervisor_stop_overdue();
}

static void tx_progress(void *ctx)
{
    (void)ctx;
    duneos_supervisor_io_progress();
}
#endif

static ssize_t ir_write(duneos_devfd_t *fd, const void *buf, size_t len)
{
#ifdef DUNEOS_IR_TX_PIN
    if (!acc_wants_tx(fd->oflags)) { errno = EBADF; return -1; }
    size_t n = len / sizeof(uint32_t);
    if (n == 0 || n > IR_TX_MAX_WORDS) { errno = EINVAL; return -1; }
    if (!rf_tx_words_within(buf, n, IR_TX_WORD_MAX_US)) { errno = EINVAL; return -1; }

    /* The frame goes out in pieces of about IR_TX_PIECE_US, each sent inside this call's
     * kernel section: a whole list can last for minutes, and a section that reports no
     * progress for 15 s reboots the board. A stop request ends it between two pieces,
     * and each piece sent is progress. */
    static const rf_tx_ops_t ops = { tx_send, tx_stopped, tx_progress, NULL };
    long sent = rf_tx_send_pieces(buf, n, IR_TX_PIECE_US, &ops);
    if (sent < 0) { errno = (int)-sent; return -1; }
    return (ssize_t)((size_t)sent * sizeof(uint32_t));
#else
    (void)fd;
    (void)buf;
    (void)len;
    errno = ENODEV;
    return -1;
#endif
}

#ifdef DUNEOS_IR_RX_PIN
static bool ir_readable(duneos_devfd_t *fd)
{
    (void)fd;
    portENTER_CRITICAL(&s_mux);
    bool any = ir_mode2_count(&s_m2) > 0;
    portEXIT_CRITICAL(&s_mux);
    return any;
}
#endif

static ssize_t ir_read(duneos_devfd_t *fd, void *buf, size_t len)
{
#ifndef DUNEOS_IR_RX_PIN
    (void)fd;
    (void)buf;
    (void)len;
    errno = ENODEV;
    return -1;
#else
    /* A write-only open never started the receiver nor created s_sem; without
     * this guard a read() would block forever on (or take a NULL) semaphore.
     * Mirror of the acc_wants_tx check in ir_write. */
    if (!acc_wants_rx(fd->oflags)) { errno = EBADF; return -1; }

    size_t want = len / sizeof(uint32_t);
    if (want == 0) { errno = EINVAL; return -1; }

    for (;;) {
        size_t got = 0;
        uint32_t chunk[16];
        while (got < want) {
            size_t ask = want - got;
            if (ask > sizeof(chunk) / sizeof(chunk[0]))
                ask = sizeof(chunk) / sizeof(chunk[0]);
            portENTER_CRITICAL(&s_mux);
            size_t n = ir_mode2_pop(&s_m2, chunk, ask);
            portEXIT_CRITICAL(&s_mux);
            if (n == 0) break;
            /* memcpy: an app buffer need not be word-aligned, and an unaligned
             * 32-bit store faults on Xtensa. */
            memcpy((uint8_t *)buf + got * sizeof(uint32_t), chunk,
                   n * sizeof(uint32_t));
            got += n;
        }
        if (got > 0) return (ssize_t)(got * sizeof(uint32_t));
        if (fd->oflags & O_NONBLOCK) { errno = EAGAIN; return -1; }
        /* Inside a kernel section: sliced, so a stop request ends it. */
        xSemaphoreTake(s_sem, pdMS_TO_TICKS(100));
        if (duneos_supervisor_stop_pending() || duneos_supervisor_stop_overdue()) { errno = EINTR; return -1; }
    }
#endif
}

static int ir_ioctl(duneos_devfd_t *fd, int cmd, void *arg)
{
    (void)fd;
    uint32_t v;
    switch (cmd) {
    case LIRC_GET_FEATURES:
        if (!arg) { errno = EFAULT; return -1; }
        v = 0;
#ifdef DUNEOS_IR_RX_PIN
        v |= LIRC_CAN_REC_MODE2;
#endif
#ifdef DUNEOS_IR_TX_PIN
        v |= LIRC_CAN_SEND_PULSE;
#endif
        memcpy(arg, &v, sizeof(v));
        return 0;
#ifdef DUNEOS_IR_RX_PIN
    case LIRC_GET_REC_MODE:
        if (!arg) { errno = EFAULT; return -1; }
        v = LIRC_MODE_MODE2;
        memcpy(arg, &v, sizeof(v));
        return 0;
#endif
#ifdef DUNEOS_IR_TX_PIN
    case LIRC_SET_SEND_CARRIER:
        if (!arg) { errno = EFAULT; return -1; }
        memcpy(&v, arg, sizeof(v));
        if (v < LIRC_DUNEOS_CARRIER_MIN_HZ || v > LIRC_DUNEOS_CARRIER_MAX_HZ) {
            errno = EINVAL;
            return -1;
        }
        s_carrier_hz = v;
        return 0;
    case LIRC_SET_SEND_DUTY_CYCLE:
        if (!arg) { errno = EFAULT; return -1; }
        memcpy(&v, arg, sizeof(v));
        if (v < LIRC_DUNEOS_DUTY_MIN_PCT || v > LIRC_DUNEOS_DUTY_MAX_PCT) {
            errno = EINVAL;
            return -1;
        }
        s_duty_pct = v;
        return 0;
#endif
#ifdef DUNEOS_IR_RX_PIN
    case LIRC_SET_REC_TIMEOUT: {
        if (!arg) { errno = EFAULT; return -1; }
        memcpy(&v, arg, sizeof(v));
        if (v < LIRC_DUNEOS_TIMEOUT_MIN_US || v > LIRC_DUNEOS_TIMEOUT_MAX_US) {
            errno = EINVAL;
            return -1;
        }
        int rc = duneos_hal_ir_rx_set_timeout(DUNEOS_HAL_IR_RX_REMOTE, v);
        if (rc < 0) { errno = -rc; return -1; }
        s_timeout_us = v;
        return 0;
    }
#endif
    default:
        errno = ENOTTY;
        return -1;
    }
}

static const duneos_dev_driver_t s_drv_ir = {
    .name     = "lirc0",
    .open     = ir_open,
    .close    = ir_close,
    .read     = ir_read,
    .write    = ir_write,
    .ioctl    = ir_ioctl,
#ifdef DUNEOS_IR_RX_PIN
    .readable = ir_readable,
#endif
};

void drv_ir_register(void)
{
    duneos_dev_register(&s_drv_ir);
}

DUNEOS_DRIVER_REGISTER(5, drv_ir_register);
