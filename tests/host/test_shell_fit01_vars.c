/*
 * FIT-01: a command never runs with a variable the shell failed to set. The variable table is
 * taken at the first assignment, so every caller of var_set has to stop when it cannot be: a
 * `for` loop, `local`, `export`, a plain assignment, the state a hand-off brings back, and the
 * restore of a function or subshell frame, which must not need memory at all. The shipped
 * shell_cmds.c in -DSHELL_OLD_BUILD and -DSHELL_SH.
 */
#define _GNU_SOURCE
#ifdef SHELL_OLD_BUILD
#define SHELL_FULL 1
#endif
#include <stdio.h>

#ifndef SHELL_SH
#define SHELL_JOBS_ONE_STAGE
#endif

#include "duneos/child_table.h"
#include "duneos/glob.h"
#include "duneos/tmpfs_store.h"
#include "shell_bg.h"
#include "shell_complete.h"
#include "shell_exec_args.h"
#include "shell_jobs.h"
#include "shell_redir_policy.h"
#include "shell_run_path.h"
#include "shell_script.h"
#include "shell_wait.h"
#include "tassert.h"
#include "shell_stubs.h"

static char s_cwd[256] = "/";

#include "shell_cmds.c"


static int rm_cb(const char *p, const struct stat *sb, int flag, struct FTW *ftw)
{
    (void)sb; (void)flag; (void)ftw;
    return remove(p);
}

static void put_dir(const char *path)
{
    char b[512];
    mkdir(real(path, b, sizeof(b)), 0755);
}

static void put_file(const char *path, const char *text)
{
    char b[512];
    FILE *f = fopen(real(path, b, sizeof(b)), "w");
    if (!f) { perror(b); exit(2); }
    fputs(text, f);
    fclose(f);
}

static void reset(void)
{
    shell_stubs_reset();
    if (s_jobs) {
        for (int i = 0; i < SHELL_JOBS_MAX; i++)
            if (s_jobs->j[i].num) job_drop(&s_jobs->j[i]);
        jobs_trim();
    }
    s_last_bg = 0;
    s_job_last = 0;
    while (s_funcs) func_unlink(s_funcs);
    s_loop_ctl = LOOP_NONE;
    while (s_frame) frame_pop();
    free(s_vars);
    s_vars = NULL;
    s_nvars = 0;
    s_status = 0;
#ifdef SHELL_SH
    s_prompt_mode = 1;
    s_cmds_run = s_funcs_def = 0;
    s_state_out[0] = '\0';
#endif
    g_out_len = 0;
    g_out[0] = '\0';
    ch_reset();
    snprintf(s_cwd, sizeof(s_cwd), "/");
}

static const char *run(const char *text)
{
    char *buf = malloc(strlen(text) + 1);
    strcpy(buf, text);
    g_out_len = 0;
    g_out[0] = '\0';
    exec_line(buf);
    free(buf);
    return g_out;
}

static void test_a_for_loop_that_cannot_set_its_variable_never_runs_the_body(void)
{
    reset();
    g_vars_fail = 1;
    run("for f in a b; do echo ran $f; done");
    CHECK(strstr(g_out, "ran") == NULL);
    CHECK(strstr(g_out, "shell: out of memory\n") != NULL);
    CHECK_INT(s_status, 1);
    g_vars_fail = 0;
    run("for f in a b; do echo ran $f; done");
    CHECK(strstr(g_out, "ran a\nran b\n") != NULL);
}

static void test_a_full_table_fails_the_loop_and_local_like_a_failed_allocation(void)
{
    reset();
    for (int i = 0; i < SH_MAXVARS; i++) {
        char n[16];
        snprintf(n, sizeof(n), "v%d=1", i);
        run(n);
    }
    CHECK_INT(s_nvars, SH_MAXVARS);
    run("for f in a; do echo ran $f; done");
    CHECK(strstr(g_out, "ran") == NULL);
    CHECK(strstr(g_out, "shell: too many variables\n") != NULL);
    CHECK_INT(s_status, 1);
    run("export extra=1");
    CHECK(strstr(g_out, "shell: too many variables\n") != NULL);
    run("v0=2");
    CHECK_INT(s_status, 0);
    CHECK_STR(var_get("v0"), "2");
}

#ifdef SHELL_SH
static void test_state_read_gives_the_table_back_when_no_variable_is_left(void)
{
    reset();
    run("x=1");
    CHECK(s_vars != NULL);
    put_file("/tmp/st.empty", "0\n0\n/\n0\n");
    CHECK_INT(state_read("/tmp/st.empty", NULL, 0), 0);
    CHECK_INT(s_nvars, 0);
    CHECK(s_vars == NULL);
}
#endif

static void test_local_that_cannot_set_its_variable_ends_the_function(void)
{
    reset();
    run("f() { local d=/x; echo body $d; echo second; }");
    g_vars_fail = 1;
    run("f");
    CHECK(strstr(g_out, "body") == NULL);
    CHECK(strstr(g_out, "second") == NULL);
    CHECK(strstr(g_out, "shell: out of memory\n") != NULL);
    CHECK_INT(s_status, 1);
    CHECK(s_frame == NULL);
    CHECK(s_nvars == 0);
    g_vars_fail = 0;
    run("f");
    CHECK(strstr(g_out, "body /x\nsecond\n") != NULL);
    CHECK_STR(var_get("d"), "");
}

static void test_export_and_assignment_that_cannot_set_stop(void)
{
    reset();
    g_vars_fail = 1;
    run("export x=1");
    CHECK(strstr(g_out, "shell: out of memory\n") != NULL);
    CHECK_INT(s_status, 1);
    run("x=1");
    CHECK(strstr(g_out, "shell: out of memory\n") != NULL);
    CHECK_INT(s_status, 1);
    CHECK_STR(var_get("x"), "");
}

static void test_a_restore_never_needs_memory(void)
{
    reset();
    run("x=1");
    run("k() { local x=2; unset x; }");
    g_vars_fail = 1;
    run("k");
    g_vars_fail = 0;
    CHECK_STR(var_get("x"), "1");
    run("h() { local y=1; unset y; }");
    run("unset x");
    CHECK(s_vars == NULL);
    run("h");
    CHECK(s_vars == NULL);
    CHECK_INT(g_vars_live, 0);
}

#ifdef SHELL_SH
static void test_a_subshell_restore_never_needs_memory(void)
{
    reset();
    run("x=1");
    g_vars_fail = 1;
    run("(unset x; echo in)");
    g_vars_fail = 0;
    CHECK(strstr(g_out, "in\n") != NULL);
    CHECK_STR(var_get("x"), "1");
    run("unset x");
    CHECK(s_vars == NULL);
}
#endif

#ifdef SHELL_SH
static void test_the_state_a_hand_off_brings_back_fails_with_enomem(void)
{
    reset();
    put_file("/tmp/st.in", "0\n0\n/\n1\nx\nval\n");
    g_vars_fail = 1;
    CHECK_INT(state_read("/tmp/st.in", NULL, 0), -ENOMEM);
    g_vars_fail = 0;
    CHECK_INT(state_read("/tmp/st.in", NULL, 0), 0);
    CHECK_STR(var_get("x"), "val");
}
#endif

int main(void)
{
    snprintf(g_root, sizeof(g_root), "%s/shfit01v.XXXXXX", getenv("TMPDIR") ? getenv("TMPDIR") : "/tmp");
    if (!mkdtemp(g_root)) { perror("mkdtemp"); return 2; }
    put_dir("/tmp");
    put_dir("/bin");
    put_dir("/dev");
    put_file("/dev/null", "");

    test_a_for_loop_that_cannot_set_its_variable_never_runs_the_body();
    test_a_full_table_fails_the_loop_and_local_like_a_failed_allocation();
    test_local_that_cannot_set_its_variable_ends_the_function();
    test_export_and_assignment_that_cannot_set_stop();
    test_a_restore_never_needs_memory();
#ifdef SHELL_SH
    test_a_subshell_restore_never_needs_memory();
#endif
#ifdef SHELL_SH
    test_state_read_gives_the_table_back_when_no_variable_is_left();
    test_the_state_a_hand_off_brings_back_fails_with_enomem();
    (void)sh_main;
#else
    (void)shell_feed;
    (void)shell_comp_name;
    (void)shell_comp_lcp;
    (void)shell_completions;
#endif

    nftw(g_root, rm_cb, 16, FTW_DEPTH | FTW_PHYS);
    return t_report(
#ifdef SHELL_SH
        "test_shell_fit01_vars_sh"
#else
        "test_shell_fit01_vars_old"
#endif
        );
}
