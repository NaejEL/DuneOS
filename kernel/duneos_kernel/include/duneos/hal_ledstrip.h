#pragma once

/*
 * Addressable-strip transmitter HAL: one channel per strip id, claimed for the
 * lifetime of an open descriptor. The bit timing comes from lib/ledstrip; the
 * arch decides how the pulses reach the pin.
 */

#include <stddef.h>
#include <stdint.h>

#define DUNEOS_HAL_LEDSTRIP_MAX 4

/* Claims a transmit channel for strip `id` on `pin`; chip is a ledstrip_chip_t
 * value. 0, or -EBUSY / -ENOMEM when the hardware has no channel left, -EINVAL. */
int duneos_hal_ledstrip_claim(unsigned id, int pin, unsigned chip);

/* Sends `len` wire-order bytes followed by the latch and waits at most timeout_ms
 * for the last pulse. 0, -ETIMEDOUT when the transmitter stalls, or -errno. */
int duneos_hal_ledstrip_send(unsigned id, const uint8_t *wire, size_t len, uint32_t timeout_ms);

/* Gives the channel back; the pin is left low. Safe on an id that holds none. */
int duneos_hal_ledstrip_release(unsigned id);
