/*
 * passwd — sets the password of root, as Linux's passwd does for the user it names. The
 * terminal is the one the shell lent through /tmp/.tty.<shell pid> (shell_tty.h); from a telnet
 * session (remote) the current password is asked first. The logic is lib/auth/auth_cli.c.
 */

#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include <duneos/bin_args.h>

#include "duneos/auth_cli.h"
#include "duneos/auth_files.h"
#include "duneos/auth_gate.h"
#include "duneos/sha512.h"
#include "../../shell_core/shell_tty.h"

#define PASSWD_USAGE   "usage: passwd [root]"
#define PASSWD_TIMEOUT 120000u
#define PASSWD_USER    "root"

extern int usleep(unsigned int useconds);
extern int getentropy(void *buf, size_t len);

typedef struct { int in, out, remote; } tty_t;

static char s_text[SHADOW_FILE_MAX + 1];
static char s_new[SHADOW_FILE_MAX + 1];

static int io_rd(void *ctx, uint8_t *c)
{
    const tty_t *t = ctx;
    ssize_t n = read(t->in, c, 1);
    if (n == 1) return 1;
    if (n == 0) return t->remote ? -1 : 0;
    if (errno == EAGAIN || errno == EWOULDBLOCK || errno == ETIMEDOUT) {
        usleep(10000);
        return 0;
    }
    return -1;
}

static void io_wr(void *ctx, const char *s, size_t n)
{
    const tty_t *t = ctx;
    while (n > 0) {
        ssize_t w = write(t->out, s, n);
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

static int find_tty(tty_t *t)
{
    char name[32], text[24];
    if (shell_tty_name(name, sizeof(name), getppid()) != 0) return -1;
    int fd = open(name, O_RDONLY);
    if (fd < 0) return -1;
    ssize_t n = read(fd, text, sizeof(text) - 1);
    close(fd);
    if (n <= 0) return -1;
    text[n] = '\0';
    return shell_tty_parse(text, &t->in, &t->out, &t->remote);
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
        duneos_bin_err("passwd", "no arguments received \xe2\x80\x94 command not run");
        duneos_exit(1);
    }
    if (argc > 1 && argv[1][0] == '-') {
        if (argv[1][1] == 'd' && !argv[1][2])
            duneos_bin_err("passwd", "-d is not supported: it would leave the account with no password");
        else
            duneos_bin_badopt("passwd", argv[1][1] ? argv[1][1] : '-', PASSWD_USAGE);
        duneos_exit(1);
    }
    if (argc > 2 || (argc == 2 && strcmp(argv[1], PASSWD_USER) != 0)) {
        duneos_bin_err("passwd", "only the user root exists");
        duneos_exit(1);
    }

    tty_t tty;
    if (find_tty(&tty) != 0) {
        duneos_bin_err("passwd", "no terminal: run it from a shell");
        duneos_exit(1);
    }

    size_t len = 0;
    int lrc = auth_shadow_load("", s_text, sizeof(s_text), &len);
    if (lrc == -ENOENT) {
        len = 0;
    } else if (lrc != 0) {
        duneos_bin_err("passwd", "cannot read the password file");
        duneos_exit(1);
    }

    uint8_t salt[SHA512CRYPT_SALT_MAX];
    if (getentropy(salt, sizeof(salt)) != 0) {
        duneos_bin_err("passwd", "no random source for the salt");
        duneos_exit(1);
    }

    auth_io_t io = { io_rd, io_wr, io_now, io_pause, &tty };
    char hash[SHADOW_HASH_MAX];
    int rc = auth_passwd_read(&io, tty.remote, s_text, len, PASSWD_USER, salt, hash, PASSWD_TIMEOUT);
    if (rc == 0) {
        time_t now = time(NULL);
        long days = now > 1700000000 ? (long)(now / 86400) : -1;
        int n = shadow_set(s_text, len, PASSWD_USER, hash, days, s_new, sizeof(s_new));
        rc = n < 0 ? 1 : auth_shadow_store("", s_new, (size_t)n) == 0 ? 0 : 1;
        if (rc == 0) io_wr(&tty, "password updated\r\n", 18);
        else duneos_bin_err("passwd", "cannot write the password file");
    }
    memset(hash, 0, sizeof(hash));
    memset(s_text, 0, sizeof(s_text));
    memset(s_new, 0, sizeof(s_new));
    duneos_exit(rc);
}
