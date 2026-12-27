/*
 * A shell that owns its console as a terminal (SHELL_TTY, ADR 087) reads no console byte while a
 * command runs: the kernel takes Ctrl-C and ends the shell's wait with EINTR, once, and the
 * list, loop or script that command was in ends with it. The shipped shell_core.c runs a stub
 * child against a pipe standing for the console and a fake line (the TCGETS/TCSETS/TIOCSCTTY
 * ioctls over one struct).
 */
#define _GNU_SOURCE
#ifdef TTY_THIN
#define SHELL_THIN 1
#else
#define SHELL_FULL 1
#endif
#define SHELL_TTY "/dev/uart0"
#include <fcntl.h>
#include <ftw.h>
#include <stdarg.h>
#include <stdio.h>
#include <sys/ioctl.h>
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
static int g_claims, g_claim_refused;

int ioctl(int fd, unsigned long req, ...)
{
    (void)fd;
    if (req == TIOCSCTTY) { g_claims++; return g_claim_refused ? -1 : 0; }
    va_list ap;
    va_start(ap, req);
    struct termios *t = va_arg(ap, struct termios *);
    va_end(ap);
    if (req == TCGETS) *t = g_line;
    else if (req == TCSETS) g_line = *t;
    else return -1;
    return 0;
}

static char g_con[2048];
static int  g_con_len;

static ssize_t console_write(int fd, const void *b, size_t n)
{
    if (fd != CONSOLE_FD) return (write)(fd, b, n);
    size_t room = sizeof(g_con) - 1 - (size_t)g_con_len;
    size_t k = n < room ? n : room;
    memcpy(g_con + g_con_len, b, k);
    g_con_len += (int)k;
    g_con[g_con_len] = '\0';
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

static void write_text(const char *path, const char *text)
{
    char b[512];
    FILE *f = fopen(real(path, b, sizeof(b)), "w");
    if (f) { fputs(text, f); fclose(f); }
}

static int read_text(const char *path, char *out, size_t cap)
{
    char b[512];
    FILE *f = fopen(real(path, b, sizeof(b)), "r");
    out[0] = '\0';
    if (!f) return -1;
    size_t n = fread(out, 1, cap - 1, f);
    out[n] = '\0';
    fclose(f);
    return (int)n;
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
    s_sigint = 0;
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

static int count_str(const char *hay, const char *needle)
{
    int n = 0;
    for (const char *p = hay; (p = strstr(p, needle)) != NULL; p += strlen(needle)) n++;
    return n;
}

static void test_the_shell_reads_no_console_byte(void)
{
    base_line();
    console_reset("\x01\x02xyz\x03", 6);

    CHECK_INT(run_job(5), 0);
    CHECK_INT(g_nstops, 0);

    char left[16];
    CHECK_INT(pending_bytes(left, sizeof(left)), 6);
    CHECK(memcmp(left, "\x01\x02xyz\x03", 6) == 0);
}

static void test_a_ctrl_c_ends_the_wait_once(void)
{
    base_line();
    console_reset("", 0);
    g_con_len = 0; g_con[0] = '\0';
    g_wait_intr = 2;

    CHECK_INT(run_job(0), 130);
    CHECK_INT(g_kstops, 1);
    CHECK_INT(g_nstops, 1);                 /* asked again: it may have started after the key */
    CHECK_INT(count_str(g_con, "^C"), 1);
    CHECK_INT(s_sigint, 1);
}

static void test_the_list_ends_at_the_stopped_command(void)
{
    base_line();
    console_reset("", 0);
    g_con_len = 0; g_con[0] = '\0';
    char a[] = "job ; job ; job";
    g_job_end_after = 0;
    g_wait_intr = 1;
    int before = g_spawns;
    shell_feed(&(char *){NULL}, &(int){0}, a);
    CHECK_INT(g_spawns - before, 1);
    CHECK_INT(s_status, 130);
    CHECK_INT(count_str(g_con, "^C"), 1);

#ifndef TTY_THIN
    char b[] = "for i in 1 2 3; do job; done";
    g_wait_intr = 1;
    before = g_spawns;
    shell_feed(&(char *){NULL}, &(int){0}, b);
    CHECK_INT(g_spawns - before, 1);
    CHECK_INT(s_status, 130);

    char c[] = "while true; do job; done";
    g_wait_intr = 1;
    before = g_spawns;
    shell_feed(&(char *){NULL}, &(int){0}, c);
    CHECK_INT(g_spawns - before, 1);
    CHECK_INT(s_status, 130);

    char d[] = "job && job";
    g_wait_intr = 1;
    before = g_spawns;
    shell_feed(&(char *){NULL}, &(int){0}, d);
    CHECK_INT(g_spawns - before, 1);

#endif
    char p2[] = "job | wc /tmp/.exec_args";                 /* a pipeline run stage after stage */
    g_wait_intr = 1;
    before = g_spawns;
    shell_feed(&(char *){NULL}, &(int){0}, p2);
    CHECK_INT(g_spawns - before, 1);                        /* the second stage never starts */
    CHECK_INT(s_status, 130);

    char e[] = "true";
    shell_feed(&(char *){NULL}, &(int){0}, e);
    CHECK_INT(s_sigint, 0);                 /* the next line runs again */
    CHECK_INT(s_status, 0);
}

static void test_the_next_statement_does_not_start(void)
{
    base_line();
    console_reset("", 0);
#ifndef TTY_THIN
    char a[] = "job || echo zz";
    g_wait_intr = 1;
    g_con_len = 0; g_con[0] = '\0';
    shell_feed(&(char *){NULL}, &(int){0}, a);
    CHECK_INT(count_str(g_con, "zz"), 0);
    CHECK_INT(s_status, 130);
#endif
    char b[] = "job; echo zz";
    g_wait_intr = 1;
    g_con_len = 0; g_con[0] = '\0';
    shell_feed(&(char *){NULL}, &(int){0}, b);
    CHECK_INT(count_str(g_con, "zz"), 0);
}

static void feed_interrupted(const char *line)
{
    char buf[128];
    snprintf(buf, sizeof(buf), "%s", line);
    base_line();
    console_reset("", 0);
    g_wait_intr = 1;
    g_con_len = 0; g_con[0] = '\0';
    shell_feed(&(char *){NULL}, &(int){0}, buf);
}

static void test_a_stopped_list_leaves_the_next_target_alone(void)
{
    char t[16];
#ifndef TTY_THIN
    write_text("/tmp/keep", "old");
    feed_interrupted("job || echo zz > /tmp/keep");
    CHECK(read_text("/tmp/keep", t, sizeof(t)) == 3 && strcmp(t, "old") == 0);
#endif
    write_text("/tmp/keep", "old");
    feed_interrupted("job; echo zz > /tmp/keep");
    CHECK(read_text("/tmp/keep", t, sizeof(t)) == 3 && strcmp(t, "old") == 0);
}

#ifndef TTY_THIN
static void test_a_stopped_substitution_in_a_target_opens_nothing(void)
{
    char t[16];
    write_text("/tmp/keep", "old");
    feed_interrupted("echo x > /tmp/keep$(job)");
    CHECK(read_text("/tmp/keep", t, sizeof(t)) == 3 && strcmp(t, "old") == 0);
    CHECK_INT(s_status, 130);
    write_text("/tmp/keep", "old");
    feed_interrupted("echo x 2> /tmp/keep$(job)");
    CHECK(read_text("/tmp/keep", t, sizeof(t)) == 3 && strcmp(t, "old") == 0);
    CHECK_INT(s_status, 130);
}
static void test_a_stopped_case_word_ends_at_130(void)
{
    feed_interrupted("case $(job) in *) echo zz;; esac");
    CHECK_INT(s_status, 130);
    CHECK_INT(count_str(g_con, "zz"), 0);
}
#endif

#ifndef TTY_THIN
static void test_ctrl_c_in_wait_and_in_a_stream(void)
{
    base_line();
    console_reset("", 0);
    char a[] = "job &";
    shell_feed(&(char *){NULL}, &(int){0}, a);
    char w[] = "wait";
    g_con_len = 0; g_con[0] = '\0';
    g_wait_intr = 1;
    shell_feed(&(char *){NULL}, &(int){0}, w);
    CHECK_INT(s_sigint, 1);
    CHECK_INT(count_str(g_con, "^C"), 1);

    base_line();
    console_reset("", 0);
    char p[] = "job | cat";
    g_con_len = 0; g_con[0] = '\0';
    g_wait_intr = 2;
    shell_feed(&(char *){NULL}, &(int){0}, p);
    CHECK_INT(s_sigint, 1);
    CHECK_INT(count_str(g_con, "^C"), 1);
}
#endif

static void test_a_ctrl_c_in_a_substitution_runs_nothing_after(void)
{
    base_line();
    console_reset("", 0);
    char a[] = "job x$(job)";
    g_wait_intr = 1;
    int before = g_spawns;
    shell_feed(&(char *){NULL}, &(int){0}, a);
    CHECK_INT(g_spawns - before, 1);                        /* the outer command never starts */
    CHECK_INT(s_status, 130);

    char b[] = "v=$(job)";
    g_wait_intr = 1;
    shell_feed(&(char *){NULL}, &(int){0}, b);
    CHECK_INT(s_status, 130);

    char c[] = "job > /tmp/o$(job)";
    g_wait_intr = 1;
    before = g_spawns;
    shell_feed(&(char *){NULL}, &(int){0}, c);
    CHECK_INT(g_spawns - before, 1);
    CHECK_INT(s_status, 130);
}

static void test_a_shell_claims_its_console(void)
{
    base_line();
    g_line.c_lflag = 0;
    g_line.c_iflag = 0;
    g_line.c_cc[VINTR] = 0;
    console_reset("", 0);
    g_claims = 0;
    sh_tty_claim();
    CHECK((g_line.c_lflag & ISIG) != 0);
    CHECK((g_line.c_iflag & ICRNL) != 0);
    CHECK_INT(g_line.c_cc[VINTR], 3);
    CHECK_INT(g_claims, 1);
    CHECK_INT(g_line.c_ospeed, 115200);
}

static void test_a_refused_claim_still_gives_a_prompt(void)
{
    base_line();
    g_claim_refused = 1;
    console_reset("", 0);
    sh_tty_claim();
    CHECK((g_line.c_lflag & ISIG) != 0);
    g_claim_refused = 0;
}

static void command_changes_the_line(void)
{
    g_line.c_lflag &= ~(tcflag_t)ISIG;
    g_line.c_cflag = (g_line.c_cflag & ~(tcflag_t)CBAUD) | B460800;
    g_line.c_ospeed = 460800;
}

static void test_killed_command_gives_the_line_back(void)
{
    base_line();
    console_reset("", 0);
    struct termios before = g_line;
    g_wait_intr = 2;
    g_wait_hook = command_changes_the_line;
    CHECK_INT(run_job(0), 130);
    CHECK_INT(g_line.c_lflag, before.c_lflag);
    CHECK_INT(g_line.c_cflag, before.c_cflag);
    CHECK_INT(g_line.c_ospeed, 115200);
}

static void command_sets_9600(void)
{
    g_line.c_cflag = (g_line.c_cflag & ~(tcflag_t)CBAUD) | B9600;
    g_line.c_ospeed = g_line.c_ispeed = 9600;
}

static void test_the_prompt_brings_the_speed_home(void)
{
    base_line();
    console_reset("", 0);
    tcflag_t home = g_line.c_cflag;
    command_sets_9600();
    sh_tty_home();
    CHECK_INT(g_line.c_ospeed, 115200);            /* nothing ended normally yet: the speed it was claimed at */
    CHECK_INT(g_line.c_cflag, home);

    g_wait_hook = command_changes_the_line;
    CHECK_INT(run_job(1), 0);                       /* a deliberate stty: the line the shell now keeps */
    tcflag_t kept = g_line.c_cflag;
    command_sets_9600();
    sh_tty_home();
    CHECK_INT(g_line.c_ospeed, 460800);
    CHECK_INT(g_line.c_cflag, kept);
    CHECK((g_line.c_lflag & ISIG) == 0);
}

static void test_a_command_that_ends_keeps_its_line(void)
{
    base_line();
    console_reset("", 0);
    g_wait_hook = command_changes_the_line;
    CHECK_INT(run_job(1), 0);
    CHECK_INT(g_line.c_ospeed, 460800);
    CHECK((g_line.c_lflag & ISIG) == 0);
}

int main(void)
{
    snprintf(g_root, sizeof(g_root), "%s/shtty.XXXXXX", getenv("TMPDIR") ? getenv("TMPDIR") : "/tmp");
    if (!mkdtemp(g_root)) { perror("mkdtemp"); return 2; }
#ifdef TTY_THIN
    setenv("PATH", "/bin", 1);
#endif
    put_dir("/tmp");
    put_dir("/bin");
    put_dir("/dev");
    put_file("/dev/null");
    put_file("/bin/job.dap");
    put_file("/bin/cat.dap");

    test_the_shell_reads_no_console_byte();
    test_a_ctrl_c_ends_the_wait_once();
    test_the_list_ends_at_the_stopped_command();
    test_the_next_statement_does_not_start();
    test_a_stopped_list_leaves_the_next_target_alone();
#ifndef TTY_THIN
    test_a_stopped_substitution_in_a_target_opens_nothing();
    test_a_stopped_case_word_ends_at_130();
#endif
#ifndef TTY_THIN
    test_ctrl_c_in_wait_and_in_a_stream();
#endif
#ifndef TTY_THIN
    test_a_ctrl_c_in_a_substitution_runs_nothing_after();
#endif
    test_a_shell_claims_its_console();
    test_a_refused_claim_still_gives_a_prompt();
    test_killed_command_gives_the_line_back();
    test_a_command_that_ends_keeps_its_line();
    test_the_prompt_brings_the_speed_home();

    nftw(g_root, rm_cb, 16, FTW_DEPTH | FTW_PHYS);
    return t_report("test_shell_tty");
}
