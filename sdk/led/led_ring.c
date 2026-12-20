/* The ring's policy helper: prefs and theme colours to LEDSTRIP_SET_TRIGGER. The launcher
 * links it for the whole run, so every byte of it is resident RAM: the name tables are packed
 * strings and every palette is the kernel's. */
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

/* A pref is a decimal number, a name only on a panel: the launcher parses it for the whole run,
 * so it carries no table of names. NULL, empty, trailing text or a value over `max` give `dflt`. */
static unsigned num(const char *s, unsigned max, unsigned dflt)
{
    char *end = NULL;
    unsigned long v = s ? strtoul(s, &end, 10) : 0;
    return !s || !s[0] || *end || v > max ? dflt : (unsigned)v;
}

uint8_t led_ring_mode_parse(const char *s)
{
    unsigned m = num(s, N_MODES - 1, LEDSTRIP_TRIG_COMET);
    return m < LEDSTRIP_TRIG_COMET ? LEDSTRIP_TRIG_COMET : (uint8_t)m;
}

uint8_t led_ring_palette_parse(const char *s)
{
    return (uint8_t)num(s, LED_RING_PAL_COUNT - 1, LED_RING_PAL_THEME);
}

uint8_t led_ring_level_parse(const char *s)
{
    unsigned v = num(s, 255, LED_RING_LEVEL_DEFAULT);
    return v < LED_RING_LEVEL_MIN ? LED_RING_LEVEL_MIN : (uint8_t)v;
}

uint8_t led_ring_fx_parse(const char *s)
{
    unsigned fx = num(s, 255, LED_FX_BREATHE);
    for (int i = 0; i < N_FX; i++)
        if (k_fx_id[i] == fx) return (uint8_t)fx;
    return LED_FX_BREATHE;
}

static int hex6(const char *s, uint32_t *out)
{
    uint32_t v = 0;
    for (int i = 0; i < 6; i++) {
        char c = s[i];
        unsigned d = c >= '0' && c <= '9' ? (unsigned)(c - '0')
                   : c >= 'a' && c <= 'f' ? (unsigned)(c - 'a' + 10)
                   : c >= 'A' && c <= 'F' ? (unsigned)(c - 'A' + 10) : 16u;
        if (d > 15) return 0;
        v = v << 4 | d;
    }
    *out = v;
    return 1;
}

uint8_t led_ring_stops_parse(const char *s, uint32_t stops[4])
{
    for (uint8_t n = 0; s && n < 4;) {
        if (!hex6(s, &stops[n++])) return 0;
        s += 6;
        if (!*s) return n >= 2 ? n : 0;
        if (*s != ',') return 0;
        s++;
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


void led_ring_trigger(const led_ring_cfg_t *cfg, int theme_index, duneos_ledstrip_trigger_t *out)
{
    memset(out, 0, sizeof(*out));
    out->mode = cfg->enabled ? cfg->mode : LEDSTRIP_TRIG_NONE;
    out->fx = cfg->fx;
    out->speed = 128;
    out->intensity = 128;
    out->level = cfg->level;

    if (cfg->palette == LED_RING_PAL_CUSTOM) {
        out->pal_src = LEDSTRIP_PAL_STOPS;
        out->pal_arg = cfg->nstops;
        memcpy(out->stops, cfg->stops, cfg->nstops * sizeof(cfg->stops[0]));
    } else if (cfg->palette != LED_RING_PAL_THEME) {
        out->pal_src = LEDSTRIP_PAL_BUILTIN;
        out->pal_arg = (uint8_t)(cfg->palette - LED_RING_PAL_RAINBOW + LED_PALETTE_RAINBOW);
    } else {
        out->pal_src = LEDSTRIP_PAL_THEME;
        out->pal_arg = (uint8_t)(theme_index < 0 ? 0 : theme_index);
    }
}

int led_ring_apply(const char *dev, const led_ring_cfg_t *cfg, int theme_index)
{
    duneos_ledstrip_trigger_t t;
    int fd = open(dev, O_RDONLY);
    if (fd < 0) return -errno;
    led_ring_trigger(cfg, theme_index, &t);
    int rc = ioctl(fd, LEDSTRIP_SET_TRIGGER, &t) < 0 ? -errno : 0;
    close(fd);
    return rc;
}
