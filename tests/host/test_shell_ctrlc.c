/*
 * A Ctrl-C at every point of a line, one after the other: before it starts, between two stages, two
 * commands, two passes of a loop, in a function, a script, a substitution, while a program is loaded.
 * The shipped shell runs against the stub kernel of shell_stubs.c, where the key is typed at the Nth
 * call the shell makes; N goes from 0 to the end of the line, so no timing is involved. Four builds:
 * the serial shell with its interpreter and the line runner (ADR 087: the kernel takes the key), the
 * USB and telnet shell (CTRLC_POLL: the shell looks at its console) and /bin/sh (SHELL_SH: a program
 * like another, the key asks it to stop and it ends at its next safe point).
 */
#define _GNU_SOURCE
#if defined(CTRLC_THIN)
#define SHELL_THIN 1
#elif !defined(SHELL_SH)
#define SHELL_FULL 1
#endif
#if !defined(SHELL_SH) && !defined(CTRLC_POLL)
#define SHELL_TTY "/dev/uart0"
#endif
#include <fcntl.h>
#include <ftw.h>
#include <setjmp.h>
#include <stdio.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <sys/wait.h>
#include <termios.h>

#ifndef SHELL_SH
#define SHELL_JOBS_ONE_STAGE
#endif

#include "duneos/child_table.h"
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

#ifndef SHELL_SH
#define sh_out           stub_sh_out
#define sh_outln         stub_sh_outln
#define sh_write         stub_sh_write
#define sh_poll_ctrl_c   stub_sh_poll_ctrl_c
#endif
#include "shell_stubs.h"
#ifndef SHELL_SH
#undef sh_out
#undef sh_outln
#undef sh_write
#undef sh_poll_ctrl_c
#endif

/* A second passes at every look at the clock. */
static int fake_clock(struct timeval *tv)
{
    static long s;
    tv->tv_sec = ++s;
    tv->tv_usec = 0;
    return 0;
}
#define gettimeofday(tv, tz) fake_clock(tv)


#ifdef SHELL_SH
static char s_cwd[256] = "/";
static jmp_buf s_sh_end;
static int     s_sh_stop;

#define usleep(n)                  t_usleep(n)
#define duneos_child_wait_err(...) t_wait_err(__VA_ARGS__)
#include "shell_cmds.c"
#undef duneos_child_wait_err

extern int duneos_child_wait_err(int, int *, duneos_shell_sink_fn, void *, duneos_shell_sink_fn, void *, uint32_t);

int t_usleep(unsigned int us)
{
    (void)us;
    key_event();
    if (s_sh_stop) longjmp(s_sh_end, 1);
    return 0;
}

int t_wait_err(int pid, int *code, duneos_shell_sink_fn sink, void *ctx,
               duneos_shell_sink_fn esink, void *ectx, uint32_t ms)
{
    int rc = duneos_child_wait_err(pid, code, sink, ctx, esink, ectx, ms);
    if (rc == -ETIMEDOUT && ms && s_sh_stop) longjmp(s_sh_end, 1);
    return rc;
}

static void key_for_sh(void)
{
    s_sh_stop = 1;
    key_stop_foreground();
}
#else
#define CONSOLE_FD 9
static char g_con[65536];
static int  g_con_len;
static int  s_line[2];    /* the console's input: CTRLC_POLL reads it */

static ssize_t console_write(int fd, const void *b, size_t n)
{
    if (fd != CONSOLE_FD) return (write)(fd, b, n);
    if (g_con_len + n < sizeof(g_con)) {
        memcpy(g_con + g_con_len, b, n);
        g_con_len += (int)n;
    }
    return (ssize_t)n;
}
#define write(f, b, n) console_write(f, b, n)
#include "shell_core.c"
#undef write

static void key_on_the_line(void)
{
    if (write(s_line[1], "\x03", 1) != 1) abort();
}
#endif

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

static int count_from(const char *hay, int from, int len, const char *needle)
{
    int n = 0, k = (int)strlen(needle);
    for (int i = from; i + k <= len; i++) n += memcmp(hay + i, needle, (size_t)k) == 0;
    return n;
}

enum { SAID_FAILED = 1, SAID_NO_KEY = 2 };

#define LAST_EVENT 40     /* past the last program of every line below; a line that never ends goes on alike */

/* `line` with the key typed at event `at` (0: before it starts). In a process of its own: a line
 * that never ends is ended by the alarm, and the shell of the next case is fresh. */
static int one(const char *line, int at, int reader)
{
#ifdef SHELL_SH
    const char *con = g_out;
    const int  *con_len = &g_out_len;
#else
    const char *con = g_con;
    const int  *con_len = &g_con_len;
    if (pipe(s_line)) return SAID_FAILED;
    fcntl(s_line[0], F_SETFL, O_NONBLOCK);
    s_fd_r = s_line[0];
    s_fd_w = CONSOLE_FD;
    shell_set_console(s_line[0], CONSOLE_FD);
#endif
    char buf[256];
    ch_reset();
    snprintf(buf, sizeof(buf), "job bg &");
    exec_line(buf);
    int bg = g_spawn_log[0];

    snprintf(buf, sizeof(buf), "%s", line);
    g_sh_hang = 1;
    g_key_outlen = con_len;
#if defined(SHELL_SH)
    g_key_hook = key_for_sh;
#elif defined(CTRLC_POLL)
    g_key_hook = key_on_the_line;
#endif
    g_key_reader = reader;
    g_key_at = at ? at : 1;
    if (!at) key_event();

#ifdef SHELL_SH
    int ended = setjmp(s_sh_end);
    if (!ended) exec_line(buf);
    if (!g_key_typed) return SAID_NO_KEY;
    if (strstr(line, "while")) CHECK_INT(ended, 1);     /* a safe point, not the forced end */
#else
    exec_line(buf);
    if (!g_key_typed) return SAID_NO_KEY;
#ifdef CTRLC_POLL
    char left;
    int  waiting = read(s_line[0], &left, 1) == 1;
#else
    int waiting = g_key;
#endif
    if (!waiting) {                 /* else the line had ended: the prompt reads the key */
        CHECK_INT(s_sigint, 1);
        CHECK_INT(s_status, 130);
        CHECK_INT(count_from(con, 0, *con_len, "^C"), 1);
    }
    int fg = 0;
    for (int i = 0; i < MAX_CH; i++) fg += g_ch[i].used && !g_ch[i].bg;
    CHECK_INT(fg, 0);
#endif
    CHECK_INT(g_stuck, 0);
#ifndef CTRLC_POLL                  /* there a command that ends within one wait hides the key until the next look */
    CHECK(g_spawns - g_key_spawns <= 1);                      /* the one that was being started */
    CHECK_INT(count_from(con, g_key_out, *con_len, "zz"), 0);
#endif
    const ch_t *job = ch_find(bg);
    CHECK(job && !job->ended);
    return t_fail ? SAID_FAILED : 0;
}

static void sweep(const char *line)
{
#if defined(SHELL_SH) || defined(CTRLC_POLL)
    const int readers = 1;
#else
    const int readers = 2;
#endif
    for (int reader = 0; reader < readers; reader++)
        for (int at = 0, st = 0; st != SAID_NO_KEY && at < LAST_EVENT; at++) {
            fflush(NULL);
            pid_t pid = fork();
            if (pid == 0) {
                t_fail = 0;             /* what this case finds, not the ones before it */
                alarm(10);
                _exit(one(line, at, reader));
            }
            int w = 0;
            waitpid(pid, &w, 0);
            st = WIFEXITED(w) ? WEXITSTATUS(w) : SAID_FAILED;
            t_run++;
            if (st == SAID_NO_KEY || st == 0) continue;
            t_fail++;
            fprintf(stderr, "  FAIL `%s`, the key at event %d%s%s\n", line, at,
                    reader ? ", read by the program" : "", WIFEXITED(w) ? "" : ": never ended");
            break;                      /* the next points of the line mostly say the same */
        }
}

int main(void)
{
    snprintf(g_root, sizeof(g_root), "%s/shctrlc.XXXXXX", getenv("TMPDIR") ? getenv("TMPDIR") : "/tmp");
    if (!mkdtemp(g_root)) { perror("mkdtemp"); return 2; }
    setenv("PATH", "/bin", 1);
    put_dir("/tmp");
    put_dir("/bin");
    put_dir("/dev");
    put_file("/dev/null", "");
    put_file("/bin/job.dap", "");
    put_file("/bin/ext.dap", "");
    put_file("/bin/sh.dap", "");
    put_file("/bin/s.sh", "ext\njob\necho zz\n");

    /* `job` runs until it is stopped, `ext` has ended by the time the shell looks. */
    static const char *const lines[] = {
        "true", "ext", "job", "job 2> /tmp/e",
        "job | ext", "job | job", "ext | job", "job | job | ext", "echo a | job",
        "ext; echo zz", "ext; ext; ext; echo zz", "ext && job; echo zz", "job || echo zz",
        "echo a > /tmp/a; echo zz",
        "while ext; do ext; done", "while true; do true; done", "while true; do ext; echo zz; done",
        "for i in 1 2 3; do ext; echo zz; done",
        "f() { ext; job; }; f; echo zz",
        "s.sh; echo zz", "source /bin/s.sh; echo zz",
        "x=$(ext); echo zz", "job x$(job)", "job | ext x$(job)",
        "case $(ext) in *) job;; esac; echo zz", "case a in $(job)) ext;; *) echo zz;; esac",
        "if ext; then job; elif ext; then ext; else echo zz; fi",
#ifndef SHELL_SH
        "wait", "wait; echo zz",
#endif
    };
    for (unsigned i = 0; i < sizeof(lines) / sizeof(lines[0]) && t_fail < 4; i++) sweep(lines[i]);

    nftw(g_root, rm_cb, 16, FTW_DEPTH | FTW_PHYS);
#if defined(SHELL_SH)
    return t_report("test_shell_ctrlc_sh");
#elif defined(CTRLC_POLL)
    return t_report("test_shell_ctrlc_poll");
#elif defined(CTRLC_THIN)
    return t_report("test_shell_ctrlc_thin");
#else
    return t_report("test_shell_ctrlc");
#endif
}
