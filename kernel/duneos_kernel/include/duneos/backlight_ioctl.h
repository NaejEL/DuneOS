#pragma once

#include <stdint.h>

/*
 * DuneOS backlight API — /dev/backlight0 (SETTINGS-04, ADR 055)
 *
 * Present on every board whose display declares a bl_pin; gated by the FB
 * permission bit. The level is a percentage, 0 = off, 100 = full, and resets
 * to 100 at every boot. Command values are append-only.
 *
 * While the screen is off (PWR-01) a SET is remembered and applied on wake; it
 * does not wake the screen. On a board that cannot dim (`dimmable == 0`) any
 * non-zero level means on.
 */

#define BACKLIGHT_GET_INFO  0x01    /* → backlight_info_t *   */
#define BACKLIGHT_GET       0x02    /* → uint32_t * (percent) */
#define BACKLIGHT_SET       0x03    /* ← const uint32_t * (percent 0..100;
                                         above 100 fails -1/EINVAL) */

typedef struct {
    uint32_t dimmable;    /* 0 = on/off only, 1 = the level changes the light */
    uint32_t hw_steps;    /* distinct hardware levels: 16 pulse, LEDC steps pwm, 1 switch */
} backlight_info_t;

extern int ioctl(int fd, unsigned long request, ...);
