/*
 * LINUX-01: the shell's BusyBox/POSIX conventions, against the SHIPPED shell_cmds.c
 * (#included) in each of its three builds — -DTHIN_RUNNER (the line runner of a board
 * with PSRAM), -DFULL_RUNNER (the resident interpreter of a board without) and the
 * default (`sh`) — with the stand-ins of shell_stubs.c for the console, the sandbox
 * filesystem and the child calls. A stub child "ext" prints its arguments on fd 1
 * and g_ext_err on fd 2.
 */
#define _GNU_SOURCE
#if defined(THIN_RUNNER)
#define SHELL_THIN 1
#elif defined(FULL_RUNNER)
#define SHELL_FULL 1
#else
#define SHELL_SH 1
#endif
#include <stdio.h>

#include "duneos/glob.h"
#include "duneos/tmpfs_store.h"
#include "shell_bg.h"
#include "shell_complete.h"
#include "shell_exec_args.h"
#ifdef SHELL_SH
#include "shell_jobs.h"
#else
#include "shell_handoff.h"
#endif
#include "shell_redir_policy.h"
#include "shell_run_path.h"
#include "shell_script.h"
#include "shell_wait.h"
#include "tassert.h"
#include "shell_stubs.h"

static char s_cwd[256] = "/";

#include "shell_cmds.c"

/* ----- helpers ------------------------------------------------------------- */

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

static int exists(const char *path)
{
    char b[512];
    struct stat st;
    return stat(real(path, b, sizeof(b)), &st) == 0;
}

static void reset(void)
{
#ifdef SHELL_FULL
    while (s_funcs) func_unlink(s_funcs);
    s_loop_ctl = LOOP_NONE;
#endif
#ifdef SHELL_SH
    s_prompt_mode = 1;
    s_cmds_run = s_funcs_def = 0;
    s_state_out[0] = '\0';
#endif
    free(s_vars);
    s_vars = NULL;
    s_nvars = 0;
    s_status = 0;
    unsetenv("LX_EXPORTED");
    unsetenv("LX_PLAIN");
    unsetenv("PATH");
    unsetenv("HOME");
    shell_env_init();
    shell_stubs_reset();
    snprintf(s_cwd, sizeof(s_cwd), "/");
}

static const char *run(const char *text)
{
    char *buf = malloc(strlen(text) + 1);
    strcpy(buf, text);
    g_out_len = 0;
    g_out[0] = '\0';
    g_errlog.len = 0;
    g_errlog.buf[0] = '\0';
    exec_line(buf);
    free(buf);
    return g_out;
}

/* ----- tests --------------------------------------------------------------- */

static void test_echo(void)
{
    reset();
    CHECK_STR(run("echo -n a"), "a");
    CHECK_STR(run("echo -e 'a\\tb'"), "a\tb\n");
    CHECK_STR(run("echo -ne 'x\\n'"), "x\n");
    CHECK_STR(run("echo -en 'x\\n'"), "x\n");
    CHECK_STR(run("echo -E 'a\\tb'"), "a\\tb\n");
    CHECK_STR(run("echo -q a"), "-q a\n");
    CHECK_STR(run("echo -- a"), "-- a\n");
    CHECK_STR(run("echo -n a; echo b"), "ab\n");
    CHECK_STR(run("echo -e 'a\\cb'"), "a");
    CHECK_STR(run("echo -e 'a\\0101b\\\\'"), "aAb\\\n");
    CHECK_STR(run("echo -n"), "");
    CHECK_STR(run("echo a  b"), "a b\n");
}

static void test_redirections(void)
{
    reset();
    g_ext_err[0] = '\0';
    snprintf(g_ext_err, sizeof(g_ext_err), "boom\n");

    run("ext x 2>/tmp/e");
    CHECK_STR(slurp("/tmp/e"), "boom\n");
    CHECK_STR(g_out, "x\n");
    CHECK_INT(g_argc, 2);
    CHECK_STR(g_argv[0], "ext");
    CHECK_STR(g_argv[1], "x");

    snprintf(g_ext_err, sizeof(g_ext_err), "boom\n");
    run("ext x >/tmp/o 2>&1");
    CHECK_STR(slurp("/tmp/o"), "x\nboom\n");
    CHECK_STR(g_out, "");

    snprintf(g_ext_err, sizeof(g_ext_err), "boom\n");
    run("ext x 2>&1 >/tmp/o");
    CHECK_STR(slurp("/tmp/o"), "x\n");
    CHECK_STR(g_out, "boom\n");

    put_file("/tmp/e", "old\n");
    snprintf(g_ext_err, sizeof(g_ext_err), "boom\n");
    run("ext x 2>>/tmp/e");
    CHECK_STR(slurp("/tmp/e"), "old\nboom\n");

    snprintf(g_ext_err, sizeof(g_ext_err), "boom\n");
    run("ext x 2>/dev/null");
    CHECK_STR(g_out, "x\n");

    snprintf(g_ext_err, sizeof(g_ext_err), "boom\n");
    run("ext x 1>/tmp/o");
    CHECK_STR(slurp("/tmp/o"), "x\n");
    CHECK_STR(g_out, "boom\n");

    run("ext x 1>>/tmp/o");
    CHECK_STR(slurp("/tmp/o"), "x\nx\n");

    snprintf(g_ext_err, sizeof(g_ext_err), "boom\n");
    run("ext 2 >/tmp/o");
    CHECK_STR(slurp("/tmp/o"), "2\n");
    CHECK_INT(g_argc, 2);

    put_file("/tmp/in", "z\n");
    run("ext x 0</tmp/in");
    CHECK_INT(s_status, 0);

    g_spawns = 0;
    run("ext x 3>/tmp/n");
    CHECK_INT(g_spawns, 0);
    CHECK_INT(s_status, 2);
    CHECK(strstr(g_out, "shell: unsupported redirection '3>'") != NULL);
    CHECK(!exists("/tmp/n"));

    run("ext x 2>&3");
    CHECK_INT(g_spawns, 0);
    CHECK_INT(s_status, 2);
    CHECK(strstr(g_out, "shell: unsupported redirection") != NULL);

    run("ext x 1>&2");
    CHECK_INT(g_spawns, 0);
    CHECK_INT(s_status, 2);

    run("ext x 3<in");
    CHECK_INT(g_spawns, 0);
    CHECK_INT(s_status, 2);
    CHECK(!exists("/&1"));
    CHECK(!exists("/tmp/&1"));

    run("echo ok; ext x 3>/tmp/n");
    CHECK(strstr(g_out, "ok\n") != NULL);

#ifdef SHELL_FULL
    snprintf(g_ext_err, sizeof(g_ext_err), "boom\n");
    run("V=$(ext x 2>&1); echo [$V]");
    CHECK_STR(g_out, "[x boom]\n");
    snprintf(g_ext_err, sizeof(g_ext_err), "boom\n");
    run("V=$(ext x); echo [$V]");
    CHECK(strstr(g_out, "boom\n") != NULL);
    CHECK(strstr(g_out, "[x]\n") != NULL);
#endif
}

static void test_test_builtin(void)
{
    reset();
    run("[ a -foo b ]");
    CHECK_INT(s_status, 2);
    CHECK(strstr(g_out, "unknown operand") != NULL);
    run("test -q x");
    CHECK_INT(s_status, 2);
    run("[ ! -e /nonexistent ]");
    CHECK_INT(s_status, 0);
    run("[ -e /nonexistent ]");
    CHECK_INT(s_status, 1);
    run("[ a = a");
    CHECK_INT(s_status, 2);
    put_file("/tmp/empty", "");
    put_file("/tmp/full", "x");
    run("test -s /tmp/empty");
    CHECK_INT(s_status, 1);
    run("test -s /tmp/full");
    CHECK_INT(s_status, 0);
    run("test -r /tmp/full");
    CHECK_INT(s_status, 0);
    run("test -w /tmp/full");
    CHECK_INT(s_status, 0);
    run("test -x /tmp/full");
    CHECK_INT(s_status, 1);
    run("[ ! a = b ]");
    CHECK_INT(s_status, 0);
    run("[ a = b ]");
    CHECK_INT(s_status, 1);
    run("[ 1 -lt 2 ]");
    CHECK_INT(s_status, 0);
    run("[ a b c d ]");
    CHECK_INT(s_status, 2);
}

static void test_exit(void)
{
    reset();
#ifdef SHELL_SH
    char *argv[] = { "sh", "-c", "exit 300", NULL };
    g_exec_cwd[0] = '/';
    g_exec_cwd[1] = '\0';
    sh_main(3, argv);
    CHECK_INT(g_exit_code, 44);
    CHECK(g_exited >= 1);
#else
    g_ppid = 7;
    run("exit 3");
    CHECK_INT(g_exit_code, 3);
    CHECK(g_exited >= 1);
    shell_stubs_reset();
#ifdef SHELL_FULL
    s_loop_ctl = LOOP_NONE;   /* the stub's duneos_exit returns; the board's does not */
#endif
    g_ppid = 7;
    run("true");
    run("exit");
    CHECK_INT(g_exit_code, 0);
    CHECK(g_exited >= 1);
    shell_stubs_reset();
#ifdef SHELL_FULL
    s_loop_ctl = LOOP_NONE;
#endif
    g_ppid = 1;
    run("exit 3");
    CHECK_INT(g_exit_code, 0);
    CHECK(g_exited >= 1);
    g_ppid = 1;
#endif
}

static void test_path_and_env(void)
{
    reset();
    put_dir("/sd");
    put_dir("/sd/bin");
    put_file("/bin/foo.dap", "");
    put_file("/sd/bin/foo.dap", "");
    put_file("/sd/bin/onlysd.dap", "");

    run("foo");
    CHECK_STR(g_spawn_paths[0], "/bin/foo.dap");

    shell_stubs_reset();
    run("PATH=/sd/bin:/bin");
    run("foo");
    CHECK_STR(g_spawn_paths[0], "/sd/bin/foo.dap");

    shell_stubs_reset();
    run("PATH=/bin");
    run("onlysd");
    CHECK_INT(g_spawns, 0);
    CHECK_INT(s_status, SHELL_EXIT_NOTFOUND);
    CHECK(strstr(g_out, "command not found") != NULL);

    run("PATH=/bin:/sd/bin");
    run("onlysd");
    CHECK_INT(g_spawns, 1);
    CHECK_STR(g_spawn_paths[0], "/sd/bin/onlysd.dap");

    reset();
    run("export LX_EXPORTED=1");
    run("LX_PLAIN=2");
    run("ext");
    CHECK(strstr(g_spawn_env, "LX_EXPORTED=1\n") != NULL);
    CHECK(strstr(g_spawn_env, "LX_PLAIN") == NULL);
    CHECK_STR(run("echo $LX_EXPORTED $LX_PLAIN"), "1 2\n");
    run("unset LX_EXPORTED");
    run("ext");
    CHECK(strstr(g_spawn_env, "LX_EXPORTED") == NULL);
    CHECK_STR(run("echo [$LX_EXPORTED]"), "[]\n");

    run("LX_PLAIN=5");
    run("export LX_PLAIN");
    run("ext");
    CHECK(strstr(g_spawn_env, "LX_PLAIN=5\n") != NULL);
    run("export LX_EXPORTED=3");
    CHECK(strstr(run("env"), "LX_EXPORTED=3\n") != NULL);
    CHECK_STR(run("export 1bad=2"), "export: 1bad=2: bad variable name\n");
    CHECK_INT(s_status, 1);

    put_dir("/home");
    reset();
    run("HOME=/home");
    run("cd");
    CHECK_STR(s_cwd, "/home");
    run("cd /bin");
    run("unset HOME");
    run("cd");
    CHECK_STR(s_cwd, "/");
}

#ifdef SHELL_FULL
static void test_no_truncation(void)
{
    reset();
    char line[1024];
    int  o = snprintf(line, sizeof(line), "for i in");
    for (int w = 1; w <= 40; w++) o += snprintf(line + o, sizeof(line) - (size_t)o, " %d", w);
    snprintf(line + o, sizeof(line) - (size_t)o, "; do echo $i; done");
    run(line);
    CHECK_INT(s_status, 2);
    CHECK(strstr(g_out, "too many words (max 32)") != NULL);
    CHECK(strstr(g_out, "1\n") == NULL);

    o = snprintf(line, sizeof(line), "for i in");
    for (int w = 0; w < 30; w++) o += snprintf(line + o, sizeof(line) - (size_t)o, " abcdefghi");
    snprintf(line + o, sizeof(line) - (size_t)o, "; do echo $i; done");
    run(line);
    CHECK_INT(s_status, 2);
    CHECK(strstr(g_out, "shell: line too long") != NULL);
    CHECK(strstr(g_out, "abcdefghi") == NULL);

    run("for i in a b c; do echo $i; done");
    CHECK_STR(g_out, "a\nb\nc\n");
    CHECK_INT(s_status, 0);
}
#endif

static void test_command_words(void)
{
    reset();
    char line[512];
    int  o = snprintf(line, sizeof(line), "ext");
    for (int w = 1; w < 30; w++) o += snprintf(line + o, sizeof(line) - (size_t)o, " a%d", w);
    run(line);
    CHECK_INT(g_spawns, 0);
    CHECK_INT(s_status, 2);
    CHECK(strstr(g_out, "shell: too many words (max 22)") != NULL);

    reset();
    o = snprintf(line, sizeof(line), "ext");
    for (int w = 1; w < 22; w++) o += snprintf(line + o, sizeof(line) - (size_t)o, " a%d", w);
    run(line);
    CHECK_INT(g_spawns, 1);
    CHECK_INT(g_argc, 22);

    reset();
    put_dir("/many");
    for (int i = 0; i < 30; i++) {
        char p[32];
        snprintf(p, sizeof(p), "/many/f%02d", i);
        put_file(p, "");
    }
    run("cd /many; ext f*");
    CHECK_INT(g_spawns, 0);
    CHECK_INT(s_status, 2);
    CHECK(strstr(g_out, "too many words") != NULL);
}

static void test_stage_diagnostics_follow_its_stderr(void)
{
    reset();
    run("ext x 2>/tmp/e");
    run("nosuchcmd 2>/tmp/e");
    CHECK(strstr(g_out, "command not found") == NULL);
    CHECK(strstr(slurp("/tmp/e"), "nosuchcmd: command not found") != NULL);
    CHECK_INT(s_status, SHELL_EXIT_NOTFOUND);

    run("nosuchcmd");
    CHECK(strstr(g_out, "nosuchcmd: command not found") != NULL);

    run("test -q x 2>/tmp/e2");
    CHECK(strstr(g_out, "unknown operand") == NULL);
    CHECK(strstr(slurp("/tmp/e2"), "unknown operand") != NULL);

    run("nosuchcmd 2>/dev/null");
    CHECK_STR(g_out, "");
}

static void test_exported_variable_reassigned_and_defaults(void)
{
    reset();
    CHECK_STR(run("echo $PATH $HOME"), "/bin:/sd/bin:/sd/apps /\n");
    run("export LX_EXPORTED=1");
    run("LX_EXPORTED=2");
    run("ext");
    CHECK(strstr(g_spawn_env, "LX_EXPORTED=2\n") != NULL);
    CHECK_STR(run("echo $LX_EXPORTED"), "2\n");
}

#if defined(SHELL_FULL) || defined(SHELL_SH)
static void test_function_stage_inherits_stderr_plan(void)
{
    reset();
    snprintf(g_ext_err, sizeof(g_ext_err), "boom\n");
    run("f() { ext x; ext y; }; f 2>/tmp/e");
    CHECK_STR(slurp("/tmp/e"), "boom\nboom\n");
    CHECK_STR(g_out, "x\ny\n");
}
#endif

#ifdef SHELL_SH
static void test_sh_stderr_is_its_own_stream(void)
{
    reset();
    snprintf(g_ext_err, sizeof(g_ext_err), "boom\n");
    run("nosuchcmd");
    CHECK(strstr(g_errlog.buf, "nosuchcmd: command not found") != NULL);

    run("echo hi");
    CHECK_STR(g_out, "hi\n");
    CHECK_STR(g_errlog.buf, "");

    run("ext x");
    CHECK_STR(g_errlog.buf, "boom\n");

    run("test -q x");
    CHECK(strstr(g_errlog.buf, "unknown operand") != NULL);
    run("env");
    CHECK_STR(g_errlog.buf, "");
}
#endif

int main(void)
{
    snprintf(g_root, sizeof(g_root), "%s/lx01.XXXXXX", getenv("TMPDIR") ? getenv("TMPDIR") : "/tmp");
    if (!mkdtemp(g_root)) { perror("mkdtemp"); return 2; }
    put_dir("/tmp");
    put_dir("/bin");
    put_dir("/dev");
    put_file("/dev/null", "");
    put_file("/bin/ext.dap", "");

#ifndef SHELL_SH
    (void)shell_feed; (void)shell_completions; (void)shell_comp_lcp; (void)shell_comp_name;
#endif
    test_echo();
    test_redirections();
    test_test_builtin();
    test_exit();
    test_path_and_env();
#ifdef SHELL_FULL
    test_no_truncation();
#endif
    test_command_words();
    test_stage_diagnostics_follow_its_stderr();
    test_exported_variable_reassigned_and_defaults();
#if defined(SHELL_FULL) || defined(SHELL_SH)
    test_function_stage_inherits_stderr_plan();
#endif
#ifdef SHELL_SH
    test_sh_stderr_is_its_own_stream();
#endif

    char cmd[300];
    snprintf(cmd, sizeof(cmd), "rm -rf '%s'", g_root);
    if (system(cmd) != 0) fprintf(stderr, "could not remove %s\n", g_root);
    return t_report("test_shell_linux01");
}
