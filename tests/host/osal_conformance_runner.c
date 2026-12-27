/*
 * osal_conformance_runner.c — the registry and the reporting of the OSAL
 * conformance suite (osal_conformance_suite.c), shared by every backend's runner:
 * it collects the registered tests, prints one line per test, names every skipped
 * one and fails on a failure, on a skipped `portable` test, and on any skip in a run
 * that includes the scheduler tests.
 */
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "osal_conformance.h"

void (*osal_conf_line_sink)(const char *line);
void (*osal_conf_start_sink)(const char *clause, const char *name);

static int s_last_run, s_last_failed, s_last_skipped;

/* One line out to the stream and, where a target main installed one, to its sink as well. */
static void emit(FILE *stream, const char *fmt, ...)
{
    char line[200];
    va_list ap;

    va_start(ap, fmt);
    vsnprintf(line, sizeof(line), fmt, ap);
    va_end(ap);
    fputs(line, stream);
    if (osal_conf_line_sink) {
        size_t n = strlen(line);
        while (n && (line[n - 1] == '\n')) {
            line[--n] = '\0';
        }
        osal_conf_line_sink(line);
    }
}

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
        emit(stderr, "  FAIL %s:%d  %s\n", file, line, expr);
    }
}

void osal_conf_check_int(long got, long want, const char *file, int line, const char *expr)
{
    if (got != want) {
        s_cur_failed++;
        emit(stderr, "  FAIL %s:%d  %s (got %ld)\n", file, line, expr, got);
    }
}

void osal_conf_skip(const char *why)
{
    s_cur_skipped = 1;
    emit(stdout, "  (%s)\n", why);
}

static const char *tag_name(osal_conf_tag_t t)
{
    return t == OSAL_CONF_portable ? "portable" : "scheduler";
}

/* 0 passed, 1 failed, 2 skipped, 3 left out of this run. */
static int run_test(const test_t *t, bool skip_scheduler)
{
    if (skip_scheduler && t->tag == OSAL_CONF_scheduler) {
        emit(stdout, "SKIP %s/%s (%s)\n", t->clause, t->name, tag_name(t->tag));
        return 3;
    }
    s_cur_failed = 0;
    s_cur_skipped = 0;
    if (osal_conf_start_sink) {
        osal_conf_start_sink(t->clause, t->name);
    }
    t->fn();
    if (s_cur_skipped) {
        emit(stdout, "SKIP %s/%s (%s)\n", t->clause, t->name, tag_name(t->tag));
        return 2;
    }
    emit(stdout, "%s %s/%s (%s)\n", s_cur_failed ? "FAIL" : "PASS", t->clause, t->name,
         tag_name(t->tag));
    fflush(stdout);
    return s_cur_failed ? 1 : 0;
}

int osal_conf_run_one(const char *clause, const char *name)
{
    for (int i = 0; i < s_count; i++) {
        if (strcmp(s_tests[i].clause, clause) == 0 && strcmp(s_tests[i].name, name) == 0) {
            return run_test(&s_tests[i], false);
        }
    }
    return -1;
}

void osal_conf_totals(int *run, int *failed, int *skipped)
{
    *run = s_last_run;
    *failed = s_last_failed;
    *skipped = s_last_skipped;
}

int osal_conf_run(const char *title, bool skip_scheduler)
{
    int run = 0, failed = 0, skipped = 0, bad_skips = 0;

    for (int i = 0; i < s_count; i++) {
        const test_t *t = &s_tests[i];
        int r = run_test(t, skip_scheduler);
        if (r == 3) {
            skipped++;
            continue;
        }
        run++;
        if (r == 1) {
            failed++;
        } else if (r == 2) {
            skipped++;
            if (t->tag == OSAL_CONF_portable || !skip_scheduler) {
                bad_skips++;
            }
        }
    }

    s_last_run = run;
    s_last_failed = failed;
    s_last_skipped = skipped;
    emit(stdout, "%s: %d tests, %d run, %d failed, %d skipped\n", title, s_count, run, failed,
         skipped);
    if (bad_skips) {
        emit(stderr, "%d test(s) skipped that this run must execute\n", bad_skips);
    }
    return (failed || bad_skips || s_count == 0) ? 1 : 0;
}
