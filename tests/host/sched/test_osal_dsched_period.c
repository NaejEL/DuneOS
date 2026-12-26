/* The OSAL's auto-reload timer over the scheduler: a period longer than the scheduler's 32-bit reload
 * (71 minutes) still repeats, at every period. Virtual time, so four hours cost nothing. */
#include "sched_s2.h"

#include "duneos/osal.h"

#define PERIOD_MS (80u * 60u * 1000u)

static uint64_t fired_at[8];
static unsigned fired_n;

static void cb(void *a)
{
    (void)a;
    if (fired_n < 8) {
        fired_at[fired_n] = sim_now();
    }
    fired_n++;
}

static osal_timer_t tm;

static void starter(void *a)
{
    (void)a;
    tm = osal_timer_create("long", PERIOD_MS, true, cb, NULL);
    CHECK(tm != NULL);
    CHECK_INT(osal_timer_start(tm), 0);
}

static void test_an_auto_reload_period_above_the_native_limit_repeats(void)
{
    fired_n = 0;
    sim_cfg_t k;
    memset(&k, 0, sizeof k);
    k.seed = 1;
    k.hooks = osal_dsched_hooks();
    sim_reset(&k);
    CHECK_INT(osal_dsched_start(), 0);
    s2_spawn("s", starter, NULL, 10, 0);
    sim_run_until(250ull * 60u * 1000000ull);
    CHECK_INT(fired_n, 3);
    for (unsigned i = 0; i < fired_n && i < 3; i++) {
        CHECK_INT(fired_at[i], (uint64_t)PERIOD_MS * 1000u * (i + 1u));
    }
}

int main(void)
{
    test_an_auto_reload_period_above_the_native_limit_repeats();
    return t_report("test_osal_dsched_period");
}
