#include "duneos/tty.h"

#include <errno.h>
#include <string.h>

/* Bytes examined in one step, and steps in one look: the spinlock is held for at most
 * PUMP_STEPS x PUMP_CHUNK bytes of work, a few microseconds. */
#define PUMP_CHUNK 32
#define PUMP_STEPS 8

static bool sigs_active(const duneos_tty_t *t)
{
    return t->tio && (t->tio->c_lflag & ISIG) && t->tio->c_cc[VINTR] != 0;
}

/* One step: bytes leave the port and are examined where no other task can take one between
 * the two. Unless Ctrl-C is looked for (`sigs` and ISIG on) the line's own flow control stays:
 * the queue's room limits what is taken and no byte is lost. When it is looked for, everything is
 * taken so that a Ctrl-C is never hidden behind a full queue, and what does not fit is dropped.
 * Returns N_TTY_INTR when a Ctrl-C was among them. */
static unsigned pump(duneos_tty_t *t, bool sigs)
{
    uint8_t  chunk[PUMP_CHUNK];
    unsigned flags = 0;

    osal_critical_enter(&t->lock);
    sigs = sigs && sigs_active(t);
    for (int step = 0; t->port && step < PUMP_STEPS; step++) {
        size_t want = sizeof(chunk);
        if (!sigs) {
            size_t room = n_tty_room(&t->line);
            if (!room) break;
            if (want > room) want = room;
        }
        int got = t->port->take(t->drv, chunk, want);
        if (got <= 0) break;
        size_t used;
        flags |= n_tty_feed(&t->line, t->tio, sigs, chunk, (size_t)got, &used);
    }
    if (flags & N_TTY_INTR) t->intr = true;
    osal_critical_exit(&t->lock);
    return flags;
}

/* The port and its driver are read once, under the lock: a release by another task between a
 * test and a call must not leave a call through NULL. -ENXIO when the terminal has no port now. */
static int port_wait(duneos_tty_t *t, uint32_t ms)
{
    osal_critical_enter(&t->lock);
    const duneos_tty_port_ops_t *p = t->port;
    void *d = t->drv;
    osal_critical_exit(&t->lock);
    return p ? p->wait(d, ms) : -ENXIO;
}

static size_t queue_read(duneos_tty_t *t, void *buf, size_t n)
{
    osal_critical_enter(&t->lock);
    size_t got = n_tty_read(&t->line, buf, n);
    osal_critical_exit(&t->lock);
    return got;
}

static bool take_latch(duneos_tty_t *t)
{
    osal_critical_enter(&t->lock);
    bool was = t->intr;
    t->intr = false;
    osal_critical_exit(&t->lock);
    return was;
}

static void after_pump(duneos_tty_t *t, unsigned flags, const void *owner)
{
    if (flags & N_TTY_INTR) (void)t->host->interrupt(owner);
}

int duneos_tty_claim(duneos_tty_t *t, void *drv, const duneos_tty_port_ops_t *port,
                     struct termios *tio)
{
    const void *self = t->host->self();
    int rc = 0;

    osal_critical_enter(&t->lock);
    if (t->owner && (t->owner != self || t->drv != drv)) {
        rc = -EPERM;
    } else if (!t->owner) {
        n_tty_init(&t->line);
        t->owner = self;
        t->drv   = drv;
        t->port  = port;
        t->tio   = tio;
        t->intr  = false;
    }
    osal_critical_exit(&t->lock);
    return rc;
}

void duneos_tty_release(duneos_tty_t *t, const void *task)
{
    osal_critical_enter(&t->lock);
    if (t->owner && t->owner == task) {
        t->owner = NULL;
        t->drv   = NULL;
        t->port  = NULL;
        t->tio   = NULL;
        t->intr  = false;
        n_tty_init(&t->line);
    }
    osal_critical_exit(&t->lock);
}

bool duneos_tty_owned(const duneos_tty_t *t, const void *drv)
{
    return t->owner && t->drv == drv;
}

bool duneos_tty_caller_owns(const duneos_tty_t *t)
{
    return t->owner && t->owner == t->host->self();
}

bool duneos_tty_dev_active(const duneos_tty_t *t, const void *drv)
{
    if (!duneos_tty_owned(t, drv) || !t->tio) return false;
    return n_tty_len(&t->line) > 0 || sigs_active(t) || (t->tio->c_iflag & ICRNL);
}

void duneos_tty_flush(duneos_tty_t *t)
{
    osal_critical_enter(&t->lock);
    n_tty_flush(&t->line);
    osal_critical_exit(&t->lock);
}

int duneos_tty_read_dev(duneos_tty_t *t, void *buf, size_t n)
{
    const void *owner = t->owner;
    if (!owner || !t->port) return -ENXIO;
    if (n == 0) return 0;

    duneos_child_role_t role = t->host->role(owner);
    if (role == DUNEOS_CHILD_ROLE_JOB) return -EIO;
    const bool sigs = role != DUNEOS_CHILD_ROLE_OWNER;
    if (!sigs) (void)take_latch(t);

    for (int pass = 0;; pass++) {
        after_pump(t, pump(t, sigs), owner);
        size_t got = queue_read(t, buf, n);
        if (got) return (int)got;
        if (pass || port_wait(t, DUNEOS_TTY_SLICE_MS) <= 0) return 0;
    }
}

duneos_tty_stdin_t duneos_tty_stdin_route(const duneos_tty_t *t)
{
    const void *owner = t->owner;
    if (!owner) return DUNEOS_TTY_STDIN_PLAIN;
    switch (t->host->role(owner)) {
    case DUNEOS_CHILD_ROLE_FG:
    case DUNEOS_CHILD_ROLE_JOB:     return DUNEOS_TTY_STDIN_TERM;
    case DUNEOS_CHILD_ROLE_FOREIGN: return DUNEOS_TTY_STDIN_EOF;
    default:                        return DUNEOS_TTY_STDIN_PLAIN;
    }
}

int duneos_tty_read_stdin(duneos_tty_t *t, void *buf, size_t n, bool nonblock)
{
    const void *owner = t->owner;
    if (!owner || !t->port) return 0;
    if (t->host->role(owner) == DUNEOS_CHILD_ROLE_JOB) return -EIO;
    if (n == 0) return 0;

    for (;;) {
        after_pump(t, pump(t, true), owner);
        if (t->host->stop_pending()) return -EINTR;
        size_t got = queue_read(t, buf, n);
        if (got) return (int)got;
        if (nonblock) return -EAGAIN;
        if (port_wait(t, DUNEOS_TTY_SLICE_MS) == -ENXIO) return 0;
    }
}

int duneos_tty_wait_stdin(duneos_tty_t *t, uint32_t ms)
{
    const void *owner = t->owner;
    if (!owner || !t->port) return 1;
    if (t->host->role(owner) == DUNEOS_CHILD_ROLE_JOB) return -EIO;

    uint32_t left = ms;
    for (;;) {
        after_pump(t, pump(t, true), owner);
        if (t->host->stop_pending()) return -EINTR;
        if (n_tty_len(&t->line) > 0) return 1;
        if (left == 0) return 0;
        uint32_t step = left < DUNEOS_TTY_SLICE_MS ? left : DUNEOS_TTY_SLICE_MS;
        if (port_wait(t, step) == -ENXIO) return 0;
        left -= step;
    }
}

int duneos_tty_ioctl(duneos_tty_t *t, int cmd, void *arg)
{
    osal_critical_enter(&t->lock);
    const duneos_tty_port_ops_t *p = t->owner ? t->port : NULL;
    void *d = t->drv;
    osal_critical_exit(&t->lock);
    if (!p || !p->ioctl) return -ENOTTY;
    return p->ioctl(d, cmd, arg);
}

int duneos_tty_owner_wait(duneos_tty_t *t)
{
    const void *owner = t->owner;
    if (!owner || owner != t->host->self()) return 0;
    if (sigs_active(t)) after_pump(t, pump(t, true), owner);
    return take_latch(t) ? -EINTR : 0;
}
