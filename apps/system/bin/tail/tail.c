/*
 * tail — print the last lines of a file or of standard input, and follow with -f. The flags
 * and the search for the start of the last lines live in tail_cli.c, which the host suite
 * tests.
 */

#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

extern int usleep(unsigned int useconds);

#include <duneos/bin_args.h>

#include "tail_cli.h"
#include "tail_follow.h"

static long fd_read_at(void *ctx, uint64_t off, char *buf, size_t len)
{
    int fd = *(int *)ctx;
    if (lseek(fd, (off_t)off, SEEK_SET) < 0) return -errno;
    ssize_t n = read(fd, buf, len);
    return n < 0 ? -errno : (long)n;
}

static void copy_from(int fd)
{
    char buf[128];
    ssize_t n;
    while ((n = read(fd, buf, sizeof buf)) > 0) write(STDOUT_FILENO, buf, (size_t)n);
}

static tail_ring_t g_ring;

static void out_ring(void *ctx, const char *s, size_t n)
{
    (void)ctx;
    write(STDOUT_FILENO, s, n);
}

/* Standard input and a pseudo file (size 0, e.g. /proc) cannot seek: read to the end and
 * keep the last lines in a ring. */
static void tail_stream(int fd, long lines, const char *head, size_t head_len)
{
    tail_ring_init(&g_ring, lines);
    if (head_len) tail_ring_feed(&g_ring, head, head_len);
    char buf[128];
    ssize_t n;
    while ((n = read(fd, buf, sizeof buf)) > 0) tail_ring_feed(&g_ring, buf, (size_t)n);
    tail_ring_emit(&g_ring, out_ring, NULL);
}

static long fol_read(void *ctx, char *buf, size_t len)
{
    ssize_t n = tail_follow_read(*(int *)ctx, buf, len);
    return n > 0 ? (long)n : 0;
}

static void fol_write(void *ctx, const char *buf, size_t n)
{
    (void)ctx;
    write(STDOUT_FILENO, buf, n);
}

/* Ctrl-C reaches the program as SIGINT (the terminal's, ADR 087). */
static volatile sig_atomic_t s_interrupted;

static void on_sigint(int sig)
{
    (void)sig;
    s_interrupted = 1;
}

static int fol_stop(void *ctx)
{
    (void)ctx;
    return s_interrupted;
}

static void fol_idle(void *ctx)
{
    (void)ctx;
    usleep(100000);
}

static void follow(int fd)
{
    signal(SIGINT, on_sigint);
    fcntl(fd, F_SETFL, O_NONBLOCK);
    tail_follow_io_t io = { fol_read, fol_write, fol_stop, fol_idle, &fd };
    tail_follow(&io);
}

void app_main(void)
{
    char ab[DUNEOS_EXEC_ARGS_BUF_SIZE];
    char *argv[8]; char *cwd;
    int argc = duneos_bin_args(ab, sizeof(ab), &cwd, argv, 8);

    tail_args_t a;
    const char *bad_arg = NULL;
    int bad = tail_parse(argc, argv, &a, &bad_arg);
    if (bad == 1 && bad_arg) {
        char m[96];
        snprintf(m, sizeof m, "invalid number of lines: '%s'", bad_arg);
        duneos_bin_err("tail", m);
        duneos_exit(TAIL_EXIT_USAGE);
    }
    if (bad) {
        duneos_bin_badopt("tail", (char)bad, TAIL_USAGE);
        duneos_exit(TAIL_EXIT_USAGE);
    }

    int fd = STDIN_FILENO;
    if (!a.path) {
        const char *why = tail_stream_refusal(&a, 1);
        if (why) {
            duneos_bin_err("tail", why);
            duneos_exit(TAIL_EXIT_FAIL);
        }
        tail_stream(fd, a.lines, NULL, 0);
        return;
    }

    char path[256];
    duneos_bin_resolve(a.path, cwd, path, sizeof(path));
    fd = open(path, O_RDONLY);
    if (fd < 0) {
        char m[300];
        snprintf(m, sizeof(m), "cannot open '%s' for reading: %s", a.path, strerror(errno));
        duneos_bin_err("tail", m);
        duneos_exit(TAIL_EXIT_FAIL);
    }
    struct stat st;
    if (fstat(fd, &st) != 0) {
        duneos_bin_err("tail", strerror(errno));
        duneos_exit(TAIL_EXIT_FAIL);
    }
    if (st.st_size == 0) {
        /* An empty regular file has nothing to print whatever N is; only a pseudo file
         * that answers with text is bound by the line ring. */
        char first[128];
        ssize_t got = read(fd, first, sizeof first);
        const char *why = tail_empty_file_refusal(&a, (long)got);
        if (why) {
            duneos_bin_err("tail", why);
            duneos_exit(TAIL_EXIT_FAIL);
        }
        if (got > 0) tail_stream(fd, a.lines, first, (size_t)got);
    } else {
        tail_src_t src = { fd_read_at, &fd };
        int64_t off = tail_start(&src, (uint64_t)st.st_size, a.lines);
        if (off < 0) {
            duneos_bin_err("tail", strerror((int)-off));
            duneos_exit(TAIL_EXIT_FAIL);
        }
        lseek(fd, (off_t)off, SEEK_SET);
        copy_from(fd);
    }
    if (a.follow) follow(fd);
    close(fd);
}
