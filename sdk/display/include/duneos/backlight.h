#pragma once

/*
 * DuneOS SDK — backlight brightness helper (SETTINGS-04, ADR 056).
 *
 * Wraps /sys/class/backlight/backlight0/ and the `brightness` pref. Reading needs
 * FS_READ (attribute and pref); setting the level needs FB and FS_WRITE, as does
 * saving the pref (the caller's duneos_pref_set). Add $SDK/display/backlight.c to
 * the app's sources.
 */

#include <stdbool.h>
#include <stdint.h>

#define BACKLIGHT_PREF_KEY   "brightness"
#define BACKLIGHT_PREF_MIN   10u
#define BACKLIGHT_PREF_MAX   100u
#define BACKLIGHT_PREF_STEP  10u

/* A saved value: decimal digits only, nothing around them, 10..100. */
bool backlight_pref_parse(const char *s, uint32_t *pct);

/* The fd of the `brightness` attribute, or -errno. Close it with close(). */
int  backlight_open(void);

/* 1 when the level changes the light (max_brightness above 1), 0 when it is on/off
 * only, -errno. */
int  backlight_dimmable(int fd);

int  backlight_get(int fd, uint32_t *pct);
int  backlight_set(int fd, uint32_t pct);

/* Read the `brightness` pref and apply a valid value. Returns 0 when applied,
 * -ENOENT when there is nothing valid to apply, or the open/ioctl error. */
int  backlight_apply_saved(void);
