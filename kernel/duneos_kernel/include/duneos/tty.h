#pragma once

/*
 * The terminal of a shell (ADR 087): the input queue and owner of one serial line, and the
 * rules that make Ctrl-C stop the foreground program whoever reads. The line discipline's
 * arithmetic is n_tty.c; this layer adds who is reading and what the supervisor must do.
 * It includes no driver, SDK or FreeRTOS header, so tests/host/test_tty_session.c compiles
 * it as shipped, with a fake port and a fake supervisor behind the two op tables.
 *
 * The line is transparent until a shell claims it (TIOCSCTTY): no owner, or ISIG off, and
 * every byte reaches its reader unchanged. A byte is taken from the port and examined in
 * one step under the terminal's spinlock, a section no task can be deleted inside, in a
 * task and never in an interrupt. A function returns a count or a negative errno.
 */

#include "duneos/child_table.h"
#include "duneos/n_tty.h"
#include "duneos/osal.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* The wire a terminal reads. Neither call may wait longer than its argument or hold a lock
 * a deleted task could leave taken. */
typedef struct {
    int  (*take)(void *drv, void *buf, size_t n);            /* bytes waiting now, 0 none */
    int  (*wait)(void *drv, uint32_t ms);                    /* 1 a byte is there, 0 timed out */
    int  (*ioctl)(void *drv, int cmd, void *arg);            /* the port's own termios ioctls */
    void (*flush)(void *drv);                                /* drop what the port holds; may be NULL */
} duneos_tty_port_ops_t;

/* What the terminal asks the supervisor. */
typedef struct {
    const void         *(*self)(void);                       /* the calling task */
    duneos_child_role_t (*role)(const void *owner);          /* the caller against `owner` */
    int                 (*interrupt)(const void *owner);     /* SIGINT to the foreground; how many */
    bool                (*stop_pending)(void);               /* a stop is asked of the caller */
    bool                (*stdin_nonblock)(int set);          /* O_NONBLOCK of the caller's fd 0: -1 asks, 0/1 sets */
    bool                (*stdin_redirected)(void);           /* the caller's fd 0 is a pipe or a file, not the terminal; may be NULL */
} duneos_tty_host_ops_t;

typedef struct {
    osal_spinlock_t              lock;
    n_tty_t                      line;
    const void                  *owner;
    void                        *drv;
    struct termios              *tio;
    const duneos_tty_port_ops_t *port;
    const duneos_tty_host_ops_t *host;
    bool                         intr;     /* a Ctrl-C was taken and the owner's wait has not seen it */
} duneos_tty_t;

#define DUNEOS_TTY_INIT(host_ops) \
    { .lock = OSAL_SPINLOCK_INIT, .host = (host_ops) }

/* The slice every blocking wait of the terminal is cut in: a stop is seen within it. */
#define DUNEOS_TTY_SLICE_MS 100

/* The caller becomes the owner of the terminal behind `drv`, whose termios is `tio`.
 * -EPERM when another task owns it. Claiming again from the owner is a no-op. */
int  duneos_tty_claim(duneos_tty_t *t, void *drv, const duneos_tty_port_ops_t *port,
                      struct termios *tio);

/* The owner is gone, however it ended: the terminal is free and holds nothing. */
void duneos_tty_release(duneos_tty_t *t, const void *task);

bool duneos_tty_owned(const duneos_tty_t *t, const void *drv);

/* Whether a read of the device node `drv` by name needs the terminal: it is owned and the
 * line does more than pass bytes (queued input, ISIG with a VINTR, ICRNL). */
bool duneos_tty_dev_active(const duneos_tty_t *t, const void *drv);

/* A read of the device node by name: one look at the line, waiting up to a slice for a first
 * byte; 0 on an idle line. -EIO for a job. The owner reads Ctrl-C as data. */
int duneos_tty_read_dev(duneos_tty_t *t, void *buf, size_t n);

/* How fd 0 of the calling task behaves while the terminal is owned. */
typedef enum {
    DUNEOS_TTY_STDIN_PLAIN,
    DUNEOS_TTY_STDIN_TERM,
    DUNEOS_TTY_STDIN_EOF,
} duneos_tty_stdin_t;
duneos_tty_stdin_t duneos_tty_stdin_route(const duneos_tty_t *t);

/* fd 0 of a child: waits for a byte, a stop (-EINTR) or, when `nonblock`, returns -EAGAIN. A
 * job gets -EIO. */
int duneos_tty_read_stdin(duneos_tty_t *t, void *buf, size_t n, bool nonblock);

/* fd 0 readable for select/poll: waits up to `ms` (0 polls) and says whether bytes are queued
 * or a stop must be seen; -EIO for a job. */
int duneos_tty_wait_stdin(duneos_tty_t *t, uint32_t ms);

/* An ioctl on fd 0 of a child goes to the port. */
int duneos_tty_ioctl(duneos_tty_t *t, int cmd, void *arg);

/* The owner is waiting for a child (a wait that may block): the line is looked at, and -EINTR
 * comes back once for each Ctrl-C, the foreground already stopped. 0 otherwise, and always 0
 * for a task that is not the owner or while ISIG is off. */
int duneos_tty_owner_wait(duneos_tty_t *t);

/* TCFLSH on the input side: the queue is dropped with the port's. */
void duneos_tty_flush(duneos_tty_t *t);

/* The caller is the terminal's owner. */
bool duneos_tty_caller_owns(const duneos_tty_t *t);

/* The kernel's one terminal (supervisor.c): the line of the shell that claimed it. */
duneos_tty_t *duneos_console_tty(void);
