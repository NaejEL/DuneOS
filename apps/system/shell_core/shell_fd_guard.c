/*
 * shell_fd_guard.c — open a path at an fd above STDERR_FILENO.
 *
 * NOT a standalone unit: shell_cmds.c includes it, and so does
 * tests/host/test_shell_fd_guard.c with open/close stubbed.
 *
 * ESP-IDF fds are global and open() returns the lowest free one, so a fd the
 * shell keeps at fd 1 is closed under it by the next captured run's
 * close(STDOUT_FILENO) — the console after a restart, or a redirection target
 * that file_sink would then write back into shellpipe (unbounded recursion).
 * dup2/fcntl(F_DUPFD) cannot move it afterwards (ENOSYS on the JTAG console,
 * no fcntl in devfs/tmpfs), hence the /dev/null placeholders. Only fd 1 is
 * ever closed that way; 0 and 2 are parked as a precaution, so a captured
 * app's stdin/stderr never alias a shell fd.
 */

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

    while (nh > 0) close(hold[--nh]);
    return fd;
}
