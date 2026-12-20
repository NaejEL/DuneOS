#pragma once

/*
 * The policy half of the LED ring around the encoder (LED-RING-01, ADR 081): the
 * kernel lights the ring for the knob, an app only says whether and in what
 * colour. Opens the node read-only, so it never takes the strip from an app that
 * writes to it, and never allocates.
 */

#include <stdint.h>

#include "duneos/ledstrip.h"

/* Pref that switches the ring: "0" is off; absent, empty or anything else is on. */
#define LED_RING_PREF_KEY "led.ring"
/* Peak of the comet, 0..255 of the colour: the full flash stays well under the
 * board's current budget. */
#define LED_RING_LEVEL 64

/* 0 for "0", 1 for any other value, NULL included. */
int led_ring_enabled(const char *pref_value);

/* An sRGB 0xRRGGBB colour as the linear-light PWM bytes the node takes. */
void led_ring_linear(uint32_t srgb, uint8_t out[3]);

/* The trigger struct for (enabled, accent). */
void led_ring_trigger(int enabled, uint32_t accent_srgb, duneos_ledstrip_trigger_t *out);

/* Sends it to an open descriptor of the strip. 0, or -errno; -ENOTSUP when the strip
 * is no ring and the ring is to be on. */
int led_ring_apply_fd(int fd, int enabled, uint32_t accent_srgb);

/* Opens `dev` read-only, applies, closes. */
int led_ring_apply(const char *dev, int enabled, uint32_t accent_srgb);
