/* AC5 (SPEC-SCHED-01): the same seed gives the same trace, byte for byte, and a printed schedule replays it. */
#include <stdlib.h>

#include "sched_test.h"

static void worker(void *a)
{
    uint32_t x = (uint32_t)(uintptr_t)a * 2246822519u + 7u;
    for (int i = 0; i < 12; i++) {
        x = x * 1664525u + 1013904223u;
        switch ((x >> 20) & 3u) {
        case 0:
            sim_work(50u + (x >> 8) % 400u);
            break;
        case 1:
            dsched_sleep_us(20u + (x >> 8) % 600u);
            break;
        case 2:
            dsched_yield();
            break;
        default:
            sim_logf("w%u.%d", (unsigned)(uintptr_t)a, i);
            break;
        }
    }
}

typedef struct { char *trace; char *sched; } run_t;

static run_t run_once(uint32_t seed, const char *replay)
{
    sim_cfg_t c;
    memset(&c, 0, sizeof c);
    c.seed = seed;
    c.replay = replay;
    sim_reset(&c);
    for (uintptr_t i = 1; i <= 9; i++) {
        sim_spawn("w", worker, (void *)i, (uint8_t)(5 + (i * 7) % 11), i % 3 == 0 ? DSCHED_RR : DSCHED_FIFO,
                  i % 4 == 0 ? DSCHED_CORE_ANY : (int)(i % NC));
    }
    sim_finish(60000);
    run_t r = { strdup(sim_trace()), strdup(sim_schedule()) };
    return r;
}

static void test_the_same_seed_gives_the_same_trace_and_a_schedule_replays_it(void)
{
    char *first_sched[4] = { NULL };
    for (uint32_t seed = 1; seed <= 4; seed++) {
        run_t a = run_once(seed, NULL);
        run_t b = run_once(seed, NULL);
        CHECK(strlen(a.trace) > 1000);
        CHECK_INT(strcmp(a.trace, b.trace), 0);
        CHECK_INT(strcmp(a.sched, b.sched), 0);
        run_t r = run_once(0xDEADu, a.sched);
        CHECK_INT(strcmp(a.trace, r.trace), 0);
        CHECK_INT(strcmp(a.sched, r.sched), 0);
        first_sched[seed - 1] = strdup(a.sched);
        free(a.trace); free(a.sched); free(b.trace); free(b.sched); free(r.trace); free(r.sched);
    }
#if NC > 1
    int differ = 0;
    for (int i = 1; i < 4; i++) {
        differ += strcmp(first_sched[0], first_sched[i]) != 0;
    }
    CHECK(differ > 0);
    CHECK(strchr(first_sched[0], ',') != NULL);
#endif
    for (int i = 0; i < 4; i++) {
        free(first_sched[i]);
    }
}

int main(void)
{
    test_the_same_seed_gives_the_same_trace_and_a_schedule_replays_it();
    return t_report("test_dsched_trace");
}
