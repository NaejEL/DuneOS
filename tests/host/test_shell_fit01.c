/*
 * FIT-01: what a resident shell keeps. The completion table lives for one Tab press, the
 * variable table from the first assignment to the last unset, and `help` reads its text
 * from share/<app>/help.txt. The shipped shell_cmds.c in the two resident builds:
 * -DSHELL_THIN (a board with PSRAM) and -DSHELL_OLD_BUILD (a board without).
 */
#define _GNU_SOURCE
#ifdef SHELL_OLD_BUILD
#define SHELL_FULL 1
#endif
#include <stdio.h>

#define SHELL_JOBS_ONE_STAGE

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

static void put_file(const char *path, const char *text)
{
    char b[512];
    FILE *f = fopen(real(path, b, sizeof(b)), "w");
    if (!f) { perror(b); exit(2); }
    fputs(text, f);
    fclose(f);
}

static void put_dir(const char *path)
{
    char b[512];
    mkdir(real(path, b, sizeof(b)), 0755);
}

static void drop_help(void)
{
    char b[512];
    remove(real("/share/" DUNEOS_APP_NAME "/help.txt", b, sizeof(b)));
}

static void reset(void)
{
    shell_stubs_reset();
    shell_comp_release();
    free(s_vars);
    s_vars = NULL;
    s_nvars = 0;
    s_status = 0;
    g_out_len = 0;
    g_out[0] = '\0';
    ch_reset();
    snprintf(s_cwd, sizeof(s_cwd), "/");
}

static const char *run(const char *text)
{
    char buf[128];
    snprintf(buf, sizeof(buf), "%s", text);
    g_out_len = 0;
    g_out[0] = '\0';
    exec_line(buf);
    return g_out;
}

/* ----- the completion table lives for a Tab press ------------------------------------ */

static void test_completion_table_is_released(void)
{
    reset();
    int ts, bo;
    int live = g_live;
    CHECK(shell_completions("ex", 2, &ts, &bo) >= 1);
    CHECK_INT(g_live, live + 1);
    CHECK_STR(shell_comp_name(0, NULL), "exit");
    shell_comp_release();
    CHECK_INT(g_live, live);
    CHECK(shell_comp_name(0, NULL) == NULL);

    /* a second Tab with nothing released first does not leak the first table */
    shell_completions("ex", 2, &ts, &bo);
    shell_completions("pw", 2, &ts, &bo);
    CHECK_INT(g_live, live + 1);
    shell_comp_release();
    shell_comp_release();
    CHECK_INT(g_live, live);
}

static void test_tab_with_no_memory_completes_nothing(void)
{
    reset();
    int ts, bo;
    int live = g_live;
    g_malloc_fail = 1;
    CHECK_INT(shell_completions("ex", 2, &ts, &bo), 0);
    CHECK(shell_comp_name(0, NULL) == NULL);
    char lcp[16] = "keep";
    CHECK_INT(shell_comp_lcp(lcp, sizeof(lcp)), 0);
    CHECK_INT(g_live, live);
    g_malloc_fail = 0;
    CHECK(shell_completions("ex", 2, &ts, &bo) >= 1);
    shell_comp_release();
}

/* ----- the variable table is taken on first use ----------------------------------------- */

static void test_variable_table_comes_and_goes(void)
{
    reset();
    int live = g_live;
    CHECK(s_vars == NULL);
    run("x=1");
    CHECK_INT(s_status, 0);
    CHECK_STR(var_get("x"), "1");
    CHECK_INT(g_vars_live, 1);
    run("y=2");
    CHECK_INT(g_vars_live, 1);
    run("unset x");
    CHECK_STR(var_get("y"), "2");
    CHECK_INT(g_vars_live, 1);
    run("unset y");
    CHECK(s_vars == NULL);
    CHECK_INT(g_vars_live, 0);
    CHECK_INT(g_live, live);
    run("unset y");
    CHECK_INT(g_live, live);
}

static void test_a_variable_with_no_memory_says_so(void)
{
    reset();
    int live = g_live;
    g_malloc_fail = 1;
    CHECK_INT(var_set("x", "1"), -ENOMEM);
    g_malloc_fail = 0;
    CHECK_INT(s_nvars, 0);
    CHECK_INT(g_live, live);

    int said = 0;
    for (int n = 1; n <= 8; n++) {
        reset();
        g_malloc_fail = n;
        run("x=1");
        g_malloc_fail = 0;
        if (strstr(g_out, "shell: out of memory\n")) {
            said++;
            CHECK_INT(s_status, 1);
            CHECK_STR(var_get("x"), "");
        } else {
            CHECK_INT(s_status, 0);
            CHECK_STR(var_get("x"), "1");
        }
    }
    CHECK(said >= 2);
    reset();
    run("x=1");
    CHECK_INT(s_status, 0);
}

static void test_twelve_variables_still_work(void)
{
    reset();
    char line[32];
    for (int i = 0; i < 12; i++) {
        snprintf(line, sizeof(line), "v%d=%d", i, i * 3);
        run(line);
        CHECK_INT(s_status, 0);
    }
    CHECK_INT(s_nvars, 12);
    for (int i = 0; i < 12; i++) {
        char name[8], want[8];
        snprintf(name, sizeof(name), "v%d", i);
        snprintf(want, sizeof(want), "%d", i * 3);
        CHECK_STR(var_get(name), want);
    }
    run("set");
    CHECK(strstr(g_out, "v11=33\n") != NULL);
    for (int i = 0; i < 12; i++) {
        snprintf(line, sizeof(line), "unset v%d", i);
        run(line);
    }
    CHECK(s_vars == NULL);
}

/* ----- help is a file ------------------------------------------------------------------- */

static void test_help_prints_the_file(void)
{
    reset();
    CHECK_INT(stub_install_help(DUNEOS_APP_NAME), 0);
    run("help");
    CHECK_INT(s_status, 0);
    CHECK(strncmp(g_out, "Built-in commands:\n", 19) == 0);
    CHECK(strstr(g_out, "cmd [args] &") != NULL);
    CHECK(strstr(g_out, "\\ at line end continues") != NULL);
    CHECK(strstr(g_out, "{o}") == NULL);
    CHECK(strstr(g_out, "{t}") == NULL);
#ifdef SHELL_OLD
    CHECK(strstr(g_out, "( list ) subshell") == NULL);
    CHECK(strstr(g_out, "run by /bin/sh") == NULL);
#else
    CHECK(strstr(g_out, "( list ) subshell") != NULL);
    CHECK(strstr(g_out, "run by /bin/sh") != NULL);
#endif
    CHECK(strstr(g_out, "gpioinfo gpioget gpioset") != NULL);
}

static void test_a_line_longer_than_the_buffer_is_cut_not_overrun(void)
{
    reset();
    char big[400];
    memset(big, 'a', sizeof(big) - 2);
    big[sizeof(big) - 2] = '\n';
    big[sizeof(big) - 1] = '\0';
    put_dir("/share");
    put_dir("/share/" DUNEOS_APP_NAME);
    put_file("/share/" DUNEOS_APP_NAME "/help.txt", big);
    run("help");
    CHECK_INT(s_status, 0);
    CHECK(g_out_len > 100 && g_out_len < 120);
}

static void test_help_without_the_file_lists_the_builtin_names(void)
{
    reset();
    drop_help();
    run("help");
    CHECK_INT(s_status, 0);
    CHECK(strstr(g_out, "Built-in commands:\n") == g_out);
    for (size_t i = 0; i < sizeof(k_builtins) / sizeof(k_builtins[0]); i++) CHECK(strstr(g_out, k_builtins[i]) != NULL);
    CHECK(strstr(g_out, "cmd [args] &") == NULL);
}

int main(void)
{
    snprintf(g_root, sizeof(g_root), "%s/shfit01.XXXXXX", getenv("TMPDIR") ? getenv("TMPDIR") : "/tmp");
    if (!mkdtemp(g_root)) { perror("mkdtemp"); return 2; }
    put_dir("/tmp");
    put_dir("/bin");
    put_dir("/dev");
    put_file("/dev/null", "");

    (void)shell_comp_lcp;
    (void)shell_feed;
    test_completion_table_is_released();
    test_tab_with_no_memory_completes_nothing();
    test_variable_table_comes_and_goes();
    test_a_variable_with_no_memory_says_so();
    test_twelve_variables_still_work();
    test_help_prints_the_file();
    test_a_line_longer_than_the_buffer_is_cut_not_overrun();
    test_help_without_the_file_lists_the_builtin_names();

    nftw(g_root, rm_cb, 16, FTW_DEPTH | FTW_PHYS);
    return t_report(
#ifdef SHELL_OLD_BUILD
        "test_shell_fit01_old"
#else
        "test_shell_fit01"
#endif
        );
}
