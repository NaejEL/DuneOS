/*
 * /bin/sh under a parent that is not a local shell: the shipped shell_cmds.c built as sh
 * with the restricted hook of sh_rights.h. One case per place sh opens a path on its own
 * authority (redirection target, script, hand-off state read and write), and the names
 * `sh -p` accepts, so that removing any one call turns a case red.
 */
#define _GNU_SOURCE
#define SHELL_SH 1
#include <stdio.h>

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

#include "sh_rights.h"
#define SH_OPEN_REFUSED(path, flags) sh_open_refused(path, flags)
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

static int exists(const char *path)
{
    struct stat st;
    return stat(path, &st) == 0;
}

static void drop(const char *path)
{
    unlink(path);
}

static void reset(void)
{
    s_nvars = 0;
    s_status = 0;
    s_prompt_mode = 1;
    s_cmds_run = s_funcs_def = 0;
    s_state_out[0] = '\0';
    while (s_funcs) func_unlink(s_funcs);
    s_loop_ctl = LOOP_NONE;
    g_ext_status = 0;
    g_out_len = 0;
    g_out[0] = '\0';
    g_argc = 0;
    g_exited = 0;
    g_efault = 0;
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

static void test_redirection_target(void)
{
    reset();
    s_sh_local = 0;
    CHECK(strstr(run("echo x > /dev/dsp"), "shell: /dev/dsp: Permission denied") != NULL);
    CHECK_INT(s_status, 1);
    CHECK(!exists("/dev/dsp"));
    CHECK(strstr(run("for i in 1; do echo x > /dev/dsp; done"), "Permission denied") != NULL);
    CHECK(!exists("/dev/dsp"));
    CHECK(strstr(run("echo x > /tmp/ok"), "Permission denied") == NULL);
    CHECK(exists("/tmp/ok"));

    s_sh_local = 1;
    CHECK(strstr(run("for i in 1; do echo x > /dev/dsp; done"), "Permission denied") == NULL);
    CHECK(exists("/dev/dsp"));
    drop("/dev/dsp");
}

static void test_script(void)
{
    reset();
    put_file("/dev/gpiochip0", "echo ran\n");
    s_sh_local = 0;
    CHECK(strstr(run("source /dev/gpiochip0"), "Permission denied") != NULL);
    s_sh_local = 1;
    CHECK(strstr(run("source /dev/gpiochip0"), "ran") != NULL);
}

static void test_state_files(void)
{
    char text[64];
    reset();
    s_sh_local = 0;
    CHECK_INT(state_write("/dev/dsp", "x"), -EACCES);
    CHECK(!exists("/dev/dsp"));
    put_file("/dev/state", "0\n0\n/\n0\nhi");
    CHECK_INT(state_read("/dev/state", text, sizeof(text)), -EACCES);
    CHECK_INT(state_write("/tmp/.sh_in.7", "echo hi"), 0);
    CHECK_INT(state_read("/tmp/.sh_in.7", text, sizeof(text)), 0);
    CHECK_STR(text, "echo hi");
    s_sh_local = 1;
    CHECK_INT(state_write("/dev/dsp", "x"), 0);
    CHECK(exists("/dev/dsp"));
}

static void test_sh_p_names(void)
{
    char *bad1[] = { "sh", "-p", "/dev/dsp", "/tmp/.sh_out.1" };
    char *bad2[] = { "sh", "-p", "/tmp/.sh_in.1", "/dev/dsp" };
    char *bad3[] = { "sh", "-p", "/tmp/.sh_in.1/../../dev/dsp", "/tmp/.sh_out.1" };
    char *bad4[] = { "sh", "-p", "/tmp/.sh_in.", "/tmp/.sh_out.1" };
    char *bad5[] = { "sh", "-p", "/tmp/.sh_in.12345678901234567890", "/tmp/.sh_out.1" };
    char *good[] = { "sh", "-p", "/tmp/.sh_in.9", "/tmp/.sh_out.9" };
    char *all[][4] = { { bad1[0], bad1[1], bad1[2], bad1[3] }, { bad2[0], bad2[1], bad2[2], bad2[3] },
                       { bad3[0], bad3[1], bad3[2], bad3[3] }, { bad4[0], bad4[1], bad4[2], bad4[3] },
                       { bad5[0], bad5[1], bad5[2], bad5[3] } };
    reset();
    s_sh_local = 1;
    put_file("/dev/victim", "keep");
    for (int i = 0; i < 5; i++) {
        reset();
        CHECK_INT(sh_main(4, all[i]), 2);
        CHECK(strstr(g_out, "hand-off") != NULL);
    }
    CHECK(exists("/dev/victim"));
    reset();
    CHECK_INT(state_write("/tmp/.sh_in.9", "echo hi"), 0);
    CHECK_INT(sh_main(4, good), 0);
    CHECK(strstr(g_out, "hi") != NULL);
}

int main(void)
{
    snprintf(g_root, sizeof(g_root), "%s/shrest.XXXXXX", getenv("TMPDIR") ? getenv("TMPDIR") : "/tmp");
    if (!mkdtemp(g_root)) { perror("mkdtemp"); return 2; }
    put_dir("/tmp");
    put_dir("/bin");
    put_dir("/dev");
    put_file("/dev/null", "");
    (void)sh_main;
    (void)sh_parent_is_local_shell;
    test_redirection_target();
    test_script();
    test_state_files();
    test_sh_p_names();
    nftw(g_root, rm_cb, 16, FTW_DEPTH | FTW_PHYS);
    return t_report("test_sh_restricted");
}
