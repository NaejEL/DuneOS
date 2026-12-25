/*
 * dsched_class.c — classes, budgets, weights, placement, accounting (S3 owns this file).
 *
 * S1 stub: what the core needs to run fixed priorities. FIFO and RR by level, no budget, no
 * weights, no stealing, no accounting. S3 replaces the whole file; the contract of each function is in
 * dsched_internal.h.
 */
#include "dsched_internal.h"

int dsched_class_task_init(dsched_task_t *t, const dsched_task_cfg_t *cfg)
{
    if (cfg->policy > DSCHED_ORDINARY || (cfg->policy == DSCHED_ORDINARY) != (cfg->level == DSCHED_LEVEL_ORDINARY)) {
        return -DSCHED_EINVAL;
    }
    bool any = !DSCHED_CORE_VALID(cfg->core);
    unsigned home = 0;
#if DSCHED_NUM_CORES > 1
    home = any ? (cfg->role == DSCHED_ROLE_IO ? DSCHED_ROLE_CORE_IO : DSCHED_ROLE_CORE_APP) : (unsigned)cfg->core;
#endif
    uint8_t all = (uint8_t)((1u << DSCHED_NUM_CORES) - 1u);
    uint8_t allowed = cfg->allowed ? (uint8_t)(cfg->allowed & all) : (any ? all : (uint8_t)(1u << home));
    if (allowed == 0 || !(allowed & (1u << home))) {
        return -DSCHED_EINVAL;
    }
    t->base = cfg->level;
    t->level = cfg->level;
    t->policy = cfg->policy;
    t->home = (uint8_t)home;
    t->allowed = allowed;
    t->flags = (uint8_t)(t->flags | ((any && DSCHED_NUM_CORES > 1) ? DSCHED_TF_ANY : 0u));
    return 0;
}

bool dsched_class_before(const dsched_task_t *a, const dsched_task_t *b)
{
    (void)a;
    (void)b;
    return false;
}

void dsched_class_switch_out_locked(unsigned c, dsched_task_t *t, uint64_t now)
{
    (void)c;
    (void)t;
    (void)now;
}

void dsched_class_switch_in_locked(unsigned c, dsched_task_t *t, uint64_t now)
{
    (void)c;
    (void)t;
    (void)now;
}

void dsched_class_wake_locked(dsched_task_t *t, uint64_t now)
{
    (void)t;
    (void)now;
}

uint64_t dsched_class_next_event_locked(unsigned c, uint64_t now)
{
    (void)c;
    (void)now;
    return UINT64_MAX;
}

dsched_task_t *dsched_class_tick_locked(unsigned c, uint64_t now)
{
    (void)c;
    (void)now;
    return NULL;
}

void dsched_place_notify_locked(dsched_task_t *t)
{
    dsched_notify_locked(t->home);
}

#if DSCHED_NUM_CORES > 1
dsched_task_t *dsched_place_steal_locked(unsigned c)
{
    (void)c;
    return NULL;
}

bool dsched_place_stealable_locked(unsigned c)
{
    (void)c;
    return false;
}
#endif

uint64_t dsched_task_consumed_us(const dsched_task_t *t)  { return t->consumed_us; }
uint64_t dsched_core_idle_us(unsigned core)                { return dsched_g.core[core].idle_us; }
uint32_t dsched_task_overruns(const dsched_task_t *t)      { return t->cls.overruns; }
