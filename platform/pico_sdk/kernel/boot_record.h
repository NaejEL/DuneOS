#pragma once
/* Kept over a reset, lost with the power: how the last run ended and how many starts in a row failed. */
#include <stdbool.h>
#include <stdint.h>

typedef enum { BOOT_AFTER_POWER, BOOT_AFTER_REBOOT, BOOT_AFTER_FAULT, BOOT_AFTER_HANG } boot_cause_t;

/* First thing of a start. Goes to the ROM's USB drive instead of returning when this start follows
 * BOOT_FAILURES_MAX failed ones in a row: a fault, a panic or a watchdog bite before BOOT_STEADY_MS. */
#define BOOT_FAILURES_MAX 4u
#define BOOT_STEADY_MS    30000u
void boot_record_begin(void);

boot_cause_t boot_record_cause(void);

/* The run lasted: the failures before it no longer count. */
void boot_record_steady(void);

/* The reset that follows is wanted, not a failure. */
void boot_record_expect_reset(void);

/* The rule alone: failed starts in a row after a start of this cause. */
uint32_t boot_record_next(boot_cause_t cause, uint32_t failures);
