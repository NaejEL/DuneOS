#pragma once

/*
 * The fixed knob sequence of LED-RING-01's checksums: the host test and `ledbench ring`
 * (on the board) run it over the same unit, so a compiler or a libm that renders
 * differently shows as two different numbers. Header only, with no state of its own.
 */

#include "duneos/ledring.h"

#define LEDRING_SUM_SIZE 8u

/* FNV-1a over every frame of the sequence for `mode` (a LEDRING_MODE_*, not NONE). */
static inline uint32_t ledring_sum_run(uint8_t mode)
{
    static const uint32_t k_at[] = { 1040, 1100, 1250, 1500, 1800 };
    const ledring_geom_t g = { LEDRING_SUM_SIZE, 0, 0 };
    ledring_params_t p;
    ledring_t r;
    uint8_t rgb[3 * LEDRING_SUM_SIZE];
    uint32_t h = 2166136261u;

    ledring_params_default(&p);
    led_palette16_builtin(&p.pal, LED_PALETTE_RAINBOW);
    p.mode = mode;
    p.fx = LED_FX_RAINBOW_CYCLE;
    p.level = 128;
    ledring_init(&r, &g);
    ledring_turn(&r, &g, 1, 1000);
    ledring_turn(&r, &g, 1, 1020);
    ledring_turn(&r, &g, 2, 1030);
    ledring_press(&r, 1040);
    for (unsigned i = 0; i < sizeof(k_at) / sizeof(k_at[0]); i++) {
        ledring_render(&r, &g, &p, k_at[i], NULL, rgb);
        for (unsigned b = 0; b < sizeof(rgb); b++) {
            h ^= rgb[b];
            h *= 16777619u;
        }
    }
    return h;
}
