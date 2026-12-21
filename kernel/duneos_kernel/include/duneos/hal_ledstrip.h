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

/* Where a send's time went, in microseconds saturating at 65535: handing the symbols to the
 * transmitter, then waiting for the last pulse and the latch. */
typedef struct {
    uint16_t queue_us;
    uint16_t wait_us;
} duneos_hal_ledstrip_times_t;

/* Sends `len` wire-order bytes followed by the latch and waits at most timeout_ms
 * for the last pulse. 0, -ETIMEDOUT when the transmitter stalls, or -errno. `times`
 * may be NULL. */
int duneos_hal_ledstrip_send(unsigned id, const uint8_t *wire, size_t len, uint32_t timeout_ms,
                             duneos_hal_ledstrip_times_t *times);

/* Gives the channel back; the pin is left low. Safe on an id that holds none. */
int duneos_hal_ledstrip_release(unsigned id);
