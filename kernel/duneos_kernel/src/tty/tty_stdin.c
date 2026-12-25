#include "duneos/tty_stdin.h"

#include "duneos/tty.h"

#include <errno.h>
#include <fcntl.h>
#include <stdint.h>

static void fail(int err, int *rc)
{
    errno = err;
    *rc   = -1;
}

bool duneos_tty_stdin_read(void *buf, size_t n, ssize_t *rc)
{
    duneos_tty_t *t = duneos_console_tty();
    switch (duneos_tty_stdin_route(t)) {
    case DUNEOS_TTY_STDIN_PLAIN:
        return false;
    case DUNEOS_TTY_STDIN_EOF:
        *rc = 0;
        return true;
    case DUNEOS_TTY_STDIN_TERM:
        break;
    }
    int r = duneos_tty_read_stdin(t, buf, n, t->host->stdin_nonblock(-1));
    if (r < 0) {
        errno = -r;
        *rc   = -1;
    } else {
        *rc = r;
    }
    return true;
}

/* A redirection wins: fd 0 of a child whose stdin is a pipe or a file is that, not the terminal. */
static bool redirected(const duneos_tty_t *t)
{
    return t->host->stdin_redirected && t->host->stdin_redirected();
}

bool duneos_tty_stdin_fcntl(int cmd, int arg, int *rc)
{
    duneos_tty_t *t = duneos_console_tty();
    if (cmd != F_GETFL && cmd != F_SETFL) return false;
    if (duneos_tty_stdin_route(t) != DUNEOS_TTY_STDIN_TERM || redirected(t)) return false;
    if (cmd == F_SETFL) (void)t->host->stdin_nonblock((arg & O_NONBLOCK) != 0);
    *rc = cmd == F_SETFL ? 0 : (O_RDWR | (t->host->stdin_nonblock(-1) ? O_NONBLOCK : 0));
    return true;
}

bool duneos_tty_stdin_ioctl(int cmd, void *arg, int *rc)
{
    duneos_tty_t *t = duneos_console_tty();
    if (duneos_tty_stdin_route(t) != DUNEOS_TTY_STDIN_TERM || redirected(t)) return false;
    int r = duneos_tty_ioctl(t, cmd, arg);
    if (r < 0) fail(-r, rc);
    else       *rc = r;
    return true;
}

static uint32_t timeval_ms(const struct timeval *tv)
{
    if (!tv) return UINT32_MAX;
    int64_t ms = (int64_t)tv->tv_sec * 1000 + tv->tv_usec / 1000;
    return ms < 0 ? 0 : ms > (int64_t)UINT32_MAX ? UINT32_MAX : (uint32_t)ms;
}

/* Only a set that holds fd 0 alone is served; anything wider is the file descriptor table's. */
bool duneos_tty_stdin_select(int nfds, fd_set *r, fd_set *w, fd_set *e, struct timeval *tv, int *rc)
{
    duneos_tty_t *t = duneos_console_tty();
    if (nfds < 1 || !r || !FD_ISSET(0, r)) return false;
    for (int fd = 1; fd < nfds; fd++)
        if (FD_ISSET(fd, r) || (w && FD_ISSET(fd, w)) || (e && FD_ISSET(fd, e))) return false;
    duneos_tty_stdin_t route = duneos_tty_stdin_route(t);
    if (route == DUNEOS_TTY_STDIN_PLAIN || redirected(t)) return false;

    int up = route == DUNEOS_TTY_STDIN_EOF ? 1 : duneos_tty_wait_stdin(t, timeval_ms(tv));
    if (up < 0) {
        fail(-up, rc);
        return true;
    }
    if (w) FD_ZERO(w);
    if (e) FD_ZERO(e);
    if (!up) FD_ZERO(r);
    *rc = up ? 1 : 0;
    return true;
}
