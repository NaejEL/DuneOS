/*
 * /dev/lirc1 — sub-GHz capture, LIRC mode2 (see lirc_ioctl.h, ADR 071).
 *
 * The CC1101's demodulated data pin (board.yaml lora.gdo2_pin) feeds an RMT
 * receiver, the same peripheral and sample format as /dev/lirc0 but a separate
 * channel, ring and open count: a remote and a sub-GHz capture can run at once.
 * The chip itself is configured from userspace over spidev (ADR 009); this
 * node measures pulse widths and, opened for writing, keys words out on the
 * chip's data input (GDO0) through a second RMT channel with no carrier.
 *
 * Without a carrier the demodulator output is noise and the line never idles,
 * so a frame never ends. The ring therefore wakes its reader mid-frame once it
 * holds CAPTURE_WAKE_WORDS, and an overflow marks one gap and capture resumes
 * as soon as the reader has drained half of the ring (ir_mode2_set_resume).
 *
 * The ring is allocated at open() and freed at close(): a board that never
 * records keeps no internal RAM for it, and the RMT channel is claimed at the
 * same moment, never at boot (driver registration runs on main_task, LEG-37).
 * Silence is bounded by the RMT idle threshold: a gap longer than
 * LIRC_DUNEOS_TIMEOUT_MAX_US is reported as one space of that length.
 */
#include "duneos/dev_driver.h"
#include "duneos/driver_init.h"
#include "duneos/hal_ir.h"
#include "duneos/lirc_ioctl.h"
#include "duneos/stop_wait.h"
#include "duneos/supervisor.h"
#include "duneos/osal.h"
#include "board_config.h"
#include "ir_mode2.h"

#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"

#include <errno.h>
#include <fcntl.h>
#include <string.h>

#ifndef DUNEOS_RADIO_RX_PIN
#error "CONFIG_DUNEOS_DRV_SUBGHZ_RX needs lora.gdo2_pin in board.yaml"
#endif

/* A board with no gdo0_pin is receive-only: write() returns ENODEV. */

/* Words in the capture ring, 8 KiB of internal RAM while the node is open for
 * reading. The slicer's noise runs to tens of thousands of edges per second;
 * a reader that drains every 20 ms must find room for all of them. */
#define CAPTURE_RING_WORDS 2048

/* A reader waiting in select() or read() is woken once this many words are
 * queued, without waiting for a frame end that noise never brings. */
#define CAPTURE_WAKE_WORDS 128

/* One transmission, in words: the app's 16384-sample capture buffer. */
#define TX_MAX_WORDS 32768u
#define TX_SLICE_MS  100u

/* The demodulator output idles low and goes high while the carrier is on. */
#define DEMOD_ACTIVE_LOW false

static ir_mode2_t        s_m2;
static uint32_t         *s_ring;
static portMUX_TYPE      s_mux = portMUX_INITIALIZER_UNLOCKED;
static StaticSemaphore_t s_sem_buf;
static SemaphoreHandle_t s_sem;
static bool              s_open;
static bool              s_tx_claimed;
static volatile uint32_t s_timeout_us = LIRC_DUNEOS_TIMEOUT_MAX_US;

static const duneos_dev_driver_t s_drv_subghz;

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

static void rx_isr_run(void *ctx, int level, uint32_t duration_us)
{
    (void)ctx;
    portENTER_CRITICAL_ISR(&s_mux);
    ir_mode2_feed(&s_m2, level, duration_us);
    portEXIT_CRITICAL_ISR(&s_mux);
}

static bool rx_isr_frame_end(void *ctx)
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
    duneos_dev_select_notify_isr(&s_drv_subghz, &sel_woken);
    return woken == pdTRUE || sel_woken;
}

static bool rx_isr_chunk_end(void *ctx)
{
    (void)ctx;
    portENTER_CRITICAL_ISR(&s_mux);
    bool due = ir_mode2_wake_due(&s_m2, CAPTURE_WAKE_WORDS);
    portEXIT_CRITICAL_ISR(&s_mux);
    if (!due) return false;

    BaseType_t woken = pdFALSE;
    xSemaphoreGiveFromISR(s_sem, &woken);
    int sel_woken = 0;
    duneos_dev_select_notify_isr(&s_drv_subghz, &sel_woken);
    return woken == pdTRUE || sel_woken;
}

static const duneos_hal_ir_rx_ops_t s_ops = {
    .run       = rx_isr_run,
    .frame_end = rx_isr_frame_end,
    .chunk_end = rx_isr_chunk_end,
};

static int sg_open(duneos_devfd_t *fd, int flags)
{
    (void)fd;
    portENTER_CRITICAL(&s_mux);
    bool busy = s_open;
    s_open = true;
    portEXIT_CRITICAL(&s_mux);
    if (busy) { errno = EBUSY; return -1; }

    if (acc_wants_tx(flags)) {
#ifdef DUNEOS_RADIO_TX_PIN
        int trc = duneos_hal_rf_tx_claim(DUNEOS_RADIO_TX_PIN);
#else
        int trc = -ENODEV;
#endif
        if (trc < 0) {
            s_open = false;
            errno = -trc;
            return -1;
        }
        s_tx_claimed = true;
    }
    if (!acc_wants_rx(flags)) return 0;

    if (!s_sem) s_sem = xSemaphoreCreateBinaryStatic(&s_sem_buf);
    xSemaphoreTake(s_sem, 0);
    s_timeout_us = LIRC_DUNEOS_TIMEOUT_MAX_US;

    /* A channel an earlier close() failed to free is released first; its ring
     * stays allocated until it is, since the ISR still writes to it. */
    int rc = duneos_hal_ir_rx_stop(DUNEOS_HAL_IR_RX_SUBGHZ);
    if (rc < 0) {
        s_open = false;
        errno = -rc;
        return -1;
    }
    if (!s_ring) {
        s_ring = osal_mem_alloc(CAPTURE_RING_WORDS * sizeof(uint32_t), OSAL_MEM_INTERNAL);
        if (!s_ring) rc = -ENOMEM;
    }
    if (rc == 0) {
        portENTER_CRITICAL(&s_mux);
        ir_mode2_init(&s_m2, s_ring, CAPTURE_RING_WORDS, DEMOD_ACTIVE_LOW);
        ir_mode2_set_resume(&s_m2, true);
        portEXIT_CRITICAL(&s_mux);
        rc = duneos_hal_ir_rx_start(DUNEOS_HAL_IR_RX_SUBGHZ, DUNEOS_RADIO_RX_PIN,
                                    s_timeout_us, &s_ops, NULL);
    }
    if (rc < 0) {
        if (s_ring) { osal_mem_free(s_ring); s_ring = NULL; }
        if (s_tx_claimed) { (void)duneos_hal_rf_tx_release(); s_tx_claimed = false; }
        s_open = false;
        errno = -rc;
        return -1;
    }
    return 0;
}

static int sg_close(duneos_devfd_t *fd)
{
    (void)fd;
    int rc = duneos_hal_ir_rx_stop(DUNEOS_HAL_IR_RX_SUBGHZ);
    if (rc == 0 && s_ring) {
        osal_mem_free(s_ring);
        s_ring = NULL;
    }
    if (s_tx_claimed) {
        int trc = duneos_hal_rf_tx_release();
        if (trc == 0) s_tx_claimed = false;
        else if (rc == 0) rc = trc;
    }
    s_open = false;
    if (rc < 0) { errno = -rc; return -1; }
    return 0;
}

/* One write() is one transmission, blocking until it is on the wire. The
 * words are read from the caller's buffer in place, 32 bits at a time through
 * memcpy, so an unaligned buffer is safe. */
static ssize_t sg_write(duneos_devfd_t *fd, const void *buf, size_t len)
{
    if (!acc_wants_tx(fd->oflags) || !s_tx_claimed) { errno = EBADF; return -1; }
    size_t words = len / sizeof(uint32_t);
    if (words == 0 || len % sizeof(uint32_t) != 0) { errno = EINVAL; return -1; }
    if (words > TX_MAX_WORDS) { errno = E2BIG; return -1; }

    /* The frame is started once and waited for in slices that mark progress; a stop cancels it
     * at the hardware, which leaves the data line low (carrier off). */
    static const duneos_hal_tx_wait_t wait = { TX_SLICE_MS, duneos_tx_go_on, NULL };
    int rc = duneos_hal_rf_tx_send(buf, words, &wait);
    if (rc < 0) { errno = -rc; return -1; }
    return (ssize_t)len;
}

static bool sg_readable(duneos_devfd_t *fd)
{
    (void)fd;
    portENTER_CRITICAL(&s_mux);
    bool any = s_ring && ir_mode2_count(&s_m2) > 0;
    portEXIT_CRITICAL(&s_mux);
    return any;
}

static ssize_t sg_read(duneos_devfd_t *fd, void *buf, size_t len)
{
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
            /* memcpy: an app buffer need not be word-aligned. */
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
}

static uint32_t tx_features(void)
{
#ifdef DUNEOS_RADIO_TX_PIN
    return LIRC_CAN_SEND_PULSE;
#else
    return 0;
#endif
}

static int sg_ioctl(duneos_devfd_t *fd, int cmd, void *arg)
{
    (void)fd;
    uint32_t v;
    switch (cmd) {
    case LIRC_GET_FEATURES:
    case LIRC_GET_REC_MODE:
        if (!arg) { errno = EFAULT; return -1; }
        v = cmd == LIRC_GET_FEATURES ? (LIRC_CAN_REC_MODE2 | tx_features())
                                     : LIRC_MODE_MODE2;
        memcpy(arg, &v, sizeof(v));
        return 0;
    case LIRC_SET_REC_TIMEOUT: {
        if (!arg) { errno = EFAULT; return -1; }
        memcpy(&v, arg, sizeof(v));
        if (v < LIRC_DUNEOS_TIMEOUT_MIN_US || v > LIRC_DUNEOS_TIMEOUT_MAX_US) {
            errno = EINVAL;
            return -1;
        }
        int rc = duneos_hal_ir_rx_set_timeout(DUNEOS_HAL_IR_RX_SUBGHZ, v);
        if (rc < 0) { errno = -rc; return -1; }
        s_timeout_us = v;
        return 0;
    }
    default:
        errno = ENOTTY;
        return -1;
    }
}

static const duneos_dev_driver_t s_drv_subghz = {
    .name     = "lirc1",
    .open     = sg_open,
    .close    = sg_close,
    .read     = sg_read,
    .write    = sg_write,
    .ioctl    = sg_ioctl,
    .readable = sg_readable,
};

void drv_subghz_rx_register(void)
{
    duneos_dev_register(&s_drv_subghz);
}

DUNEOS_DRIVER_REGISTER(5, drv_subghz_rx_register);
