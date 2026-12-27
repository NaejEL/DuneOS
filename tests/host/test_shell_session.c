/*
 * SHELL-RUN-01 AC8: a telnet session whose peer closes. The shipped shell_core.c loop
 * (shell_cmds.c included as telnet_shell does, SHELL_EOF_ON_ZERO) reads a line that starts
 * a job from a socket-like fd, sees read() answer 0, and ends the session: every job of
 * the session gets TERM and is reaped, and the next session starts with an empty table.
 */
#define _GNU_SOURCE
#define SHELL_FULL 1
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

static ssize_t console_write(int fd, const void *b, size_t n)
{
    if (fd != CONSOLE_FD) return (write)(fd, b, n);
    if (s_console_len + (int)n < (int)sizeof(s_console)) {
        memcpy(s_console + s_console_len, b, n);
        s_console_len += (int)n;
        s_console[s_console_len] = '\0';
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

/* One session: `typed` arrives, then the peer closes. */
static void session(const char *typed)
{
    int p[2];
    CHECK_INT(pipe(p), 0);
    ssize_t w = (write)(p[1], typed, strlen(typed));
    CHECK_INT((int)w, (int)strlen(typed));
    close(p[1]);
    s_console_len = 0;
    s_console[0] = '\0';
    shell_run(p[0], CONSOLE_FD);
    close(p[0]);
}

static void test_a_closed_peer_ends_the_jobs_of_its_session(void)
{
    ch_reset();
    session("job a &\rjob b &\r");
    CHECK_INT(g_spawns, 2);
    CHECK_INT(g_nkills, 2);
    CHECK_INT(g_kills[0], 100);
    CHECK_INT(g_kill_sigs[0], 15);
    CHECK_INT(g_kills[1], 101);
    CHECK_INT(g_kill_sigs[1], 15);
    CHECK(s_jobs == NULL);
    CHECK_INT(s_last_bg, 0);
    CHECK_INT(ch_live(), 0);

    session("jobs\recho $!\r");
    CHECK_INT(g_nkills, 2);
    CHECK(strstr(s_console, "Running") == NULL);
    CHECK(s_jobs == NULL);
}

static void test_ctrl_c_at_the_prompt_is_a_status(void)
{
    ch_reset();
    session("true\rech\003echo st=$?\r");
    CHECK(strstr(s_console, "st=130\r\n") != NULL);
}

int main(void)
{
    snprintf(g_root, sizeof(g_root), "%s/shsess.XXXXXX", getenv("TMPDIR") ? getenv("TMPDIR") : "/tmp");
    if (!mkdtemp(g_root)) { perror("mkdtemp"); return 2; }
    put_dir("/tmp");
    put_dir("/bin");
    put_dir("/dev");
    put_file("/dev/null");
    put_file("/bin/job.dap");

    test_a_closed_peer_ends_the_jobs_of_its_session();
    test_ctrl_c_at_the_prompt_is_a_status();

    nftw(g_root, rm_cb, 16, FTW_DEPTH | FTW_PHYS);
    return t_report("test_shell_session");
}
