/* Device glue: open, info, frame-rate-capped show. */
#include "duneos/led_strip.h"

#include <errno.h>
#include <fcntl.h>
#include <string.h>
#include <unistd.h>

void led_strip_set_fps(led_strip_t *strip, unsigned fps)
{
    strip->interval_q8 = fps ? (uint32_t)((1000u * 256u) / fps) : 0u;
}

int led_strip_attach(led_strip_t *strip, int fd, const duneos_ledstrip_info_t *info)
{
    if (info->count > LED_STRIP_MAX_PIXELS) return -E2BIG;
    memset(strip, 0, sizeof(*strip));
    strip->fd = fd;
    strip->info = *info;
    strip->brightness16 = 65535;
    strip->dither = 1;
    led_strip_set_fps(strip, LED_STRIP_DEFAULT_FPS);
    return 0;
}

int led_strip_open(const char *path, led_strip_t *strip)
{
    int fd = open(path, O_WRONLY);
    if (fd < 0) return -errno;
    duneos_ledstrip_info_t info;
    if (ioctl(fd, LEDSTRIP_GET_INFO, &info) < 0) {
        int err = errno;
        close(fd);
        return -err;
    }
    int rc = led_strip_attach(strip, fd, &info);
    if (rc < 0) close(fd);
    return rc;
}

int led_strip_refresh(led_strip_t *strip)
{
    duneos_ledstrip_info_t info;
    if (ioctl(strip->fd, LEDSTRIP_GET_INFO, &info) < 0) return -errno;
    strip->info = info;
    return 0;
}

int led_strip_show(led_strip_t *strip, const led_rgb16_t *frame16, uint32_t now_ms)
{
    uint32_t dt = now_ms - strip->last_seen_ms;
    strip->last_seen_ms = now_ms;
    if (strip->has_written) {
        /* Time since the last call earns the right to write; a long gap earns
         * one frame, never a burst. */
        strip->credit_q8 += (uint64_t)dt << 8;
        if (strip->credit_q8 < strip->interval_q8) return 1;
        strip->credit_q8 -= strip->interval_q8;
        if (strip->credit_q8 >= strip->interval_q8) strip->credit_q8 = 0;
    }

    size_t n = strip->info.count;
    if (strip->dither) led_output(frame16, strip->out, n, strip->brightness16, strip->frame);
    else led_output_nodither(frame16, strip->out, n, strip->brightness16);
    strip->frame++;
    strip->has_written = 1;
    ssize_t w = write(strip->fd, strip->out, 3u * n);
    return w < 0 ? -errno : 0;
}

int led_strip_close(led_strip_t *strip)
{
    return close(strip->fd) < 0 ? -errno : 0;
}
