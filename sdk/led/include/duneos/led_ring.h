#pragma once

/*
 * The policy half of the LED ring around the encoder (LED-RING-01, ADR 081): the
 * kernel lights the ring for the knob, an app only says whether, in which mode,
 * with which palette and how bright. Opens the node read-only, so it never takes
 * the strip from an app that writes to it, and never allocates.
 */

#include <stddef.h>
#include <stdint.h>

#include "duneos/led.h"
#include "duneos/led_fx.h"
#include "duneos/ledstrip.h"

#define LED_RING_PREF_ON      "led.ring"          /* "0" off; absent or anything else on */
#define LED_RING_PREF_MODE    "led.ring.mode"     /* LEDSTRIP_TRIG_COMET..AMBIENT, 1..5 */
#define LED_RING_PREF_PALETTE "led.ring.palette"  /* led_ring_pal_t, 0..8 */
#define LED_RING_PREF_LEVEL   "led.ring.level"    /* decimal 8..255 */
#define LED_RING_PREF_FX      "led.ring.fx"       /* an ambient effect's led_fx_id_t */
#define LED_RING_PREF_STOPS   "led.ring.stops"    /* RRGGBB,RRGGBB[,RRGGBB[,RRGGBB]] */

#define LED_RING_LEVEL_DEFAULT 64
#define LED_RING_LEVEL_MIN     8

typedef enum {
    LED_RING_PAL_THEME = 0,
    LED_RING_PAL_RAINBOW,
    LED_RING_PAL_PARTY,
    LED_RING_PAL_OCEAN,
    LED_RING_PAL_FOREST,
    LED_RING_PAL_CLOUD,
    LED_RING_PAL_LAVA,
    LED_RING_PAL_HEAT,
    LED_RING_PAL_CUSTOM,
    LED_RING_PAL_COUNT,
} led_ring_pal_t;

typedef struct {
    uint8_t  enabled;
    uint8_t  mode;                  /* LEDSTRIP_TRIG_COMET .. LEDSTRIP_TRIG_AMBIENT */
    uint8_t  palette;               /* led_ring_pal_t */
    uint8_t  level;
    uint8_t  fx;                    /* led_fx_id_t, ambient only */
    uint8_t  nstops;                /* custom palette: 2..4, else 0 */
    uint32_t stops[4];              /* 0xRRGGBB */
} led_ring_cfg_t;

/* "0" is off; NULL, "" and any other value are on. */
static inline int led_ring_enabled(const char *pref_value)
{
    return !(pref_value && pref_value[0] == '0' && pref_value[1] == '\0');
}

/* Pref string (a decimal number) to value; NULL, "", text and a number out of range give the
 * default (comet, theme, LED_RING_LEVEL_DEFAULT, breathe). */
uint8_t led_ring_mode_parse(const char *s);
uint8_t led_ring_palette_parse(const char *s);
uint8_t led_ring_level_parse(const char *s);
uint8_t led_ring_fx_parse(const char *s);
/* "RRGGBB,..." into stops: how many (0 when the text is not 2..4 colours). */
uint8_t led_ring_stops_parse(const char *s, uint32_t stops[4]);

/* Names the panel shows and the prefs store. */
const char *led_ring_mode_name(uint8_t mode);
const char *led_ring_palette_name(uint8_t palette);
const char *led_ring_fx_name(uint8_t fx);
/* The ambient effects the ring offers, in panel order. */
size_t     led_ring_fx_count(void);
uint8_t    led_ring_fx_at(size_t index);

/* Fills cfg from the six pref values (NULL = absent). */
void led_ring_cfg_parse(led_ring_cfg_t *cfg, const char *on, const char *mode,
                        const char *palette, const char *level, const char *fx,
                        const char *stops);

/* Reads the six prefs (sdk/led/ring_prefs.c, which needs libdune and FS_READ). */
void led_ring_cfg_load(led_ring_cfg_t *cfg);

/* ----- the trigger and its palette ----------------------------------------------
 * The helper never computes a colour: it names a palette and the kernel supplies it (a row of
 * the theme table dbt builds into it, a built-in, or the OKLab gradient of custom sRGB stops
 * through lib/ledfx), so no app links the colour engine to set the ring. */

/* The trigger struct for cfg; `theme_index` is the system theme's row in /share/themes.bin. */
void led_ring_trigger(const led_ring_cfg_t *cfg, int theme_index, duneos_ledstrip_trigger_t *out);

/* Opens `dev` read-only, sends the trigger, closes. 0, or -errno: -ENOTSUP when the strip is
 * no ring and the ring is to be on, with nothing else sent. The launcher calls it once at
 * start, Settings on every change. */
int led_ring_apply(const char *dev, const led_ring_cfg_t *cfg, int theme_index);

/* The system theme's row in /share/themes.bin (sdk/led/ring_theme.c, which needs libui's
 * ui_themes.c): 0, the default theme, when the file or the name is missing. */
int led_ring_theme_index(void);

/* The six pref keys, '\0'-separated, in the order of led_ring_cfg_parse's arguments. */
extern const char led_ring_pref_keys[];
