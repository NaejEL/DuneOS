/*
 * test_dsched_explore — runs the scenarios of scenarios.c through the explorer.
 *
 *   test_dsched_explore                  make test: four short scenarios, 1 s each at most (a smoke test of the explorer)
 *   test_dsched_explore fast             sched-explore-fast (CI, before a change of lib/sched): every schedule with at most 2 forced preemptions on 2 cores (`complete at bound 2`,
 *                                        `cut` fails; a scenario that finished in under 3 CPU s is then searched at bound 3 for 10 s, a cut there is only printed); time-capped on 3 cores and in the guard build
 *   test_dsched_explore full             sched-explore: on 2 cores the scenarios AC17 names are enumerated completely up to 2 forced
 *                                        preemptions, then up to 3 if that ends in 30 minutes; 3 cores: up to 2 preemptions.
 *                                        EX_UNBOUNDED=1 runs the unbounded search instead, with its budget (EX_MUST_SECONDS)
 *   test_dsched_explore random N         N random schedules per scenario
 *   test_dsched_explore mutant           what sched-mutants runs: the same as fast, quieter
 *   test_dsched_explore replay K STRING  one run of scenario K
 *   test_dsched_explore list
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "explore.h"

#define NC DSCHED_SIM_CORES

static double g_secs;

static double now_s(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_PROCESS_CPUTIME_ID, &ts);
    return (double)ts.tv_sec + (double)ts.tv_nsec / 1e9;
}

static int report(const ex_scenario_t *sc, const char *mode, const ex_result_t *r, bool quiet)
{
    char done_text[48];
    const char *p = strchr(mode, '<');
    snprintf(done_text, sizeof done_text, "complete at bound %c%s", p != NULL ? p[2] : '?', r->fair ? ", fair" : "");
    if (r->failed) {
        printf("FAIL %-44s %uc %s: %s\n  replay: %.600s\n  trace tail:\n%s", sc->name, NC, mode, r->message, r->replay, r->trace_tail);
        return 1;
    }
    if (!quiet) {
        printf("ok   %-44s %uc %-8s %8llu schedules (%llu cut by sleep sets, %llu steps/run) %s %.1fs\n", sc->name, NC, mode,
               (unsigned long long)r->runs, (unsigned long long)r->pruned,
               (unsigned long long)(r->steps / (r->runs + r->pruned + 1u)), r->exhaustive ? "exhaustive" : (r->complete ? done_text : "cut"), g_secs);
    }
    return 0;
}

/* What `make test` runs with no argument: four short scenarios, a couple of seconds each at most, so that the
 * explorer is built and works on every run. The bounded pass is `fast`, in CI and before a change of lib/sched. */
static bool in_smoke(unsigned n)
{
    return n == 1u || n == 3u || n == 6u || n == 28u;
}

int main(int argc, char **argv)
{
    setvbuf(stdout, NULL, _IOLBF, 0);
#ifdef EX_GUARD
    ex_guard_install();
#else
    ex_crash_install();
#endif
    const char *mode = argc > 1 ? argv[1] : "smoke";
    int rc = 0;
    if (strcmp(mode, "list") == 0) {
        for (unsigned i = 0; i < ex_scenario_count; i++) {
            printf("%u %s\n", i + 1, ex_scenarios[i].name);
        }
        return 0;
    }
    if (strcmp(mode, "replay") == 0 && argc > 3) {
        const ex_scenario_t *sc = &ex_scenarios[atoi(argv[2]) - 1];
        ex_result_t *r = calloc(1, sizeof *r);
        bool f = ex_replay(sc, argv[3], r);
        report(sc, "replay", r, false);
        if (getenv("EX_TRACE") != NULL) {
            fputs(sim_trace(), stdout);
        }
        free(r);
        return f ? 1 : 0;
    }
    ex_result_t *r = calloc(1, sizeof *r);
    for (unsigned i = 0; i < ex_scenario_count; i++) {
        const ex_scenario_t *sc = &ex_scenarios[i];
        if (getenv("EX_SKIP") != NULL && atoi(getenv("EX_SKIP")) == (int)i + 1) {
            continue;
        }
        if (sc->full_only && strcmp(mode, "full") != 0 && strcmp(mode, "random") != 0) {
            continue;
        }
        if (strcmp(mode, "smoke") == 0 && !in_smoke(i + 1u)) {
            continue;
        }
        if (NC < sc->min_cores || (getenv("EX_ONLY") != NULL && atoi(getenv("EX_ONLY")) != (int)i + 1)) {
            continue;
        }
        if (strcmp(mode, "random") == 0) {
            ex_random(sc, argc > 2 ? strtoull(argv[2], NULL, 10) : 1000u, 1u, r);
            rc |= report(sc, "random", r, false);
        } else {
            /* Sleep sets drop orders that differ only in commuting steps; with a preemption bound the dropped order may be
             * the one inside the bound, so a bounded search runs without them (explore.h). */
            ex_opts_t o = { .max_preempt = 2, .sleep_sets = false, .max_runs = 20000, .max_seconds = strcmp(mode, "smoke") == 0 ? 1 : 3 };
            if (strcmp(mode, "full") == 0) {
                bool must = NC == 2 && sc->exhaustive_2core;
                const char *ms = getenv("EX_MUST_SECONDS");
                if (must && getenv("EX_UNBOUNDED") != NULL) {
                    ex_opts_t u = { .max_preempt = -1, .sleep_sets = true, .max_runs = 0, .max_seconds = ms != NULL ? (double)strtoul(ms, NULL, 10) : 1500 };
                    ex_dfs(sc, &u, r);
                    rc |= report(sc, "dfs", r, false);
                    if (!r->failed && !r->exhaustive) {
                        printf("bounded: %s did not finish its unbounded search in its budget\n", sc->name);
                    }
                    continue;
                }
                o.max_preempt = 2;
                o.sleep_sets = false;
                o.max_runs = must ? 0 : 200000;
                o.max_seconds = must ? 1500 : 120;
                ex_dfs(sc, &o, r);
                rc |= report(sc, "dfs<=2p", r, false);
                if (must && !r->failed && !r->complete) {
                    printf("FAIL %s: not every schedule up to 2 preemptions ran in its budget\n", sc->name);
                    rc = 1;
                }
                if (must && !r->failed) {
                    o.max_preempt = 3;
                    o.max_seconds = 1800;
                    ex_dfs(sc, &o, r);
                    rc |= report(sc, "dfs<=3p", r, false);
                }
                continue;
            }
            /* fast: the search of every scenario on 2 cores must finish at bound 2, in the time that scenario needs
             * (one with kernel cost takes longer); a `cut` fails. On 3 cores and in the guard build the run is time-capped and
             * a cut is only printed. The mutation run stays capped: a core broken enough to blow the search up is caught anyway. */
            bool strict = strcmp(mode, "fast") == 0 && NC == 2;
#ifdef EX_GUARD
            strict = false;
#endif
            if (strict) {
                o.max_runs = 0;
                o.max_seconds = sc->kcost_us != 0u || sc->long_run ? 240 : 90;
            }
            double t0 = now_s();
            ex_dfs(sc, &o, r);
            g_secs = now_s() - t0;
            rc |= report(sc, "dfs<=2p", r, strcmp(mode, "mutant") == 0);
            if (strict && !r->failed && !r->complete) {
                printf("FAIL %s: cut before every schedule up to 2 preemptions ran\n", sc->name);
                rc = 1;
            }
            if (strict && !r->failed && r->complete && g_secs < 3.0) {
                /* A scenario that bound 2 finished in seconds is searched one preemption deeper, in at most 10 CPU seconds; a cut is only printed. */
                ex_opts_t o3 = o;
                o3.max_preempt = 3;
                o3.max_seconds = 10;
                t0 = now_s();
                ex_dfs(sc, &o3, r);
                g_secs = now_s() - t0;
                rc |= report(sc, "dfs<=3p", r, false);
            }
            if (rc != 0 && strcmp(mode, "mutant") == 0) {
                break;
            }
        }
    }
#ifdef EX_GUARD
    printf("guard: %lu unlocked reads let through (listed in dsched_internal.h)\n", ex_guard_exempt_hits());
#endif
    free(r);
    return rc;
}
