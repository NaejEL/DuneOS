/*
 * /dev/lirc1 — sub-GHz capture, LIRC mode2 (see lirc_ioctl.h, ADR 071).
 *
 * The CC1101's demodulated data pin (board.yaml lora.gdo2_pin) feeds an RMT
 * receiver, the same peripheral and sample format as /dev/lirc0 but a separate
 * channel, ring and open count: a remote and a sub-GHz capture can run at once.
 * Receive only. The chip itself is configured from userspace over spidev
 * (ADR 009); this node only measures pulse widths.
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
#include "duneos/osal.h"
#include "board_config.h"
#include "ir_mode2.h"

#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"

#include <errno.h>
#include <fcntl.h>
#include <string.h>

#ifndef DUNEOS_SUBGHZ_RX_PIN
#error "CONFIG_DUNEOS_DRV_SUBGHZ_RX needs lora.gdo2_pin in board.yaml"
#endif

/* Words in the capture ring: room for the 1024 samples of one replayable
 * capture to be read while the next chunks arrive. */
#define CAPTURE_RING_WORDS 256

/* The demodulator output idles low and goes high while the carrier is on. */
#define DEMOD_ACTIVE_LOW false

static ir_mode2_t        s_m2;
static uint32_t         *s_ring;
static portMUX_TYPE      s_mux = portMUX_INITIALIZER_UNLOCKED;
static StaticSemaphore_t s_sem_buf;
static SemaphoreHandle_t s_sem;
static bool              s_open;
static volatile uint32_t s_timeout_us = LIRC_DUNEOS_TIMEOUT_MAX_US;

static const duneos_dev_driver_t s_drv_subghz;

static bool acc_wants_rx(int flags)
{
    int acc = flags & O_ACCMODE;
    return acc == O_RDONLY || acc == O_RDWR;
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

static const duneos_hal_ir_rx_ops_t s_ops = {
    .run       = rx_isr_run,
    .frame_end = rx_isr_frame_end,
};

static int sg_open(duneos_devfd_t *fd, int flags)
{
    (void)fd;
    portENTER_CRITICAL(&s_mux);
    bool busy = s_open;
    s_open = true;
    portEXIT_CRITICAL(&s_mux);
    if (busy) { errno = EBUSY; return -1; }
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
        portEXIT_CRITICAL(&s_mux);
        rc = duneos_hal_ir_rx_start(DUNEOS_HAL_IR_RX_SUBGHZ, DUNEOS_SUBGHZ_RX_PIN,
                                    s_timeout_us, &s_ops, NULL);
    }
    if (rc < 0) {
        if (s_ring) { osal_mem_free(s_ring); s_ring = NULL; }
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
    s_open = false;
    if (rc < 0) { errno = -rc; return -1; }
    return 0;
}

static ssize_t sg_write(duneos_devfd_t *fd, const void *buf, size_t len)
{
    (void)fd;
    (void)buf;
    (void)len;
    errno = ENODEV;
    return -1;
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
        xSemaphoreTake(s_sem, portMAX_DELAY);
    }
}

static int sg_ioctl(duneos_devfd_t *fd, int cmd, void *arg)
{
    (void)fd;
    uint32_t v;
    switch (cmd) {
    case LIRC_GET_FEATURES:
    case LIRC_GET_REC_MODE:
        if (!arg) { errno = EFAULT; return -1; }
        v = cmd == LIRC_GET_FEATURES ? LIRC_CAN_REC_MODE2 : LIRC_MODE_MODE2;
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
