/*
 * shell_fd_guard.c — the shell's fd helpers: open above STDERR_FILENO or fail,
 * and close the console on exit.
 *
 * NOT a standalone unit: shell_cmds.c includes it, and so does
 * tests/host/test_shell_fd_guard.c with open/close stubbed.
 *
 * ESP-IDF fds are global and open() returns the lowest free one. Once a
 * command has bound fd 1 to /dev/shellpipe (SHELL-02) it stays there, so a
 * shell fd landing on 0-2 would alias a child's stdio: a redirection
 * target at fd 1 is written back into shellpipe by file_sink (dropped by
 * s_in_sink, the file stays empty), the console at fd 1 is a child's
 * stdout. Free fds among 0-2 are parked with /dev/null while the target opens;
 * when that cannot be done and the open still lands on 0-2, it is refused.
 */

#include <errno.h>
#include <fcntl.h>
#include <sys/types.h>
#include <unistd.h>

static int shell_open_above_stdio(const char *path, int flags, mode_t mode)
{
    int hold[STDERR_FILENO + 1];
    int nh = 0;
    while (nh <= STDERR_FILENO) {
        int h = open("/dev/null", O_WRONLY);
        if (h < 0) break;
        if (h > STDERR_FILENO) { close(h); break; }
        hold[nh++] = h;
    }

    int fd = open(path, flags, mode);
    int err = errno;
    if (fd >= 0 && fd <= STDERR_FILENO) {
        close(fd);
        fd = -1;
        err = EMFILE;
    }

    while (nh > 0) close(hold[--nh]);
    if (fd < 0) errno = err;
    return fd;
}

/* `exit` ends the shell inside shell_run, so the backend's own close(fd) after
 * it never runs and the supervisor would log the console as a leaked fd. */
static int s_console_r = -1;
static int s_console_w = -1;

static inline void shell_set_console(int fd_r, int fd_w)
{
    s_console_r = fd_r;
    s_console_w = fd_w;
}

static inline void shell_close_console(void)
{
    if (s_console_r > STDERR_FILENO) close(s_console_r);
    if (s_console_w > STDERR_FILENO && s_console_w != s_console_r) close(s_console_w);
    s_console_r = s_console_w = -1;
}
