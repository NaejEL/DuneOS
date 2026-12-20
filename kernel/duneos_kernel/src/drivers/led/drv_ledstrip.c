#include "duneos/dev_driver.h"
#include "duneos/driver_init.h"
#include "duneos/hal_ledstrip.h"
#include "duneos/hal_time.h"
#include "duneos/klog.h"
#include "duneos/ledstrip.h"
#include "duneos/ledstrip_core.h"
#include "duneos/osal.h"
#include "duneos/supervisor.h"
#include "board_config.h"
#include "drv_ledstrip_priv.h"
#include "ledtrig_input.h"

#include <errno.h>
#include <fcntl.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

/*
 * One /dev/ledstrip<N> node per addressable strip board.yaml declares, in
 * declaration order. The arithmetic (wire order, brightness, current budget,
 * write lengths, timing) lives in lib/ledstrip; this file owns the node, its two
 * frame buffers and the one-writer rule. Nothing is claimed at registration: the
 * RMT channel belongs to the writer's descriptor, or to the ring trigger while it
 * has something to show (ledtrig_input.c). A read-only open is an observer.
 */

#define container_of(ptr, type, member) \
    ((type *)((char *)(ptr) - offsetof(type, member)))

#ifdef DUNEOS_LEDSTRIP_COUNT

static const char *TAG = "duneos/ledstrip";

typedef struct {
    int      pin;
    uint16_t size;
    uint8_t  chip;
    uint8_t  order;
    uint8_t  max_brightness;
    uint16_t max_ma;
} strip_cfg_t;

/* pix holds what the app last wrote (R,G,B), wire the limited frame in wire order. */
static const strip_cfg_t k_cfg[] = {
#if DUNEOS_LEDSTRIP_COUNT > 0
    { DUNEOS_LEDSTRIP0_PIN, DUNEOS_LEDSTRIP0_SIZE, DUNEOS_LEDSTRIP0_CHIP, DUNEOS_LEDSTRIP0_ORDER,
      DUNEOS_LEDSTRIP0_MAX_BRIGHTNESS, DUNEOS_LEDSTRIP0_MAX_MA },
#endif
#if DUNEOS_LEDSTRIP_COUNT > 1
    { DUNEOS_LEDSTRIP1_PIN, DUNEOS_LEDSTRIP1_SIZE, DUNEOS_LEDSTRIP1_CHIP, DUNEOS_LEDSTRIP1_ORDER,
      DUNEOS_LEDSTRIP1_MAX_BRIGHTNESS, DUNEOS_LEDSTRIP1_MAX_MA },
#endif
#if DUNEOS_LEDSTRIP_COUNT > 2
    { DUNEOS_LEDSTRIP2_PIN, DUNEOS_LEDSTRIP2_SIZE, DUNEOS_LEDSTRIP2_CHIP, DUNEOS_LEDSTRIP2_ORDER,
      DUNEOS_LEDSTRIP2_MAX_BRIGHTNESS, DUNEOS_LEDSTRIP2_MAX_MA },
#endif
#if DUNEOS_LEDSTRIP_COUNT > 3
    { DUNEOS_LEDSTRIP3_PIN, DUNEOS_LEDSTRIP3_SIZE, DUNEOS_LEDSTRIP3_CHIP, DUNEOS_LEDSTRIP3_ORDER,
      DUNEOS_LEDSTRIP3_MAX_BRIGHTNESS, DUNEOS_LEDSTRIP3_MAX_MA },
#endif
};
#define STRIP_COUNT ((unsigned)(sizeof(k_cfg) / sizeof(k_cfg[0])))

#if DUNEOS_LEDSTRIP_COUNT > 0
static uint8_t s_pix0[3 * DUNEOS_LEDSTRIP0_SIZE], s_wire0[3 * DUNEOS_LEDSTRIP0_SIZE];
#endif
#if DUNEOS_LEDSTRIP_COUNT > 1
static uint8_t s_pix1[3 * DUNEOS_LEDSTRIP1_SIZE], s_wire1[3 * DUNEOS_LEDSTRIP1_SIZE];
#endif
#if DUNEOS_LEDSTRIP_COUNT > 2
static uint8_t s_pix2[3 * DUNEOS_LEDSTRIP2_SIZE], s_wire2[3 * DUNEOS_LEDSTRIP2_SIZE];
#endif
#if DUNEOS_LEDSTRIP_COUNT > 3
static uint8_t s_pix3[3 * DUNEOS_LEDSTRIP3_SIZE], s_wire3[3 * DUNEOS_LEDSTRIP3_SIZE];
#endif

typedef struct {
    duneos_dev_driver_t drv;            /* first: container_of target */
    char                name_buf[16];   /* "ledstrip<N>" */
    unsigned            id;
    const strip_cfg_t  *cfg;
    uint8_t            *pix;
    uint8_t            *wire;
    osal_mutex_t        lock;
    bool                opened;         /* a writer holds the node */
#ifdef CONFIG_DUNEOS_LEDTRIG_INPUT
    bool                trig_claim;     /* the trigger holds the RMT channel */
#endif
    uint8_t             cap_scale;
    uint16_t            est_ma;
    uint16_t            emit_us, queue_us, wait_us, render_us;
    uint32_t            at_ms;
} strip_t;

static strip_t s_strips[STRIP_COUNT];

static strip_t *strip_from_fd(const duneos_devfd_t *fd)
{
    return container_of(fd->drv, strip_t, drv);
}

static uint32_t send_timeout_ms(const strip_t *s)
{
    return ledstrip_frame_us((ledstrip_chip_t)s->cfg->chip, s->cfg->size) / 1000u + 100u;
}

/* Applies the board's brightness limit and current budget to pix, puts the result
 * in wire order and sends it. Called with the lock held. */
static int emit(strip_t *s)
{
    const strip_cfg_t *c = s->cfg;
    size_t bytes = 3u * c->size;
    uint64_t t0 = duneos_hal_monotonic_us();

    memcpy(s->wire, s->pix, bytes);
    if (c->max_brightness != 255u) {
        for (size_t i = 0; i < bytes; i++)
            s->wire[i] = ledstrip_scale8(s->wire[i], c->max_brightness);
    }
    uint8_t scale = 255;
    uint32_t est = ledstrip_cap_frame(s->wire, c->size, c->max_ma, &scale);
    s->cap_scale = scale;
    s->est_ma = est > UINT16_MAX ? UINT16_MAX : (uint16_t)est;

    for (size_t i = 0; i < c->size; i++) {
        uint8_t out[3];
        ledstrip_permute((ledstrip_order_t)c->order, &s->wire[3 * i], out);
        memcpy(&s->wire[3 * i], out, 3);
    }
    uint64_t spent = duneos_hal_monotonic_us() - t0;
    s->at_ms = (uint32_t)(t0 / 1000u);
    s->render_us = 0;
    s->emit_us = spent > UINT16_MAX ? UINT16_MAX : (uint16_t)spent;
    duneos_hal_ledstrip_times_t times = { 0, 0 };
    int rc = duneos_hal_ledstrip_send(s->id, s->wire, bytes, send_timeout_ms(s), &times);
    s->queue_us = times.queue_us;
    s->wait_us = times.wait_us;
    return rc;
}

static bool is_observer(const duneos_devfd_t *fd)
{
    return (fd->oflags & O_ACCMODE) == O_RDONLY;
}

static int strip_open(duneos_devfd_t *fd, int flags)
{
    if ((flags & O_ACCMODE) == O_RDONLY) return 0;
    strip_t *s = strip_from_fd(fd);

    osal_mutex_lock(s->lock);
    if (s->opened) {
        osal_mutex_unlock(s->lock);
        return -EBUSY;
    }
#ifdef CONFIG_DUNEOS_LEDTRIG_INPUT
    if (s->trig_claim) {
        /* The trigger's channel passes to the writer; what it left lit goes dark. */
        s->trig_claim = false;
        memset(s->pix, 0, 3u * s->cfg->size);
        emit(s);
    } else
#endif
    {
        int rc = duneos_hal_ledstrip_claim(s->id, s->cfg->pin, s->cfg->chip);
        if (rc != 0) {
            osal_mutex_unlock(s->lock);
            klog_w(TAG, "%s: RMT channel claim failed (%d)", s->name_buf, rc);
            return rc == -ENOMEM ? -ENOMEM : -EBUSY;
        }
    }
    s->opened = true;
    memset(s->pix, 0, 3u * s->cfg->size);
    s->cap_scale = 255;
    s->est_ma = (uint16_t)s->cfg->size;
    osal_mutex_unlock(s->lock);
#ifdef CONFIG_DUNEOS_LEDTRIG_INPUT
    if (s->id == DUNEOS_LEDRING_STRIP) ledtrig_input_set_suspended(true);
#endif
    return 0;
}

static int strip_close(duneos_devfd_t *fd)
{
    if (is_observer(fd)) return 0;
    strip_t *s = strip_from_fd(fd);

    duneos_supervisor_io_enter();
    osal_mutex_lock(s->lock);
    if (s->opened) {
        memset(s->pix, 0, 3u * s->cfg->size);
        if (emit(s) != 0) klog_w(TAG, "%s: black frame on close failed", s->name_buf);
        duneos_hal_ledstrip_release(s->id);
        s->opened = false;
    }
    osal_mutex_unlock(s->lock);
    duneos_supervisor_io_leave();
#ifdef CONFIG_DUNEOS_LEDTRIG_INPUT
    if (s->id == DUNEOS_LEDRING_STRIP) ledtrig_input_set_suspended(false);
#endif
    return 0;
}

static ssize_t strip_write(duneos_devfd_t *fd, const void *buf, size_t len)
{
    if (is_observer(fd)) return -EBADF;
    strip_t *s = strip_from_fd(fd);
    int px = ledstrip_write_pixels(len, s->cfg->size);
    if (px < 0) return px;

    duneos_supervisor_io_enter();
    osal_mutex_lock(s->lock);
    memcpy(s->pix, buf, 3u * (size_t)px);
    int rc = emit(s);
    osal_mutex_unlock(s->lock);
    duneos_supervisor_io_leave();
    return rc == 0 ? (ssize_t)(3 * px) : rc;
}

static int ioctl_info(strip_t *s, void *arg)
{
    duneos_ledstrip_info_t info = {
        .count          = s->cfg->size,
        .chip           = s->cfg->chip,
        .order          = s->cfg->order,
        .max_brightness = s->cfg->max_brightness,
        .max_ma         = s->cfg->max_ma,
    };
    osal_mutex_lock(s->lock);
    info.cap_scale = s->cap_scale;
    info.est_ma = s->est_ma;
    osal_mutex_unlock(s->lock);
    memcpy(arg, &info, sizeof(info));
    return 0;
}

static int ioctl_frame(strip_t *s, void *arg)
{
    duneos_ledstrip_frame_t out;
    memset(&out, 0, sizeof(out));
    out.count = s->cfg->size;
    out.n = s->cfg->size < LEDSTRIP_FRAME_MAX ? s->cfg->size : LEDSTRIP_FRAME_MAX;
    osal_mutex_lock(s->lock);
    for (unsigned i = 0; i < out.n; i++)
        ledstrip_unpermute((ledstrip_order_t)s->cfg->order, &s->wire[3 * i], &out.rgb[3 * i]);
    out.emit_us = s->emit_us;
    out.queue_us = s->queue_us;
    out.wait_us = s->wait_us;
    out.render_us = s->render_us;
    out.at_ms = s->at_ms;
    osal_mutex_unlock(s->lock);
    memcpy(arg, &out, sizeof(out));
    return 0;
}

static bool has_ring(const strip_t *s)
{
#ifdef CONFIG_DUNEOS_LEDTRIG_INPUT
    return s->id == DUNEOS_LEDRING_STRIP;
#else
    (void)s;
    return false;
#endif
}

static int strip_ioctl(duneos_devfd_t *fd, int cmd, void *arg)
{
    strip_t *s = strip_from_fd(fd);

    switch (cmd) {
    case LEDSTRIP_GET_INFO:
        if (!duneos_supervisor_check_app_writable_ptr(arg, sizeof(duneos_ledstrip_info_t)))
            return -EFAULT;
        return ioctl_info(s, arg);
    case LEDSTRIP_GET_FRAME:
        if (!duneos_supervisor_check_app_writable_ptr(arg, sizeof(duneos_ledstrip_frame_t)))
            return -EFAULT;
        return ioctl_frame(s, arg);
    case LEDSTRIP_GET_TRIGGER: {
        if (!duneos_supervisor_check_app_writable_ptr(arg, sizeof(duneos_ledstrip_trigger_t)))
            return -EFAULT;
        duneos_ledstrip_trigger_t t;
        ledtrig_input_get(&t);
        if (!has_ring(s)) t.mode = LEDSTRIP_TRIG_NONE;
        memcpy(arg, &t, sizeof(t));
        return 0;
    }
    case LEDSTRIP_SET_TRIGGER: {
        if (!duneos_supervisor_check_app_writable_ptr(arg, sizeof(duneos_ledstrip_trigger_t)))
            return -EFAULT;
        duneos_ledstrip_trigger_t t;
        memcpy(&t, arg, sizeof(t));
        if (t.mode > LEDSTRIP_TRIG_AMBIENT) return -EINVAL;
        if (!has_ring(s)) return t.mode != LEDSTRIP_TRIG_NONE ? -ENOTSUP : 0;
        return ledtrig_input_set(&t);
    }
    default:
        return -ENOTTY;
    }
}

#ifdef CONFIG_DUNEOS_LEDTRIG_INPUT
int ledstrip_trig_frame(unsigned id, const uint8_t *rgb, uint32_t render_us)
{
    strip_t *s = &s_strips[id];
    int rc = 0;

    osal_mutex_lock(s->lock);
    if (s->opened) {
        rc = -EBUSY;
    } else {
        if (!s->trig_claim) {
            rc = duneos_hal_ledstrip_claim(s->id, s->cfg->pin, s->cfg->chip);
            if (rc == 0) s->trig_claim = true;
        }
        if (rc == 0) {
            memcpy(s->pix, rgb, 3u * s->cfg->size);
            rc = emit(s);
            s->render_us = render_us > UINT16_MAX ? UINT16_MAX : (uint16_t)render_us;
        }
    }
    osal_mutex_unlock(s->lock);
    return rc;
}

void ledstrip_trig_release(unsigned id)
{
    strip_t *s = &s_strips[id];

    osal_mutex_lock(s->lock);
    if (s->trig_claim && !s->opened) {
        duneos_hal_ledstrip_release(s->id);
        s->trig_claim = false;
    }
    osal_mutex_unlock(s->lock);
}
#endif

void drv_ledstrip_register(void)
{
    uint8_t *pix[]  = {
#if DUNEOS_LEDSTRIP_COUNT > 0
        s_pix0,
#endif
#if DUNEOS_LEDSTRIP_COUNT > 1
        s_pix1,
#endif
#if DUNEOS_LEDSTRIP_COUNT > 2
        s_pix2,
#endif
#if DUNEOS_LEDSTRIP_COUNT > 3
        s_pix3,
#endif
    };
    uint8_t *wire[] = {
#if DUNEOS_LEDSTRIP_COUNT > 0
        s_wire0,
#endif
#if DUNEOS_LEDSTRIP_COUNT > 1
        s_wire1,
#endif
#if DUNEOS_LEDSTRIP_COUNT > 2
        s_wire2,
#endif
#if DUNEOS_LEDSTRIP_COUNT > 3
        s_wire3,
#endif
    };

    for (unsigned i = 0; i < STRIP_COUNT; i++) {
        strip_t *s = &s_strips[i];
        s->id   = i;
        s->cfg  = &k_cfg[i];
        s->pix  = pix[i];
        s->wire = wire[i];
        s->lock = osal_mutex_create();
        if (!s->lock) {
            klog_e(TAG, "ledstrip%u: mutex alloc failed", i);
            continue;
        }
        snprintf(s->name_buf, sizeof(s->name_buf), "ledstrip%u", i);
        s->drv.name  = s->name_buf;
        s->drv.open  = strip_open;
        s->drv.close = strip_close;
        s->drv.write = strip_write;
        s->drv.ioctl = strip_ioctl;
        if (duneos_dev_register(&s->drv) != 0)
            klog_e(TAG, "%s: dev_register failed", s->name_buf);
    }
    ledtrig_input_init();
}

#else  /* a board with no addressable strip exposes no node */

void drv_ledstrip_register(void) {}

#endif

DUNEOS_DRIVER_REGISTER(5, drv_ledstrip_register);
