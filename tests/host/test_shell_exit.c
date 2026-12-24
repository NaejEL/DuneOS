/*
 * `exit` with no number returns the status of the last command, in the three builds of the
 * shipped shell: -DSHELL_THIN, -DSHELL_SH and -DSHELL_OLD_BUILD. A resident shell with a parent
 * ends with that status; one init started has no reader and ends with 0, because the
 * supervisor counts a non-zero end as a crash and stops the service at the fourth.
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

static void reset(void)
{
    s_nvars = 0;
    s_status = 0;
#ifdef SHELL_FULL
    while (s_funcs) func_unlink(s_funcs);
    s_loop_ctl = LOOP_NONE;
#endif
#ifdef SHELL_SH
    s_prompt_mode = 1;
    s_cmds_run = s_funcs_def = 0;
    s_state_out[0] = '\0';
#endif
    g_out_len = 0;
    g_out[0] = '\0';
    g_exited = 0;
    g_exit_code = -1;
    g_ppid = 1;
    ch_reset();
}

static void run(const char *text)
{
    char *buf = malloc(strlen(text) + 1);
    strcpy(buf, text);
    exec_line(buf);
    free(buf);
}

/* `false; exit [N]` on one line: what the board script types on every build. */
static void false_then_exit(const char *exit_line)
{
    char line[32];
    snprintf(line, sizeof(line), "false; %s", exit_line);
    run(line);
}

#ifndef SHELL_SH
/* The same two commands, each on its own line. */
static void false_then_exit_lines(const char *exit_line)
{
    run("false");
    run(exit_line);
}
#endif

#ifdef SHELL_SH
static void test_sh_returns_the_last_status(void)
{
    reset();
    false_then_exit("exit");
    CHECK_INT(g_exited, 1);
    CHECK_INT(g_exit_code, 1);

    reset();
    false_then_exit("exit 3");
    CHECK_INT(g_exit_code, 3);

    reset();
    run("true; exit");
    CHECK_INT(g_exit_code, 0);

    reset();
    g_ppid = 1;
    false_then_exit("exit");
    CHECK_INT(g_exit_code, 1);
}
#else
static void test_resident_with_a_parent(void)
{
    reset();
    g_ppid = 7;
    false_then_exit("exit");
    CHECK_INT(g_exited, 1);
    CHECK_INT(g_exit_code, 1);

    reset();
    g_ppid = 7;
    false_then_exit("exit 3");
    CHECK_INT(g_exit_code, 3);

    reset();
    g_ppid = 7;
    false_then_exit_lines("exit");
    CHECK_INT(g_exited, 1);
    CHECK_INT(g_exit_code, 1);

    reset();
    g_ppid = 7;
    run("true");
    run("exit");
    CHECK_INT(g_exit_code, 0);
}

static void test_resident_without_a_parent(void)
{
    reset();
    g_ppid = DUNEOS_PID_BOOT;
    false_then_exit("exit");
    CHECK_INT(g_exited, 1);
    CHECK_INT(g_exit_code, 0);

    reset();
    g_ppid = DUNEOS_PID_BOOT;
    false_then_exit("exit 3");
    CHECK_INT(g_exited, 1);
    CHECK_INT(g_exit_code, 0);

    reset();
    g_ppid = DUNEOS_PID_BOOT;
    false_then_exit_lines("exit");
    CHECK_INT(g_exited, 1);
    CHECK_INT(g_exit_code, 0);
}
#endif

#ifndef SHELL_THIN
static void test_script_ends_with_the_last_status(void)
{
    reset();
    g_ppid = DUNEOS_PID_BOOT;
    run("fx.sh");
    CHECK_INT(s_status, 1);
    CHECK_INT(g_exited, 0);
}
#endif

int main(void)
{
    snprintf(g_root, sizeof(g_root), "%s/shexit.XXXXXX", getenv("TMPDIR") ? getenv("TMPDIR") : "/tmp");
    if (!mkdtemp(g_root)) { perror("mkdtemp"); return 2; }
    put_dir("/tmp");
    put_dir("/bin");
    put_dir("/sd");
    put_dir("/sd/bin");
    put_dir("/dev");
    put_file("/dev/null", "");
    put_file("/sd/bin/fx.sh", "false; exit\n");

#ifndef SHELL_SH
    (void)shell_feed;
    (void)shell_comp_lcp;
    (void)shell_comp_name;
    (void)shell_completions;
#else
    (void)sh_main;
#endif
#ifdef SHELL_SH
    test_sh_returns_the_last_status();
#else
    test_resident_with_a_parent();
    test_resident_without_a_parent();
#endif
#ifndef SHELL_THIN
    test_script_ends_with_the_last_status();
#endif

    nftw(g_root, rm_cb, 16, FTW_DEPTH | FTW_PHYS);
    return t_report(
#if defined(SHELL_SH)
        "test_shell_exit_sh"
#elif defined(SHELL_OLD_BUILD)
        "test_shell_exit_old"
#else
        "test_shell_exit"
#endif
        );
}
