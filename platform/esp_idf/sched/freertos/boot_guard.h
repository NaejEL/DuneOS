/*
 * boot_guard.h — the way back from a kernel that does not start: failed starts in a row are counted in memory a reset
 * keeps, and the third sends the chip to the ROM's download mode, where USB answers whatever the image does.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#define BOOT_GUARD_MAX       3u
#define BOOT_GUARD_STEADY_MS 60000u

typedef struct {
    uint32_t magic;
    uint32_t failures;       /* failed starts in a row */
    uint32_t steady;         /* this run lasted, and was reachable */
    uint32_t check;
} boot_guard_record_t;

/* The rule, at the beginning of a start. `fault`: a panic or a watchdog made the reset. True: go to download mode. */
bool boot_guard_begin(boot_guard_record_t *r, bool fault);
/* After BOOT_GUARD_STEADY_MS of running: the start was good, whether or not a PC ever configured the USB device. */
void boot_guard_settle(boot_guard_record_t *r);
/* The attempts before this one that did not come as far as boot_guard_start(), kept in `word`. A power-up or the RESET
 * button (`power_on`) forgets them: a user who switches the board on and off is no failed start. */
uint32_t boot_guard_first_attempts(uint32_t *word, bool power_on);

/* The ESP32-S3's side (boot_guard_s3.c): the rule, once the reset cause is known, and the clock of its other half, with
 * the scheduler. */
void boot_guard_start(void);
/* The same for the lines before that: called first of all, it needs nothing but .bss. */
void boot_guard_first_lines(void);
void boot_guard_watch(void);
