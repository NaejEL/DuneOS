#pragma once

/*
 * The clock and reset gates of the peripherals: registers whose bits belong to every driver at once, so
 * one lock for the image and one count for each block that several drivers share (ll_gates.c). DuneOS's
 * HAL files write a gate inside LL_PERIPH_ATOMIC(); ESP-IDF's code reaches the same lock and the same
 * counts by its own names, which the link sends to the same file.
 */

#include <stdbool.h>

void ll_gates_enter(void);
void ll_gates_exit(void);

/* The two names are what the gate functions of ESP-IDF's LL headers ask to find in scope: the proof that
 * they are called under the lock. Never leave the block by return or break. */
#define LL_PERIPH_ATOMIC()                                                     \
    for (int ll_once_ = 1, __DECLARE_RCC_ATOMIC_ENV __attribute__((unused));   \
         ll_once_ ? (ll_gates_enter(), 1) : 0; ll_gates_exit(), ll_once_ = 0)

/* The WiFi's gate, for the adapter of its blob: a count of users with the PHY, and the reset of its MAC. On
 * the chips that have the radio. */
void ll_wifi_clock_on(void);
void ll_wifi_clock_off(void);
void ll_wifi_reset(void);

/* The clock of the RTC pads' own registers, one for all of them: on while a pad has a user. A pad with none
 * belongs to the GPIO block, and its RTC registers are not to be touched. The plain ESP32 has no such clock
 * and answers that every pad is in use. */
bool ll_lp_io_in_use(int gpio);
void ll_lp_io_clock(int gpio, bool on);
void ll_lp_io_clock_force_off(int gpio);
