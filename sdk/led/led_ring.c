/* The ring's policy helper: pref and accent colour to LEDSTRIP_SET_TRIGGER. */
#include "duneos/led_ring.h"

#include "duneos/led.h"

#include <errno.h>
#include <fcntl.h>
#include <string.h>
#include <unistd.h>

int led_ring_enabled(const char *pref_value)
{
    return !(pref_value && pref_value[0] == '0' && pref_value[1] == '\0');
}

static uint8_t linear8(uint8_t srgb)
{
    uint32_t v = ((uint32_t)led_srgb8_to_linear16(srgb) + 128u) >> 8;
    return v > 255u ? 255u : (uint8_t)v;
}

void led_ring_linear(uint32_t srgb, uint8_t out[3])
{
    out[0] = linear8((uint8_t)(srgb >> 16));
    out[1] = linear8((uint8_t)(srgb >> 8));
    out[2] = linear8((uint8_t)srgb);
}

void led_ring_trigger(int enabled, uint32_t accent_srgb, duneos_ledstrip_trigger_t *out)
{
    uint8_t rgb[3];
    led_ring_linear(accent_srgb, rgb);
    memset(out, 0, sizeof(*out));
    out->mode = enabled ? LEDSTRIP_TRIG_INPUT : LEDSTRIP_TRIG_NONE;
    out->level = LED_RING_LEVEL;
    out->r = rgb[0];
    out->g = rgb[1];
    out->b = rgb[2];
}

int led_ring_apply_fd(int fd, int enabled, uint32_t accent_srgb)
{
    duneos_ledstrip_trigger_t t;
    led_ring_trigger(enabled, accent_srgb, &t);
    return ioctl(fd, LEDSTRIP_SET_TRIGGER, &t) < 0 ? -errno : 0;
}

int led_ring_apply(const char *dev, int enabled, uint32_t accent_srgb)
{
    int fd = open(dev, O_RDONLY);
    if (fd < 0) return -errno;
    int rc = led_ring_apply_fd(fd, enabled, accent_srgb);
    close(fd);
    return rc;
}
