/*
 * osal_conformance_runner.c — the registry and the reporting of the OSAL
 * conformance suite (osal_conformance_suite.c), shared by every backend's runner:
 * it collects the registered tests, prints one line per test, names every skipped
 * one and fails on a failure, on a skipped `portable` test, and on any skip in a run
 * that includes the scheduler tests.
 */
#include <stdio.h>
#include <stdlib.h>

#include "osal_conformance.h"

#define MAX_TESTS 128

typedef struct {
    const char     *clause;
    const char     *name;
    osal_conf_tag_t tag;
    void          (*fn)(void);
} test_t;

static test_t s_tests[MAX_TESTS];
static int    s_count;
static int    s_cur_failed;
static int    s_cur_skipped;

void osal_conf_register(const char *clause, const char *name, osal_conf_tag_t tag, void (*fn)(void))
{
    if (s_count == MAX_TESTS) {
        fprintf(stderr, "too many conformance tests\n");
        exit(2);
    }
    s_tests[s_count++] = (test_t){ clause, name, tag, fn };
}

void osal_conf_check(bool ok, const char *file, int line, const char *expr)
{
    if (!ok) {
        s_cur_failed++;
        fprintf(stderr, "  FAIL %s:%d  %s\n", file, line, expr);
    }
}

void osal_conf_skip(const char *why)
{
    s_cur_skipped = 1;
    printf("  (%s)\n", why);
}

static const char *tag_name(osal_conf_tag_t t)
{
    return t == OSAL_CONF_portable ? "portable" : "scheduler";
}

int osal_conf_run(const char *title, bool skip_scheduler)
{
    int run = 0, failed = 0, skipped = 0, bad_skips = 0;

    for (int i = 0; i < s_count; i++) {
        const test_t *t = &s_tests[i];
        if (skip_scheduler && t->tag == OSAL_CONF_scheduler) {
            printf("SKIP %s/%s (%s)\n", t->clause, t->name, tag_name(t->tag));
            skipped++;
            continue;
        }
        s_cur_failed = 0;
        s_cur_skipped = 0;
        t->fn();
        run++;
        if (s_cur_skipped) {
            printf("SKIP %s/%s (%s)\n", t->clause, t->name, tag_name(t->tag));
            skipped++;
            if (t->tag == OSAL_CONF_portable || !skip_scheduler) {
                bad_skips++;
            }
        } else if (s_cur_failed) {
            printf("FAIL %s/%s (%s)\n", t->clause, t->name, tag_name(t->tag));
            failed++;
        } else {
            printf("PASS %s/%s (%s)\n", t->clause, t->name, tag_name(t->tag));
        }
        fflush(stdout);
    }

    printf("%s: %d tests, %d run, %d failed, %d skipped\n", title, s_count, run, failed, skipped);
    if (bad_skips) {
        fprintf(stderr, "%d test(s) skipped that this run must execute\n", bad_skips);
    }
    return (failed || bad_skips || s_count == 0) ? 1 : 0;
}
