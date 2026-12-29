#pragma once

/*
 * The turns of the two slots of an SDMMC controller. One caller per slot at a time (the caller's lock), so at
 * most one waits, and who gives the turn back hands it over: a slot waits for one transfer of the other,
 * whatever the priorities of the tasks. tests/host/test_sdmmc_turn.c.
 */

#include "duneos/osal.h"

#include <errno.h>
#include <stdbool.h>
#include <stdint.h>

typedef struct {
    osal_spinlock_t *lock;
    osal_sem_t       go[2];
    int8_t           owner;             /* -1: nobody */
    bool             waits[2];
} ll_sdmmc_turn_t;

static inline int ll_sdmmc_turn_init(ll_sdmmc_turn_t *t, osal_spinlock_t *lock)
{
    t->lock = lock;
    t->owner = -1;
    for (unsigned i = 0; i < 2; i++)
        if (!t->go[i] && !(t->go[i] = osal_sem_create_binary())) return -ENOMEM;
    return 0;
}

static inline int ll_sdmmc_turn_take(ll_sdmmc_turn_t *t, unsigned slot, uint32_t ms)
{
    osal_critical_enter(t->lock);
    bool mine = t->owner < 0;
    if (mine) t->owner = (int8_t)slot;
    else      t->waits[slot] = true;
    osal_critical_exit(t->lock);
    if (mine || osal_sem_take(t->go[slot], ms) == 0) return 0;

    osal_critical_enter(t->lock);
    mine = t->owner == (int8_t)slot;    /* handed over just now */
    t->waits[slot] = false;
    osal_critical_exit(t->lock);
    if (!mine) return -ETIMEDOUT;
    (void)osal_sem_take(t->go[slot], ms);
    return 0;
}

static inline void ll_sdmmc_turn_give(ll_sdmmc_turn_t *t, unsigned slot)
{
    unsigned other = slot ^ 1u;
    osal_critical_enter(t->lock);
    bool hand = t->waits[other];
    t->waits[other] = false;
    t->owner = hand ? (int8_t)other : -1;
    osal_critical_exit(t->lock);
    if (hand) (void)osal_sem_give(t->go[other]);
}
