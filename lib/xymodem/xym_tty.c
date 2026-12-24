#include "duneos/xym_tty.h"

#include <errno.h>
#include <fcntl.h>
#include <unistd.h>

extern int usleep(unsigned int useconds);

int xym_tty_open(xym_tty_t *t, const char *device)
{
    if (!device || !*device) return -ENOTTY;
    t->fd = open(device, O_RDWR);
    if (t->fd < 0) return -errno;
    if (tcgetattr(t->fd, &t->saved) != 0) {
        int err = errno ? errno : ENOTTY;
        close(t->fd);
        t->fd = -1;
        return -err;
    }

    struct termios raw = t->saved;
    cfmakeraw(&raw);
    raw.c_cc[VMIN] = 0;
    raw.c_cc[VTIME] = 1;
    if (tcsetattr(t->fd, TCSANOW, &raw) != 0) {
        int err = errno ? errno : EIO;
        close(t->fd);
        t->fd = -1;
        return -err;
    }
    usleep(XYM_TTY_SETTLE_US);
    tcflush(t->fd, TCIFLUSH);
    return 0;
}

void xym_tty_close(xym_tty_t *t)
{
    if (t->fd < 0) return;
    tcsetattr(t->fd, TCSANOW, &t->saved);
    close(t->fd);
    t->fd = -1;
}

static int tty_read(void *ctx, uint8_t *buf, int n, uint32_t timeout_ms)
{
    xym_tty_t *t = ctx;
    uint32_t waited = 0;
    for (;;) {
        int got = (int)read(t->fd, buf, (size_t)n);
        if (got > 0) return got;
        if (got < 0) return -1;
        waited += 100;
        if (waited >= timeout_ms) return 0;
    }
}

static int tty_write(void *ctx, const uint8_t *buf, int n)
{
    xym_tty_t *t = ctx;
    int done = 0;
    while (done < n) {
        int w = (int)write(t->fd, buf + done, (size_t)(n - done));
        if (w <= 0) return -1;
        done += w;
    }
    return done;
}

xym_line_t xym_tty_line(xym_tty_t *t)
{
    xym_line_t l = { .ctx = t, .read = tty_read, .write = tty_write };
    return l;
}
