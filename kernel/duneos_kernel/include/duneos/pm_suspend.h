#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "duneos/hal_sleep.h"
#include "duneos/platform.h"
#include "duneos/pm_ioctl.h"

/*
 * The decisions around deep sleep (ADR 067), pure so the host suite runs the
 * shipped code.
 */

/* The wake pin must read inactive this long before suspend starts, and the call
 * gives up (-EBUSY) when it is still active this long after the request. */
#define PM_WAKE_PIN_QUIET_MS      50u
#define PM_WAKE_PIN_GIVE_UP_MS    5000u

/* 0 to proceed. -EINVAL for an unknown flag or a timer above the ceiling;
 * -ENOTSUP when the board has no wake pin; -EBUSY when a CPU lock is held and
 * PM_SUSPEND_FORCE is absent, in that precedence. */
int pm_suspend_decide(bool have_wake_pin, uint32_t cpu_holders, uint32_t flags,
                      uint32_t timer_s);

/* True for the one reset reason after which the recovery pin is not read: a
 * side key still held from the wake must not boot safe mode. Safe mode stays
 * reachable by holding the key through a reset or a power-on. */
bool pm_recovery_check_skipped(duneos_reset_cause_t cause);

/* PM_WAKE_* for the boot's reset cause and the wake source the HAL reported. */
uint32_t pm_boot_wake(duneos_reset_cause_t cause, duneos_sleep_wake_t wake);
