#pragma once

#include <stdint.h>

#include "duneos/pm_ioctl.h"

/*
 * The kernel's side of the wake locks and of deep sleep (ADR 067). Not exported:
 * an app reaches this through /dev/power, a kernel path calls it directly.
 *
 * A kernel holder opens a handle with its name, takes a type, and closes the
 * handle when its resource goes away:
 *
 *     int h = duneos_pm_open("dsp");
 *     duneos_pm_acquire(h, PM_LOCK_CPU);
 *     ...
 *     duneos_pm_close(h);
 *
 * A failed open returns -errno and every other call then takes it as a no-op
 * (a negative handle), so a holder never fails because the ledger is full.
 */

/* Called once by the /dev/power driver. */
void duneos_pm_init(void);

int  duneos_pm_open(const char *name);
void duneos_pm_close(int h);
int  duneos_pm_acquire(int h, uint32_t mask);
int  duneos_pm_release(int h, uint32_t mask);

void duneos_pm_status(pm_status_t *out);

/* Runs the deep-sleep sequence. Does not return on success; 0 is never returned.
 * -errno as pm_suspend_decide(), plus -EBUSY while the wake pin stays pressed. */
int  duneos_pm_suspend(uint32_t flags, uint32_t timer_s);
