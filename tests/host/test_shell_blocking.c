/*
 * SHELL-RUN-01 AC6: a console whose read() blocks (jtag_shell, g_shell's key device). The
 * shipped shell_core.c built with SHELL_CONSOLE_BLOCKS shows a job's output while no key
 * is pressed: select() has nothing for several slices, the job's bytes reach the console
 * in between, and only then does input arrive. SHELL_EOF_ON_ZERO ends the session once
 * the pipe, closed by the test, answers 0.
 * g_shell's loop waits only through shell_input_wait(), which is what this test runs.
 */
#define _GNU_SOURCE
#define SHELL_FULL 1
#define SHELL_CONSOLE_BLOCKS 1
#define SHELL_EOF_ON_ZERO 1
#include <ftw.h>
#include <stdio.h>
#include <sys/stat.h>

#include "duneos/glob.h"
#include "duneos/tmpfs_store.h"
#include "shell_bg.h"
#include "shell_complete.h"
#include "shell_exec_args.h"
#include "shell_handoff.h"
#include "shell_redir_policy.h"
#include "shell_run_path.h"
#include "shell_script.h"
#include "shell_wait.h"
#include "tassert.h"

#define sh_out           stub_sh_out
#define sh_outln         stub_sh_outln
#define sh_write         stub_sh_write
#define sh_poll_ctrl_c   stub_sh_poll_ctrl_c
#include "shell_stubs.h"
#undef sh_out
#undef sh_outln
#undef sh_write
#undef sh_poll_ctrl_c

#define CONSOLE_FD 9

static char s_console[8192];
static int  s_console_len;
static int  s_select_left_at_tick = -1;

static ssize_t console_write(int fd, const void *b, size_t n)
{
    if (fd != CONSOLE_FD) return (write)(fd, b, n);
    if (s_console_len + (int)n < (int)sizeof(s_console)) {
        memcpy(s_console + s_console_len, b, n);
        s_console_len += (int)n;
        s_console[s_console_len] = '\0';
        if (s_select_left_at_tick < 0 && strstr(s_console, "tick\r\n")) s_select_left_at_tick = g_select_after;
    }
    return (ssize_t)n;
}
#define write(f, b, n) console_write(f, b, n)

#include "shell_core.c"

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

static void put_file(const char *path)
{
    char b[512];
    FILE *f = fopen(real(path, b, sizeof(b)), "w");
    if (f) fclose(f);
}

static void test_a_job_shows_its_output_while_no_key_is_pressed(void)
{
    int p[2];
    const char *typed = "job &\r";
    ch_reset();
    CHECK_INT(pipe(p), 0);
    CHECK_INT((int)(write)(p[1], typed, strlen(typed)), (int)strlen(typed));
    close(p[1]);

    memcpy(g_job_out, "tick\n", 5);
    g_job_outlen = 5;
    g_select_after = 4;
    s_console_len = 0;
    s_console[0] = '\0';
    shell_run(p[0], CONSOLE_FD);
    close(p[0]);

    CHECK(s_console_len > 0);
    CHECK(strstr(s_console, "[1] 100\r\n") != NULL || strstr(s_console, "[1] 100\n") != NULL);
    CHECK(strstr(s_console, "tick\r\n") != NULL);
    CHECK(s_select_left_at_tick > 0);
    CHECK_INT(g_select_after, 0);
    CHECK_INT(g_nkills, 1);
    CHECK(s_jobs == NULL);
}

int main(void)
{
    snprintf(g_root, sizeof(g_root), "%s/shblock.XXXXXX", getenv("TMPDIR") ? getenv("TMPDIR") : "/tmp");
    if (!mkdtemp(g_root)) { perror("mkdtemp"); return 2; }
    put_dir("/tmp");
    put_dir("/bin");
    put_dir("/dev");
    put_file("/dev/null");
    put_file("/bin/job.dap");

    test_a_job_shows_its_output_while_no_key_is_pressed();

    nftw(g_root, rm_cb, 16, FTW_DEPTH | FTW_PHYS);
    return t_report("test_shell_blocking");
}
