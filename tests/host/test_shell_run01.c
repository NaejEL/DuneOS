/*
 * SHELL-RUN-01: the one search path of the shell, `run` gone, and `cmd &` as a job of
 * the shell that read it. The shipped shell_cmds.c in the three builds the project
 * ships: -DSHELL_THIN (a board with PSRAM), -DSHELL_SH (/bin/sh) and -DSHELL_OLD_BUILD
 * (the resident shell of a board without), against the stand-ins of shell_stubs.c.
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

static const char *slurp(const char *path)
{
    static char buf[4096];
    char b[512];
    FILE *f = fopen(real(path, b, sizeof(b)), "r");
    size_t n = f ? fread(buf, 1, sizeof(buf) - 1, f) : 0;
    if (f) fclose(f);
    buf[n] = '\0';
    return buf;
}

static void reset(void)
{
    if (s_jobs) {
        for (int i = 0; i < SHELL_JOBS_MAX; i++)
            if (s_jobs->j[i].num) job_drop(&s_jobs->j[i]);
        jobs_trim();
    }
    s_last_bg = 0;
    s_job_last = 0;
#ifdef SHELL_FULL
    while (s_funcs) func_unlink(s_funcs);
    s_loop_ctl = LOOP_NONE;
#endif
    free(s_vars);
    s_vars = NULL;
    s_nvars = 0;
    s_status = 0;
#ifdef SHELL_SH
    s_prompt_mode = 1;
    s_cmds_run = s_funcs_def = 0;
    s_state_out[0] = '\0';
#endif
    g_ext_status = 0;
    g_out_len = 0;
    g_out[0] = '\0';
    g_argc = 0;
    g_exited = 0;
    g_efault = 0;
    ch_reset();
    snprintf(s_cwd, sizeof(s_cwd), "/");
}

/* One typed line; what it printed. */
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

/* The prompt is about to be drawn: a resident shell reports its ended jobs here, `sh`
 * did at the end of the line. */
static const char *prompt(void)
{
#ifndef SHELL_SH
    shell_before_prompt();
#endif
    return g_out;
}

static const char *last_path(void)
{
    return g_nlog ? g_spawn_paths[g_nlog - 1] : "";
}

static const char *report(int num, char mark, const char *state, const char *text)
{
    static char b[128];
    snprintf(b, sizeof(b), "[%d]%c  %-27s%s\n", num, mark, state, text);
    return b;
}

/* A refused redirection names the target and the reason, as BusyBox does. */
static void test_redirection_refusal_names_why(void)
{
    reset();
    const char *o = run("echo x > /nodir/f");
    CHECK(strstr(o, "shell: /nodir/f: No such file or directory") != NULL);
    CHECK(strstr(o, "cannot open redirection target") == NULL);
    CHECK_INT(s_status, 1);

    g_out_len = 0;
    g_out[0]  = '\0';
    errno     = EACCES;
    redir_refused("/sys/class/backlight/backlight0/brightness");
    CHECK_STR(g_out, "shell: /sys/class/backlight/backlight0/brightness: Permission denied\n");
}

/* ----- AC1: one search path -------------------------------------------------- */

static void test_search_path(void)
{
    reset();
    run("other a");
    CHECK_STR(last_path(), "/sd/apps/other.dap");
    CHECK_INT(s_status, 0);
    CHECK_STR(g_child, "other");

    run("ext a");
    CHECK_STR(last_path(), "/bin/ext.dap");

    run("onlysd");
    CHECK_STR(last_path(), "/sd/bin/onlysd.dap");

    var_set("PATH", "/sd/bin:/bin");
    run("ext a");
    CHECK_STR(last_path(), "/sd/bin/ext.dap");

    var_set("PATH", "/bin");
    CHECK_STR(run("other a"), "other: command not found\n");
    CHECK_INT(s_status, 127);
    var_set("PATH", "");

    run("snake.dap");
    CHECK_STR(last_path(), "/sd/apps/snake.dap");
    CHECK_INT(s_status, 0);

    CHECK_STR(run("./nope"), "./nope: not found\n");
    CHECK_INT(s_status, 127);
    CHECK_STR(run("/sd/apps/nope"), "/sd/apps/nope: not found\n");
    CHECK_INT(s_status, 127);

    run("/sd/apps/other");
    CHECK_STR(last_path(), "/sd/apps/other.dap");
    run("/sd/apps/other.dap");
    CHECK_STR(last_path(), "/sd/apps/other.dap");

    snprintf(s_cwd, sizeof(s_cwd), "/sd/apps");
    run("./other");
    CHECK_STR(last_path(), "/sd/apps/other.dap");
    snprintf(s_cwd, sizeof(s_cwd), "/");
}

#ifdef SHELL_THIN
static void test_thin_hand_off_without_sh_on_the_path(void)
{
    reset();
    var_set("PATH", "/sd/bin");
    run("for i in 1 2; do echo $i; done");
    CHECK_STR(last_path(), "/bin/sh.dap");
    CHECK_INT(g_spawns, 1);
    CHECK_INT(s_status, 0);
    var_set("PATH", "");
}
#endif

#ifndef SHELL_THIN
static void test_script_follows_path(void)
{
    reset();
    run("hi.sh");
    CHECK_STR(g_out, "hi from a script\n");
    var_set("PATH", "/bin");
    CHECK_STR(run("hi.sh"), "hi.sh: command not found\n");
    CHECK_INT(s_status, 127);
    var_set("PATH", "");
}
#endif

#ifndef SHELL_SH
static void test_completion(void)
{
    reset();
    int ts = 0, bo = 0;
    CHECK_INT(shell_completions("sna", 3, &ts, &bo), 1);
    CHECK_STR(shell_comp_name(0, NULL), "snake");
    CHECK(shell_completions("onl", 3, &ts, &bo) == 1);
    CHECK_STR(shell_comp_name(0, NULL), "onlysd");
    shell_completions("ru", 2, &ts, &bo);
    for (int i = 0; shell_comp_name(i, NULL); i++) CHECK(strcmp(shell_comp_name(i, NULL), "run") != 0);
    CHECK_INT(shell_completions("jo", 2, &ts, &bo) >= 2, 1);
    CHECK_INT(shell_completions("wai", 3, &ts, &bo), 1);
    CHECK_STR(shell_comp_name(0, NULL), "wait");

    var_set("PATH", "/bin");
    CHECK_INT(shell_completions("sna", 3, &ts, &bo), 0);
    var_set("PATH", "");
}
#endif

/* ----- AC4: `run` is gone ----------------------------------------------------- */

static void test_run_is_gone(void)
{
    reset();
    CHECK_STR(run("run ext"), "run: command not found\n");
    CHECK_INT(s_status, 127);
    CHECK_INT(g_spawns, 0);
#ifndef SHELL_SH
    CHECK_INT(stub_install_help(DUNEOS_APP_NAME), 0);
    run("help");
    CHECK(strstr(g_out, "\n  run ") == NULL);
    CHECK(strstr(g_out, "run [") == NULL);
    CHECK(strstr(g_out, "cmd [args] &") != NULL);
#endif
    CHECK_INT(is_builtin("run"), 0);
    CHECK_INT(is_builtin("jobs"), 1);
    CHECK_INT(is_builtin("wait"), 1);
}

/* ----- AC5, AC6, AC8: jobs ----------------------------------------------------- */

static void test_job_start(void)
{
    reset();
    int base = g_live;
    CHECK_STR(run("job a b &"), "[1] 100\n");
    CHECK_INT(s_status, 0);
    CHECK_INT(s_last_bg, 100);
    CHECK_INT(g_last_upstream, DUNEOS_CHILD_BACKGROUND);
    CHECK_STR(g_argv[1], "a");
    CHECK_STR(g_argv[2], "b");
    CHECK_STR(run("echo $!"), "100\n");
    CHECK_STR(run("echo $?"), "0\n");

    child_end(100, 0);
    CHECK_STR(run("echo x"),
#ifdef SHELL_SH
              "x\n[1]+  Done                       job a b\n"
#else
              "x\n"
#endif
              );
    CHECK_STR(prompt(),
#ifdef SHELL_SH
              "x\n[1]+  Done                       job a b\n"
#else
              "x\n[1]+  Done                       job a b\n"
#endif
              );
    CHECK(s_jobs == NULL);
    CHECK_INT(g_live, base);
}

static void test_job_output_while_waiting(void)
{
    reset();
    int base = g_live;
    memcpy(g_job_out, "hello\n", 6);
    g_job_outlen = 6;
    char seen[256];
    snprintf(seen, sizeof(seen), "%s", run("job &"));
    CHECK(strncmp(seen, "[1] 100\n", 8) == 0);
    g_job_end_after = 3;
    run("job");
    strncat(seen, g_out, sizeof(seen) - strlen(seen) - 1);
    CHECK(strstr(seen, "hello\n") != NULL);

    child_end(100, 0);
    run("wait");
    jobs_show(0);
    CHECK(s_jobs == NULL);
    CHECK_INT(g_live, base);
    CHECK_INT(g_efault, 0);
}

static void test_job_redirects(void)
{
    reset();
    int base = g_live;
    memcpy(g_job_out, "out\n", 4);
    g_job_outlen = 4;
#ifdef SHELL_SH
    CHECK_STR(run("job > /tmp/r1 &"), "[1] 100\n");
#else
    snprintf(g_job_err, sizeof(g_job_err), "err\n");
    CHECK_STR(run("job > /tmp/r1 2>&1 &"), "[1] 100\n");
#endif
    run("echo again");
    child_end(100, 0);
    run("wait");
#ifdef SHELL_SH
    CHECK_STR(slurp("/tmp/r1"), "out\n");
#else
    CHECK_STR(slurp("/tmp/r1"), "out\nerr\n");
#endif

    memcpy(g_job_out, "more\n", 5);
    g_job_outlen = 5;
    run("job >> /tmp/r1 &");
    run("echo again");
    child_end(101, 0);
    run("wait");
#ifdef SHELL_SH
    CHECK_STR(slurp("/tmp/r1"), "out\nmore\n");
#else
    CHECK_STR(slurp("/tmp/r1"), "out\nerr\nmore\n");
#endif

#ifndef SHELL_SH
    memcpy(g_job_out, "e\n", 2);
    g_job_outlen = 2;
    snprintf(g_job_err, sizeof(g_job_err), "bad\n");
    run("job > /tmp/r2 2> /tmp/r3 &");
    child_end(102, 0);
    run("wait");
    CHECK_STR(slurp("/tmp/r2"), "e\n");
    CHECK_STR(slurp("/tmp/r3"), "bad\n");
#endif
    jobs_show(0);
    CHECK(s_jobs == NULL);
    CHECK_INT(g_live, base);
}

static void test_job_jobs_and_wait(void)
{
    reset();
    run("job a &");
    run("job b &");
    CHECK_STR(run("jobs"), "[1]-  Running                    job a &\n[2]+  Running                    job b &\n");
    child_end(100, 5);
    run("wait %1");
    CHECK_INT(s_status, 5);
    child_end(101, 7);
    run("wait 101");
    CHECK_INT(s_status, 7);
    CHECK(s_jobs == NULL);
    CHECK_STR(run("jobs"), "");

    CHECK_STR(run("wait 99999"), "wait: 99999: no such job\n");
    CHECK_INT(s_status, 127);
}

static void test_job_end_reports(void)
{
    static const struct { int code; const char *state; } t[] = {
        { 0, "Done" }, { 3, "Done(3)" }, { 137, "Killed" }, { 143, "Terminated" },
    };
    for (size_t i = 0; i < sizeof(t) / sizeof(t[0]); i++) {
        reset();
        run("job &");
        child_end(100, t[i].code);
        run("echo x");
        const char *o = prompt();
        CHECK(strstr(o, report(1, '+', t[i].state, "job")) != NULL);
        CHECK(s_jobs == NULL);
    }
}

static void test_job_limit(void)
{
    reset();
    for (int i = 0; i < SHELL_JOBS_MAX; i++) run("job &");
    CHECK_INT(g_spawns, SHELL_JOBS_MAX);
    CHECK_STR(run("job &"), "shell: too many jobs\n");
    CHECK_INT(s_status, 1);
    CHECK_INT(g_spawns, SHELL_JOBS_MAX);
    for (int i = 0; i < SHELL_JOBS_MAX; i++) child_end(100 + i, 0);
    run("job &");
    CHECK_INT(s_status, 0);
    CHECK_INT(g_spawns, SHELL_JOBS_MAX + 1);
    CHECK(strstr(g_out, "[1] 103\n") != NULL);
    child_end(103, 0);
    run("wait");
    jobs_show(0);
    CHECK(s_jobs == NULL);
}

static void test_job_ctrl_c(void)
{
    reset();
    run("job &");
    g_job_end_after = 50;
    g_ctrlc_in = 2;
    run("job");
    CHECK_INT(s_status, 130);
    CHECK_INT(g_nstops, 1);
    CHECK_INT(g_stops[0], 101);
    CHECK(s_jobs != NULL);
    CHECK_INT(shell_jobs_count(s_jobs), 1);
    CHECK(ch_find(100) != NULL);
    child_end(100, 0);
    run("wait");
    jobs_show(0);
    CHECK(s_jobs == NULL);
}

static void test_job_refusals(void)
{
    reset();
#ifdef SHELL_SH
    CHECK_STR(run("echo x &"), "shell: only an external command or pipeline can run in the background\n");
#else
    CHECK_STR(run("echo x &"), "shell: only an external command can run in the background\n");
#endif
    CHECK_INT(s_status, 1);
    CHECK_INT(g_spawns, 0);
    CHECK(s_jobs == NULL);
#ifdef SHELL_OLD
    CHECK_STR(run("hi.sh &"), "shell: only an external command can run in the background\n");
    CHECK_INT(s_status, 1);
    CHECK_INT(g_spawns, 0);
#endif
    CHECK_STR(run("nosuch &"), "nosuch: command not found\n");
    CHECK_INT(s_status, 127);
    CHECK(s_jobs == NULL);
#ifdef SHELL_SH
    CHECK_STR(run("( job ) &"), "shell: only an external command or pipeline can run in the background\n");
    CHECK_INT(s_status, 1);
    run("f() { echo in f; }");
    CHECK_STR(run("f &"), "shell: only an external command or pipeline can run in the background\n");
    CHECK_INT(s_status, 1);
    CHECK_INT(g_spawns, 0);
    CHECK(s_jobs == NULL);
#endif
}

#ifdef SHELL_OLD
static void test_job_refusals_old(void)
{
    reset();
    run("f() { echo in f; }");
    CHECK_STR(run("f &"), "shell: only an external command can run in the background\n");
    CHECK_INT(s_status, 1);
    CHECK_INT(g_spawns, 0);
    CHECK_STR(run("( job ) &"), "(: command not found\n");
    CHECK(s_status != 0);
    CHECK_INT(g_spawns, 0);
    CHECK_STR(run("job | job &"), "shell: '&' must end a simple command, with no pipe\n");
    CHECK_INT(s_status, 1);
    CHECK_STR(run("job && job &"), "shell: '&' after && or || is not supported\n");
    CHECK_INT(s_status, 2);
    CHECK_INT(g_spawns, 0);
    CHECK(s_jobs == NULL);
}
#endif

#ifndef SHELL_OLD
/* `$!` crosses the hand-off to `sh` and, with the state `sh` leaves, back. */
static void test_last_bg_crosses_the_hand_off(void)
{
    char text[SOURCE_MAX];
    reset();
    s_last_bg = 4242;
    s_status = 3;
    CHECK_INT(state_write("/tmp/.t_handoff", "echo $!\n"), 0);

    s_last_bg = 0;
    s_status = 0;
    CHECK_INT(state_read("/tmp/.t_handoff", text, sizeof(text)), 0);
    CHECK_INT(s_last_bg, 4242);
    CHECK_INT(s_status, 3);
    CHECK_STR(text, "echo $!\n");

    s_last_bg = 7;
    CHECK_INT(state_read("/tmp/.t_handoff", NULL, 0), 0);
    CHECK_INT(s_last_bg, 7);
    unlink(real("/tmp/.t_handoff", text, sizeof(text)));
}
#endif

#ifndef SHELL_SH
/* AC6: a console whose read blocks waits a slice at a time while a job is alive. */
static void test_input_wait(void)
{
    reset();
    int printed = 1;
    CHECK_INT(shell_input_wait(0, &printed), 1);
    CHECK_INT(printed, 0);

    memcpy(g_job_out, "tick\n", 5);
    g_job_outlen = 5;
    run("job &");
    g_select_after = 0;
    CHECK_INT(shell_input_wait(0, &printed), 0);
    CHECK_INT(printed, 1);
    CHECK(strstr(g_out, "tick\n") != NULL);

    CHECK_INT(shell_input_wait(0, &printed), 0);
    CHECK_INT(printed, 0);

    g_select_after = 1;
    CHECK_INT(shell_input_wait(0, &printed), 1);

    g_select_fail = 1;
    CHECK_INT(shell_input_wait(0, &printed), 1);
    g_select_fail = 0;

    child_end(100, 0);
    run("wait");
    jobs_show(0);
    CHECK(s_jobs == NULL);
}

/* AC8: the shell, or the telnet session, ends. */
static void test_session_end(void)
{
    reset();
    run("job a &");
    run("job b &");
    CHECK_INT(shell_jobs_count(s_jobs), 2);
    jobs_end();
    CHECK_INT(g_nkills, 2);
    CHECK_INT(g_kills[0], 100);
    CHECK_INT(g_kill_sigs[0], 15);
    CHECK_INT(g_kills[1], 101);
    CHECK_INT(g_kill_sigs[1], 15);
    CHECK(s_jobs == NULL);
    CHECK_INT(s_last_bg, 0);
    CHECK_INT(ch_live(), 0);

    jobs_end();
    CHECK_INT(g_nkills, 2);
}
#endif

int main(void)
{
    snprintf(g_root, sizeof(g_root), "%s/shrun01.XXXXXX", getenv("TMPDIR") ? getenv("TMPDIR") : "/tmp");
    if (!mkdtemp(g_root)) { perror("mkdtemp"); return 2; }
    put_dir("/tmp");
    put_dir("/bin");
    put_dir("/sd");
    put_dir("/sd/bin");
    put_dir("/sd/apps");
    put_dir("/dev");
    put_file("/dev/null", "");
    put_file("/bin/ext.dap", "");
    put_file("/bin/job.dap", "");
    put_file("/bin/sh.dap", "");
    put_file("/sd/bin/ext.dap", "");
    put_file("/sd/bin/onlysd.dap", "");
    put_file("/sd/apps/other.dap", "");
    put_file("/sd/apps/snake.dap", "");
    put_file("/sd/bin/hi.sh", "echo hi from a script\n");

#ifndef SHELL_SH
    (void)shell_feed;
#endif
#ifdef SHELL_SH
    (void)sh_main;
#endif
#ifndef SHELL_SH
    (void)shell_comp_lcp;
#endif
    test_search_path();
    test_redirection_refusal_names_why();
#ifdef SHELL_THIN
    test_thin_hand_off_without_sh_on_the_path();
#endif
#ifndef SHELL_THIN
    test_script_follows_path();
#endif
#ifndef SHELL_SH
    test_completion();
#endif
    test_run_is_gone();
    test_job_start();
    test_job_output_while_waiting();
    test_job_redirects();
    test_job_jobs_and_wait();
    test_job_end_reports();
    test_job_limit();
    test_job_ctrl_c();
    test_job_refusals();
#ifdef SHELL_OLD
    test_job_refusals_old();
#endif
#ifndef SHELL_SH
    test_input_wait();
    test_session_end();
#endif
#ifndef SHELL_OLD
    test_last_bg_crosses_the_hand_off();
#endif

    nftw(g_root, rm_cb, 16, FTW_DEPTH | FTW_PHYS);
    return t_report(
#if defined(SHELL_SH)
        "test_shell_run01_sh"
#elif defined(SHELL_OLD_BUILD)
        "test_shell_run01_old"
#else
        "test_shell_run01"
#endif
        );
}
