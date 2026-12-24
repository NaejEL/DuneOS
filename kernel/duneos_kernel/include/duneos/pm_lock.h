#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "duneos/pm_ioctl.h"

/*
 * The wake-lock ledger (ADR 067): pure accounting, no ESP-IDF, no FreeRTOS, no
 * lock of its own. The caller serialises every call.
 *
 * A holder is a slot with a name and the mask of lock types it has taken. A type
 * counts once per holder however often the holder took it, so the count is the
 * number of holders, and closing a holder releases everything it held.
 */

#define PM_LOCK_ALL        (PM_LOCK_CPU | PM_LOCK_DISPLAY)
#define PM_LOCK_TYPES      2
#define PM_HOLDERS_MAX     12

/* The ledger is resident (one static in pm.c): byte-wide fields, the masks are
 * two bits and the counts never pass PM_HOLDERS_MAX. */
typedef struct {
    bool    used;
    uint8_t mask;
    char    name[PM_HOLDER_NAME_MAX];
} pm_lock_holder_t;

_Static_assert(PM_LOCK_ALL <= UINT8_MAX && PM_HOLDERS_MAX <= UINT8_MAX,
               "pm_lock_t keeps byte-wide masks and counts");

typedef struct {
    pm_lock_holder_t holder[PM_HOLDERS_MAX];
    uint8_t          count[PM_LOCK_TYPES];
} pm_lock_t;

void pm_lock_init(pm_lock_t *l);

/* A holder slot, or -EMFILE when the table is full. The name is truncated. */
int  pm_lock_open(pm_lock_t *l, const char *name);

/* Closing releases every type the holder still has. -EBADF for a bad handle. */
int  pm_lock_close(pm_lock_t *l, int h);

/* 0; -EINVAL for a zero mask or a bit outside PM_LOCK_ALL; -EBADF. */
int  pm_lock_acquire(pm_lock_t *l, int h, uint32_t mask);
int  pm_lock_release(pm_lock_t *l, int h, uint32_t mask);

/* Holders of one type (PM_LOCK_CPU or PM_LOCK_DISPLAY). */
uint32_t pm_lock_count(const pm_lock_t *l, uint32_t type);

/* Fills `out` with up to `cap` holders that hold at least one type; returns how
 * many hold one, before the cap. */
uint32_t pm_lock_report(const pm_lock_t *l, pm_holder_t *out, uint32_t cap);
