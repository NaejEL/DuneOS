/* The ring's policy helper: prefs and theme colours to LEDSTRIP_SET_TRIGGER. The launcher
 * links it for the whole run, so every byte of it is resident RAM: the name tables are packed
 * strings and the colours are built by the kernel, not here. */
#include "duneos/led_ring.h"

#include <errno.h>
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

/* Packed, '\0'-separated: a table of pointers would be writable data in a PIE build and a
 * table of fixed-width rows pads every name. */
static const char k_modes[] = "off\0comet\0wheel\0gauge\0rainbow\0ambient";
#define N_MODES 6
static const char k_pals[] = "theme\0rainbow\0party\0ocean\0forest\0cloud\0lava\0heat\0custom";
static const char k_fx[] = "breathe\0rainbow cycle\0scanner\0comet\0twinkle\0sparkle\0fire\0meteor\0"
                           "gradient\0palette flow";
static const uint8_t k_fx_id[] = {
    LED_FX_BREATHE, LED_FX_RAINBOW_CYCLE, LED_FX_SCANNER, LED_FX_COMET, LED_FX_TWINKLE,
    LED_FX_SPARKLE, LED_FX_FIRE, LED_FX_METEOR, LED_FX_GRADIENT, LED_FX_PALETTE_FLOW,
};
#define N_FX ((int)sizeof(k_fx_id))
const char led_ring_pref_keys[] = LED_RING_PREF_ON "\0" LED_RING_PREF_MODE "\0"
                                  LED_RING_PREF_PALETTE "\0" LED_RING_PREF_LEVEL "\0"
                                  LED_RING_PREF_FX "\0" LED_RING_PREF_STOPS;

static const char *nth(const char *tab, int i)
{
    while (i-- > 0) tab += strlen(tab) + 1;
    return tab;
}

static int find(const char *tab, int n, const char *s)
{
    if (!s) return -1;
    for (int i = 0; i < n; i++, tab += strlen(tab) + 1)
        if (strcmp(s, tab) == 0) return i;
    return -1;
}

uint8_t led_ring_mode_parse(const char *s)
{
    int i = find(k_modes, N_MODES, s);
    return i < 1 ? LEDSTRIP_TRIG_COMET : (uint8_t)i;
}

uint8_t led_ring_palette_parse(const char *s)
{
    int i = find(k_pals, LED_RING_PAL_COUNT, s);
    return i < 0 ? LED_RING_PAL_THEME : (uint8_t)i;
}

uint8_t led_ring_level_parse(const char *s)
{
    char *end = NULL;
    unsigned long v = s ? strtoul(s, &end, 10) : 0;
    if (!s || !s[0] || *end || v > 255ul) return LED_RING_LEVEL_DEFAULT;
    return v < LED_RING_LEVEL_MIN ? LED_RING_LEVEL_MIN : (uint8_t)v;
}

uint8_t led_ring_fx_parse(const char *s)
{
    int i = find(k_fx, N_FX, s);
    return i < 0 ? LED_FX_BREATHE : k_fx_id[i];
}

uint8_t led_ring_stops_parse(const char *s, uint32_t stops[4])
{
    for (uint8_t n = 0; s && n < 4;) {
        char *end;
        unsigned long v = strtoul(s, &end, 16);
        if (end - s != 6) return 0;
        stops[n++] = (uint32_t)v & 0xFFFFFFu;
        if (!*end) return n >= 2 ? n : 0;
        if (*end != ',') return 0;
        s = end + 1;
    }
    return 0;
}

const char *led_ring_mode_name(uint8_t mode)
{
    return mode < N_MODES ? nth(k_modes, mode) : "?";
}

const char *led_ring_palette_name(uint8_t palette)
{
    return palette < LED_RING_PAL_COUNT ? nth(k_pals, palette) : "?";
}

const char *led_ring_fx_name(uint8_t fx)
{
    for (int i = 0; i < N_FX; i++)
        if (k_fx_id[i] == fx) return nth(k_fx, i);
    return "?";
}

size_t led_ring_fx_count(void)
{
    return (size_t)N_FX;
}

uint8_t led_ring_fx_at(size_t index)
{
    return k_fx_id[index < (size_t)N_FX ? index : 0];
}

void led_ring_cfg_parse(led_ring_cfg_t *cfg, const char *on, const char *mode,
                        const char *palette, const char *level, const char *fx,
                        const char *stops)
{
    cfg->enabled = (uint8_t)led_ring_enabled(on);
    cfg->mode = led_ring_mode_parse(mode);
    cfg->palette = led_ring_palette_parse(palette);
    cfg->level = led_ring_level_parse(level);
    cfg->fx = led_ring_fx_parse(fx);
    cfg->nstops = led_ring_stops_parse(stops, cfg->stops);
    if (cfg->palette == LED_RING_PAL_CUSTOM && cfg->nstops == 0) cfg->palette = LED_RING_PAL_THEME;
}


void led_ring_trigger(const led_ring_cfg_t *cfg, const uint32_t *theme, size_t ntheme,
                      duneos_ledstrip_trigger_t *out)
{
    memset(out, 0, sizeof(*out));
    out->mode = cfg->enabled ? cfg->mode : LEDSTRIP_TRIG_NONE;
    out->fx = cfg->fx;
    out->speed = 128;
    out->intensity = 128;
    out->level = cfg->level;

    const uint32_t *stops = theme;
    size_t n = ntheme;
    out->pal_src = LEDSTRIP_PAL_THEME;
    if (cfg->palette == LED_RING_PAL_CUSTOM) {
        stops = cfg->stops;
        n = cfg->nstops;
        out->pal_src = LEDSTRIP_PAL_STOPS;
    } else if (cfg->palette != LED_RING_PAL_THEME) {
        out->pal_src = LEDSTRIP_PAL_BUILTIN;
        out->pal_arg = (uint8_t)(cfg->palette - LED_RING_PAL_RAINBOW + LED_PALETTE_RAINBOW);
        return;
    }
    out->pal_arg = (uint8_t)n;
    memcpy(out->stops, stops, n * sizeof(stops[0]));
}

int led_ring_apply(const char *dev, const led_ring_cfg_t *cfg, const uint32_t *theme,
                   size_t ntheme)
{
    duneos_ledstrip_trigger_t t;
    int fd = open(dev, O_RDONLY);
    if (fd < 0) return -errno;
    led_ring_trigger(cfg, theme, ntheme, &t);
    int rc = ioctl(fd, LEDSTRIP_SET_TRIGGER, &t) < 0 ? -errno : 0;
    close(fd);
    return rc;
}
