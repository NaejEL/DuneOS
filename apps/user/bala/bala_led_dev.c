#include "bala_led_dev.h"

#include <errno.h>
#include <fcntl.h>
#include <string.h>
#include <unistd.h>

uint16_t bala_led_brightness16(int pct)
{
    if (pct < 1) pct = 1;
    if (pct > 100) pct = 100;
    return (uint16_t)(((uint32_t)pct * 65535u + 50u) / 100u);
}

int bala_led_open_node(const char *path, int *fd, duneos_ledstrip_info_t *info)
{
    int f = open(path, O_WRONLY);
    if (f < 0) return -errno;
    if (ioctl(f, LEDSTRIP_GET_INFO, info) < 0) {
        int err = errno;
        close(f);
        return -err;
    }
    if (info->count > BALA_LED_PIXELS_MAX) {
        close(f);
        return -E2BIG;
    }
    *fd = f;
    return 0;
}

void bala_led_dev_init(bala_led_dev_t *d, const bala_led_geom_t *geom, bool enabled, int brightness_pct,
                       bala_led_open_fn open_fn, const char *path)
{
    memset(d, 0, sizeof(*d));
    d->geom = *geom;
    d->open_fn = open_fn;
    d->path = path;
    d->fd = -1;
    d->brightness16 = bala_led_brightness16(brightness_pct);
    d->disabled = !enabled || geom->n == 0;
    bala_led_gauge_palette(&d->pal);
}

static void hold(bala_led_dev_t *d, int fd, const duneos_ledstrip_info_t *info)
{
    d->fd = fd;
    d->held = true;
    d->count = info->count;
    d->has_frame = false;
    d->state_known = false;
}

int bala_led_dev_attach(bala_led_dev_t *d, int fd, const duneos_ledstrip_info_t *info)
{
    if (info->count > BALA_LED_PIXELS_MAX) return -E2BIG;
    for (unsigned b = 0; b < d->geom.n; b++)
        if ((unsigned)d->geom.bar[b].start + d->geom.bar[b].len > info->count) return -E2BIG;
    hold(d, fd, info);
    return 0;
}

void bala_led_dev_open(bala_led_dev_t *d, uint32_t now_ms)
{
    if (d->disabled || d->held) return;
    if (d->next_try_ms && (int32_t)(now_ms - d->next_try_ms) < 0) return;
    int fd = -1;
    duneos_ledstrip_info_t info;
    memset(&info, 0, sizeof(info));
    int rc = d->open_fn(d->path, &fd, &info);
    if (rc == 0) {
        if (bala_led_dev_attach(d, fd, &info) != 0) {
            close(fd);
            d->disabled = true;
        }
        return;
    }
    if (rc == -ENOENT || rc == -E2BIG) {
        d->disabled = true;
        return;
    }
    if (rc == -EBUSY && !d->busy_seen) d->busy_seen = d->busy_notice = true;
    d->next_try_ms = now_ms + BALA_LED_RETRY_MS;
    if (!d->next_try_ms) d->next_try_ms = 1;
}

bool bala_led_dev_busy_notice(bala_led_dev_t *d)
{
    bool n = d->busy_notice;
    d->busy_notice = false;
    return n;
}

bool bala_led_dev_held(const bala_led_dev_t *d)
{
    return d->held;
}

void bala_led_dev_close(bala_led_dev_t *d)
{
    if (d->held) close(d->fd);
    d->held = false;
    d->fd = -1;
}

uint32_t bala_led_dev_wait_ms(const bala_led_dev_t *d, uint32_t now_ms, uint32_t cap_ms)
{
    uint32_t due;
    if (d->held) due = d->has_frame ? d->next_frame_ms : now_ms;
    else if (!d->disabled && d->next_try_ms) due = d->next_try_ms;
    else return cap_ms;
    int32_t wait = (int32_t)(due - now_ms);
    if (wait < 1) return 1;
    return (uint32_t)wait < cap_ms ? (uint32_t)wait : cap_ms;
}

int bala_led_dev_tick(bala_led_dev_t *d, const bala_led_in_t *in, uint32_t now_ms)
{
    bala_led_dev_open(d, now_ms);
    if (!d->held) return 1;
    if (d->has_frame && (int32_t)(now_ms - d->next_frame_ms) < 0) return 1;
    if (!d->has_frame || (int32_t)(now_ms - d->next_frame_ms) >= (int32_t)BALA_LED_FRAME_MS)
        d->next_frame_ms = now_ms + BALA_LED_FRAME_MS;
    else
        d->next_frame_ms += BALA_LED_FRAME_MS;
    d->has_frame = true;

    bala_led_in_t lit = *in;
    lit.gauge_pal = &d->pal;
    bala_led_plan_t plan;
    bala_led_plan(&d->geom, &lit, &plan);
    if (!d->state_known || plan.state != d->state) {
        memset(d->fx_state, 0, sizeof(d->fx_state));
        d->state = plan.state;
        d->state_known = true;
    }
    void *state[BALA_LED_BARS] = { d->fx_state[0], d->fx_state[1] };
    memset(d->frame, 0, sizeof(d->frame));
    bala_led_render(&plan, now_ms, state, d->frame);
    led_output_nodither(d->frame, d->out, d->count, d->brightness16);
    d->frames++;
    ssize_t w = write(d->fd, d->out, 3u * d->count);
    if (w < 0) {
        int err = errno;
        bala_led_dev_close(d);
        d->next_try_ms = now_ms + BALA_LED_RETRY_MS;
        return -err;
    }
    d->writes++;
    return 0;
}
