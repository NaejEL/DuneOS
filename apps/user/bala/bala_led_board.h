#pragma once

/* What an app on the device needs to light the bars: the geometry the board declares, the
 * system theme's colours and the battery state. Not part of the host-tested units. */

#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "duneos/ambient.h"
#include "duneos/battery_ioctl.h"
#include "duneos/board.h"
#include "duneos/ui_themes.h"

#include "bala_led.h"
#include "bala_led_dev.h"

enum { BALA_LED_FALLBACK_ACCENT = 0x3b82f6, BALA_LED_FALLBACK_FG = 0xe5e7eb, BALA_LED_BATTERY_MS = 2000 };

static inline uint32_t bala_led_mono_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint32_t)((uint64_t)ts.tv_sec * 1000u + (uint64_t)ts.tv_nsec / 1000000u);
}

static inline bala_led_geom_t bala_led_board_geom(void)
{
    bala_led_geom_t g;
    memset(&g, 0, sizeof(g));
#if defined(DUNEOS_LEDSTRIP_DEV) && defined(DUNEOS_LEDSTRIP_SEG_LEFT_START) && defined(DUNEOS_LEDSTRIP_SEG_RIGHT_START)
    g.n = BALA_LED_BARS;
    g.bar[0] = (led_segment_t){ DUNEOS_LEDSTRIP_SEG_LEFT_START, DUNEOS_LEDSTRIP_SEG_LEFT_LEN,
                                DUNEOS_LEDSTRIP_SEG_LEFT_REVERSE };
    g.bar[1] = (led_segment_t){ DUNEOS_LEDSTRIP_SEG_RIGHT_START, DUNEOS_LEDSTRIP_SEG_RIGHT_LEN,
                                DUNEOS_LEDSTRIP_SEG_RIGHT_REVERSE };
#endif
    return g;
}

static inline void bala_led_board_theme(led_rgb16_t *accent, led_rgb16_t *fg, led_rgb16_t *back)
{
    ui_theme_def_t def;
    if (ui_theme_def_find(ui_icon_theme(), &def) == 0) {
        *accent = bala_led_color(def.accent);
        *fg = bala_led_color(def.fg);
        *back = bala_led_backward(*accent);
        return;
    }
    *accent = bala_led_color(BALA_LED_FALLBACK_ACCENT);
    *fg = bala_led_color(BALA_LED_FALLBACK_FG);
    *back = bala_led_backward(*accent);
}

typedef struct { uint32_t read_ms; bool read, valid; battery_info_t info; } bala_led_batt_t;

/* /tmp/battery is read at most every BALA_LED_BATTERY_MS: the IP5306 reports in 25 % steps. */
static inline void bala_led_board_battery(bala_led_batt_t *b, bala_led_in_t *in)
{
    uint32_t now = bala_led_mono_ms();
    if (!b->read || now - b->read_ms >= BALA_LED_BATTERY_MS) {
        b->read = true;
        b->read_ms = now;
        b->valid = false;
        int fd = open(AMBIENT_BATTERY_PATH, O_RDONLY);
        if (fd >= 0) {
            b->valid = read(fd, &b->info, sizeof(b->info)) == (int)sizeof(b->info);
            close(fd);
        }
    }
    in->battery_valid = b->valid;
    in->battery_percent = b->info.percent;
    in->battery_discharging = b->info.status == BATTERY_DISCHARGING;
}

/* NULL on a board with no bars or when the pool is full: the app then runs unlit. */
static inline bala_led_dev_t *bala_led_board_new(bool enabled, int brightness_pct)
{
#ifdef DUNEOS_LEDSTRIP_DEV
    bala_led_dev_t *d = malloc(sizeof(*d));
    if (!d) return NULL;
    bala_led_geom_t g = bala_led_board_geom();
    bala_led_dev_init(d, &g, enabled, brightness_pct, bala_led_open_node, DUNEOS_LEDSTRIP_DEV);
    return d;
#else
    (void)enabled;
    (void)brightness_pct;
    return NULL;
#endif
}

static inline void bala_led_board_free(bala_led_dev_t *d)
{
    if (!d) return;
    bala_led_dev_close(d);
    free(d);
}
