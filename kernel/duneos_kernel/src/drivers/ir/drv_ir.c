/*
 * /dev/lirc0 — infrared receive, LIRC mode2 samples (see lirc_ioctl.h).
 *
 * A kernel driver under ADR 009 criterion 2: edge timing at microsecond
 * resolution only exists in the RMT peripheral and its ISR. Protocol decoding
 * stays in userspace (sdk/ir).
 *
 * Registration only adds the node. The RMT channel, its interrupt and the ring
 * are claimed at open() and released at close(): driver registration runs on
 * main_task, whose stack margin is measured per board (LEG-37), and a receiver
 * nobody listens to has no reason to cost an interrupt on every boot.
 */
#include "duneos/dev_driver.h"
#include "duneos/driver_init.h"
#include "duneos/hal_ir.h"
#include "duneos/lirc_ioctl.h"
#include "board_config.h"
#include "ir_mode2.h"

#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"

#include <errno.h>
#include <fcntl.h>
#include <string.h>

#ifndef DUNEOS_IR_RX_PIN
#error "CONFIG_DUNEOS_DRV_IR needs an ir: block with rx_pin in board.yaml"
#endif

/* 1 KiB: a NEC frame is 68 samples, so several frames queue up while an app
 * is busy drawing. */
#define IR_RING_WORDS 256

static uint32_t          s_ring[IR_RING_WORDS];
static ir_mode2_t        s_m2;
static portMUX_TYPE      s_mux = portMUX_INITIALIZER_UNLOCKED;
static StaticSemaphore_t s_sem_buf;
static SemaphoreHandle_t s_sem;
static bool              s_open;
static volatile uint32_t s_timeout_us = LIRC_DUNEOS_TIMEOUT_DEFAULT_US;

static const duneos_dev_driver_t s_drv_ir;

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

static const duneos_hal_ir_rx_ops_t s_ops = {
    .run       = ir_isr_run,
    .frame_end = ir_isr_frame_end,
};

static int ir_open(duneos_devfd_t *fd, int flags)
{
    (void)fd;
    (void)flags;
    portENTER_CRITICAL(&s_mux);
    bool busy = s_open;
    s_open = true;
    portEXIT_CRITICAL(&s_mux);
    if (busy) { errno = EBUSY; return -1; }

    if (!s_sem) s_sem = xSemaphoreCreateBinaryStatic(&s_sem_buf);
    xSemaphoreTake(s_sem, 0);
    s_timeout_us = LIRC_DUNEOS_TIMEOUT_DEFAULT_US;
    portENTER_CRITICAL(&s_mux);
    ir_mode2_init(&s_m2, s_ring, IR_RING_WORDS, DUNEOS_IR_ACTIVE_LOW);
    portEXIT_CRITICAL(&s_mux);

    /* Releases a channel an earlier close() failed to free. */
    int rc = duneos_hal_ir_rx_stop();
    if (rc == 0)
        rc = duneos_hal_ir_rx_start(DUNEOS_IR_RX_PIN, s_timeout_us, &s_ops, NULL);
    if (rc < 0) {
        s_open = false;
        errno = -rc;
        return -1;
    }
    return 0;
}

static int ir_close(duneos_devfd_t *fd)
{
    (void)fd;
    int rc = duneos_hal_ir_rx_stop();
    s_open = false;
    if (rc < 0) { errno = -rc; return -1; }
    return 0;
}

static bool ir_readable(duneos_devfd_t *fd)
{
    (void)fd;
    portENTER_CRITICAL(&s_mux);
    bool any = ir_mode2_count(&s_m2) > 0;
    portEXIT_CRITICAL(&s_mux);
    return any;
}

static ssize_t ir_read(duneos_devfd_t *fd, void *buf, size_t len)
{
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
        xSemaphoreTake(s_sem, portMAX_DELAY);
    }
}

static int ir_ioctl(duneos_devfd_t *fd, int cmd, void *arg)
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
        int rc = duneos_hal_ir_rx_set_timeout(v);
        if (rc < 0) { errno = -rc; return -1; }
        s_timeout_us = v;
        return 0;
    }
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
    .ioctl    = ir_ioctl,
    .readable = ir_readable,
};

void drv_ir_register(void)
{
    duneos_dev_register(&s_drv_ir);
}

DUNEOS_DRIVER_REGISTER(5, drv_ir_register);
