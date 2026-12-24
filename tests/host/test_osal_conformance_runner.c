/*
 * test_osal_conformance_runner.c — the verdict of the conformance runner itself
 * (osal_conformance_runner.c), with tests of its own and no backend: a skipped
 * `scheduler` test passes a run that leaves the scheduler tests out and fails a run that
 * includes them, and a skipped `portable` test fails every run.
 */
#include <stdio.h>

#include "osal_conformance.h"

OSAL_TEST(C0, scheduler, skips_itself)
{
    OSAL_SKIP("a backend that cannot run it");
}

OSAL_TEST(C0, portable, passes)
{
    OSAL_CHECK(1 == 1);
}

static void skipping_portable(void)
{
    OSAL_SKIP("a portable test must never skip");
}

static int expect(const char *what, int got, int want_nonzero)
{
    int ok = want_nonzero ? got != 0 : got == 0;
    printf("%s: %s\n", ok ? "ok" : "WRONG", what);
    return ok ? 0 : 1;
}

int main(void)
{
    int bad = 0;

    bad |= expect("scheduler tests left out: a skip is not counted",
                  osal_conf_run("runner/left-out", true), 0);
    bad |= expect("scheduler tests included: a skip fails the run",
                  osal_conf_run("runner/included", false), 1);

    osal_conf_register("C0", "portable_skips", OSAL_CONF_portable, skipping_portable);
    bad |= expect("a skipped portable test fails a run with the scheduler left out",
                  osal_conf_run("runner/portable-left-out", true), 1);
    return bad;
}
