/*
 * login — the password check telnetd runs before it starts a shell (BusyBox's telnetd starts
 * /bin/login the same way). Reads standard input and writes standard output, which telnetd
 * points at the connection. Exit status 0 is a login; the other statuses carry the number of
 * wrong passwords (auth_gate.h). The logic is lib/auth/auth_cli.c, driven by tests/host.
 */

#include <errno.h>
#include <stdint.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include <duneos/bin_args.h>

#include "duneos/auth_cli.h"
#include "duneos/sha512.h"
#include "duneos/auth_files.h"
#include "duneos/auth_gate.h"

extern int usleep(unsigned int useconds);
#define LOGIN_USAGE "usage: login [USER]"

static char s_text[SHADOW_FILE_MAX + 1];

static int io_rd(void *ctx, uint8_t *c)
{
    (void)ctx;
    ssize_t n = read(STDIN_FILENO, c, 1);
    if (n == 1) return 1;
    if (n == 0) return -1;
    if (errno == EAGAIN || errno == EWOULDBLOCK || errno == ETIMEDOUT) {
        usleep(10000);
        return 0;
    }
    return -1;
}

static void io_wr(void *ctx, const char *s, size_t n)
{
    (void)ctx;
    while (n > 0) {
        ssize_t w = write(STDOUT_FILENO, s, n);
        if (w <= 0) return;
        s += w;
        n -= (size_t)w;
    }
}

static uint32_t io_now(void *ctx)
{
    (void)ctx;
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint32_t)ts.tv_sec * 1000u + (uint32_t)(ts.tv_nsec / 1000000);
}

static void io_pause(void *ctx, uint32_t ms)
{
    (void)ctx;
    usleep(ms * 1000u);
}

/* The hash runs for seconds: sleeping a tick between slices lets the idle task run. */
static void hash_yield(void)
{
    usleep(10000);
}

void app_main(void)
{
    sha512crypt_set_yield(hash_yield);
    char ab[DUNEOS_EXEC_ARGS_BUF_SIZE];
    char *argv[4];
    int argc = duneos_bin_args(ab, sizeof(ab), NULL, argv, 4);
    if (argc <= 0) {
        duneos_bin_err("login", "no arguments received \xe2\x80\x94 command not run");
        duneos_exit(1);
    }
    if (argc > 1 && argv[1][0] == '-') {
        duneos_bin_badopt("login", argv[1][1] ? argv[1][1] : '-', LOGIN_USAGE);
        duneos_exit(1);
    }
    if (argc > 2) {
        duneos_bin_err("login", LOGIN_USAGE);
        duneos_exit(1);
    }

    size_t len = 0;
    if (auth_shadow_load("", s_text, sizeof(s_text), &len) != 0) len = 0;

    auth_io_t io = { io_rd, io_wr, io_now, io_pause, NULL };
    int rc = auth_login(&io, s_text, len, argc == 2 ? argv[1] : NULL, AUTH_LOGIN_MS);
    memset(s_text, 0, sizeof(s_text));
    duneos_exit(rc);
}
