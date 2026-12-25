#pragma once

/*
 * DuneOS Hardware Interface — deep sleep (kernel-internal)
 *
 * Pure-C API: no SDK types. The ESP-IDF implementation lives in
 * arch/xtensa_esp32s3/hal/hal_sleep.c. Wake from deep sleep is a reboot, so
 * nothing here returns after duneos_hal_sleep_enter().
 *
 * Returns: 0 on success, -errno on failure (ADR 001).
 */

#include <stdbool.h>
#include <stdint.h>

typedef enum {
    DUNEOS_SLEEP_WAKE_NONE = 0,   /* this boot did not follow a deep sleep */
    DUNEOS_SLEEP_WAKE_PIN,
    DUNEOS_SLEEP_WAKE_TIMER,
    DUNEOS_SLEEP_WAKE_OTHER,
} duneos_sleep_wake_t;

/* Clears the pin and timer wake sources armed before, then arms `gpio_num`, with the pull that
 * keeps it at its inactive level while the chip sleeps. -EINVAL when the pin has
 * no RTC function. The pad itself is not touched here: it goes to the RTC mux only inside
 * duneos_hal_sleep_enter(), so a sleep refused after arming leaves the key to its driver.
 * Arm the pin first, then the timer. */
int duneos_hal_sleep_arm_pin(int gpio_num, bool active_low);

int duneos_hal_sleep_arm_timer(uint32_t seconds);

/* Undoes duneos_hal_sleep_arm_pin and _arm_timer for a sleep that does not happen: the wake
 * sources, the RTC pull and the RTC power domains kept on. Safe to call when nothing is armed. */
void duneos_hal_sleep_disarm(void);

/* Powers the chip down. Never returns: the next thing that runs is a boot. The key's
 * interrupt is masked first, because its digital input stops following it. */
void duneos_hal_sleep_enter(void) __attribute__((noreturn));

/* Why this boot began, when it followed deep sleep; *pin is the GPIO that woke
 * the chip for DUNEOS_SLEEP_WAKE_PIN, else -1. */
duneos_sleep_wake_t duneos_hal_sleep_wake(int *pin);
