/*
 * SERIAL-RX-01 AC5: a serial shell (SHELL_TTY) watches its console for Ctrl-C only while ISIG is
 * set. The shipped shell_core.c runs a stub child against a pipe standing for the console and a
 * fake line (tcgetattr/tcsetattr over one struct).
 */
#define _GNU_SOURCE
#define SHELL_FULL 1
#define SHELL_TTY "/dev/uart0"
#include <fcntl.h>
#include <ftw.h>
#include <stdio.h>
#include <sys/stat.h>
#include <termios.h>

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

static struct termios g_line;
static int g_read_hook;            /* 1: the first read of the console changes the line, as a killed receiver leaves it */

static int fake_tcgetattr(int fd, struct termios *t)
{
    (void)fd;
    *t = g_line;
    return 0;
}

static int fake_tcsetattr(int fd, int how, const struct termios *t)
{
    (void)fd; (void)how;
    g_line = *t;
    return 0;
}

#define tcgetattr(fd, t)        fake_tcgetattr(fd, t)
#define tcsetattr(fd, how, t)   fake_tcsetattr(fd, how, t)

static ssize_t console_write(int fd, const void *b, size_t n)
{
    if (fd != CONSOLE_FD) return (write)(fd, b, n);
    return (ssize_t)n;
}
#define write(f, b, n) console_write(f, b, n)

static ssize_t hooked_read(int fd, void *b, size_t n)
{
    if (g_read_hook) {
        g_read_hook = 0;
        g_line.c_lflag &= ~(tcflag_t)ISIG;
        g_line.c_cflag = (g_line.c_cflag & ~(tcflag_t)CBAUD) | B460800;
        g_line.c_ospeed = 460800;
    }
    return t_read(fd, b, n);
}
#undef read
#define read(f, b, n) hooked_read(f, b, n)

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

static void sink(const char *d, int n, void *ctx) { (void)d; (void)n; (void)ctx; }

static int g_pipe[2];

static void console_reset(const char *typed, size_t n)
{
    if (g_pipe[0]) { close(g_pipe[0]); close(g_pipe[1]); }
    CHECK_INT(pipe(g_pipe), 0);
    fcntl(g_pipe[0], F_SETFL, O_NONBLOCK);
    CHECK_INT((int)(write)(g_pipe[1], typed, n), (int)n);
    s_fd_r = g_pipe[0];
    s_fd_w = CONSOLE_FD;
    shell_set_console(g_pipe[0], CONSOLE_FD);
    s_ahead.len = 0;
    ch_reset();
}

static int pending_bytes(char *out, int cap)
{
    int n = (int)(read)(g_pipe[0], out, (size_t)cap);
    return n < 0 ? 0 : n;
}

static int run_job(int ends_after)
{
    char *argv[] = { (char *)"job", NULL };
    g_job_end_after = ends_after;
    return run_app_path("job", "/bin/job.dap", 1, argv, sink, NULL);
}

static void base_line(void)
{
    memset(&g_line, 0, sizeof(g_line));
    g_line.c_cflag = B115200 | CS8 | CREAD | CLOCAL;
    g_line.c_ospeed = g_line.c_ispeed = 115200;
    g_line.c_lflag = 0;
    sh_tty_claim();
}

static void test_raw_line_is_not_read(void)
{
    base_line();
    console_reset("\x01\x02xyz\x03", 6);
    g_line.c_lflag &= ~(tcflag_t)ISIG;

    CHECK_INT(run_job(5), 0);
    CHECK_INT(g_nstops, 0);

    char left[16];
    CHECK_INT(pending_bytes(left, sizeof(left)), 6);
    CHECK(memcmp(left, "\x01\x02xyz\x03", 6) == 0);
    CHECK_INT(s_ahead.len, 0);
}

static void test_isig_keeps_ctrl_c(void)
{
    base_line();
    console_reset("\x03", 1);

    CHECK_INT(run_job(0), 130);
    CHECK_INT(g_nstops, 1);
    CHECK_INT(s_ahead.len, 0);
}

static void test_killed_command_gives_the_line_back(void)
{
    base_line();
    console_reset("\x03", 1);
    g_read_hook = 1;
    struct termios before = g_line;

    CHECK_INT(run_job(0), 130);
    CHECK_INT(g_nstops, 1);
    CHECK_INT(g_line.c_lflag, before.c_lflag);
    CHECK_INT(g_line.c_cflag, before.c_cflag);
    CHECK_INT(g_line.c_ospeed, before.c_ospeed);
}

static void test_ended_command_leaves_the_line_to_itself(void)
{
    base_line();
    console_reset("", 0);
    g_line.c_ospeed = g_line.c_ispeed = 460800;
    g_line.c_cflag = (g_line.c_cflag & ~(tcflag_t)CBAUD) | B460800;

    CHECK_INT(run_job(2), 0);
    CHECK_INT(g_line.c_ospeed, 460800);
}

static void test_a_shell_claims_isig_at_start(void)
{
    base_line();
    g_line.c_lflag = 0;
    console_reset("", 0);
    sh_tty_claim();
    CHECK((g_line.c_lflag & ISIG) != 0);
    CHECK_INT(g_line.c_ospeed, 115200);
}

int main(void)
{
    snprintf(g_root, sizeof(g_root), "%s/shtty.XXXXXX", getenv("TMPDIR") ? getenv("TMPDIR") : "/tmp");
    if (!mkdtemp(g_root)) { perror("mkdtemp"); return 2; }
    put_dir("/tmp");
    put_dir("/bin");
    put_dir("/dev");
    put_file("/dev/null");
    put_file("/bin/job.dap");

    test_raw_line_is_not_read();
    test_isig_keeps_ctrl_c();
    test_killed_command_gives_the_line_back();
    test_ended_command_leaves_the_line_to_itself();
    test_a_shell_claims_isig_at_start();

    nftw(g_root, rm_cb, 16, FTW_DEPTH | FTW_PHYS);
    return t_report("test_shell_tty");
}
