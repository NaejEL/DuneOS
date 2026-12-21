/* The conformance-suite harness: the output contract, and what a result does to the exit status. */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "psx.h"
#include "../tassert.h"

static int pass_case(void)  { return PSX_PASS; }
static int fail_case(void)  { return psx_fail_at(7, "x == 1"); }
static int unsup_case(void) { return psx_unsupported_at("ENOSYS"); }
static int unres_case(void) { return psx_unresolved_at(9, "setup"); }
static int never_case(void) { abort(); }

static const psx_case_t C_PASS  = { "c_pass",  "alpha,beta", pass_case,  NULL };
static const psx_case_t C_FAIL  = { "c_fail",  "gamma",      fail_case,  NULL };
static const psx_case_t C_UNSUP = { "c_unsup", "delta",      unsup_case, NULL };
static const psx_case_t C_UNRES = { "c_unres", "epsilon",    unres_case, NULL };
static const psx_case_t C_BOARD = { "c_board", "zeta",       never_case, "needs a board" };

static char s_out[2048];

static int capture(const psx_case_t *const *cases, int n, int argc, char **argv)
{
    fflush(stdout);
    FILE *tmp = tmpfile();
    int saved = dup(STDOUT_FILENO);
    dup2(fileno(tmp), STDOUT_FILENO);
    int rc = psx_run("app_t", cases, n, argc, argv);
    rewind(tmp);
    size_t got = fread(s_out, 1, sizeof(s_out) - 1, tmp);
    s_out[got] = '\0';
    dup2(saved, STDOUT_FILENO);
    close(saved);
    fclose(tmp);
    return rc;
}

static int has_line(const char *line)
{
    char *at = strstr(s_out, line);
    return at != NULL && (at == s_out || at[-1] == '\n')
           && at[strlen(line)] == '\n';
}

static void test_a_failing_case_fails_the_app(void)
{
    const psx_case_t *const table[] = { &C_PASS, &C_FAIL };
    int rc = capture(table, 2, 1, NULL);
    CHECK(rc != 0);
    CHECK(has_line("POSIXTS app_t c_pass PASS alpha,beta"));
    CHECK(has_line("POSIXTS app_t c_fail FAIL gamma l7 x == 1"));
    CHECK(has_line("POSIXTS-END app_t 2 1"));
}

static void test_unsupported_and_unresolved_are_not_passes(void)
{
    const psx_case_t *const table[] = { &C_PASS, &C_UNSUP, &C_UNRES };
    int rc = capture(table, 3, 1, NULL);
    CHECK(rc != 0);
    CHECK(has_line("POSIXTS app_t c_unsup UNSUPPORTED delta ENOSYS"));
    CHECK(has_line("POSIXTS app_t c_unres UNRESOLVED epsilon l9 setup"));
    CHECK(has_line("POSIXTS-END app_t 3 2"));
}

static void test_all_passing_exits_zero(void)
{
    const psx_case_t *const table[] = { &C_PASS };
    CHECK_INT(capture(table, 1, 1, NULL), 0);
    CHECK(has_line("POSIXTS-END app_t 1 0"));
}

static void test_a_board_only_case_is_reported_not_run(void)
{
    const psx_case_t *const table[] = { &C_PASS, &C_BOARD };
    CHECK_INT(capture(table, 2, 1, NULL), 0);
    CHECK(has_line("POSIXTS app_t c_board UNSUPPORTED zeta board-only"));
    CHECK(has_line("POSIXTS-END app_t 2 1"));
}

static void test_a_case_id_runs_that_case_alone(void)
{
    const psx_case_t *const table[] = { &C_PASS, &C_FAIL };
    char *argv[] = { "app_t", "c_fail", NULL };
    CHECK(capture(table, 2, 2, argv) != 0);
    CHECK(strstr(s_out, "c_pass") == NULL);
    CHECK(has_line("POSIXTS-END app_t 1 1"));

    char *none[] = { "app_t", "c_nope", NULL };
    CHECK(capture(table, 2, 2, none) != 0);
    CHECK(has_line("POSIXTS-END app_t 0 1"));
}

static void test_every_line_follows_the_contract(void)
{
    const psx_case_t *const table[] = { &C_PASS, &C_FAIL, &C_UNSUP, &C_UNRES, &C_BOARD };
    capture(table, 5, 1, NULL);
    int lines = 0;
    for (char *l = strtok(s_out, "\n"); l; l = strtok(NULL, "\n")) {
        lines++;
        char app[32], id[32], res[32];
        int run, bad;
        if (strncmp(l, "POSIXTS-END ", 12) == 0) {
            CHECK_INT(sscanf(l, "POSIXTS-END %31s %d %d", app, &run, &bad), 3);
            continue;
        }
        CHECK_INT(sscanf(l, "POSIXTS %31s %31s %31s", app, id, res), 3);
        CHECK(!strcmp(res, "PASS") || !strcmp(res, "FAIL")
              || !strcmp(res, "UNRESOLVED") || !strcmp(res, "UNSUPPORTED"));
        CHECK(strlen(l) < 120);
    }
    CHECK_INT(lines, 6);
}

int main(void)
{
    test_a_failing_case_fails_the_app();
    test_unsupported_and_unresolved_are_not_passes();
    test_all_passing_exits_zero();
    test_a_board_only_case_is_reported_not_run();
    test_a_case_id_runs_that_case_alone();
    test_every_line_follows_the_contract();
    return t_report("test_psx_harness");
}
