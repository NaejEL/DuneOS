/*
 * drv_shellpipe — /dev/shellpipe, a write-only sink device for streaming a
 * captured app's stdout straight to its shell. See <duneos/shellpipe.h>.
 *
 * The loader points a captured app's fd 1 here; each write() is forwarded to
 * the sink the shell registered, but only when the writing task is the one that
 * set it. Any other task (a spawned or background app sharing the global fd 1)
 * is dropped, so its output cannot land on another command's line. With no sink
 * set, writes are silently dropped too (the device always reports the bytes as
 * accepted), so an app that prints without a shell attached never blocks or errors.
 */

#include "duneos/dev_driver.h"
#include "duneos/driver_init.h"
#include "duneos/shellpipe.h"
#include "duneos/osal.h"
#include <errno.h>
#include <stddef.h>
#include <stdatomic.h>

static duneos_shell_sink_fn s_sink;
static void                *s_ctx;

/* Only the owner reaches s_sink/s_ctx, and the owner is the task that sets and
 * clears them, so those two never race with a write that gets through. The owner
 * is published before the sink and withdrawn after it. */
static _Atomic(osal_task_t) s_owner;

void duneos_shellpipe_set_sink(duneos_shell_sink_fn sink, void *ctx)
{
    if (sink) {
        s_sink = sink;
        s_ctx  = ctx;
        atomic_store(&s_owner, osal_task_current());
    } else {
        atomic_store(&s_owner, (osal_task_t)NULL);
        s_sink = NULL;
        s_ctx  = NULL;
    }
}

static int shellpipe_open(duneos_devfd_t *fd, int flags)
{
    (void)fd; (void)flags;
    return 0;
}

static ssize_t shellpipe_write(duneos_devfd_t *fd, const void *buf, size_t len)
{
    (void)fd;
    osal_task_t owner = atomic_load(&s_owner);
    if (len && owner && owner == osal_task_current()) s_sink((const char *)buf, (int)len, s_ctx);
    return (ssize_t)len;
}

static int shellpipe_ioctl(duneos_devfd_t *fd, int cmd, void *arg)
{
    (void)fd; (void)arg;
    if (cmd == DUNEOS_SHELLPIPE_IOC_PROBE) return 0;
    errno = ENOTTY;
    return -1;
}

static const duneos_dev_driver_t s_drv_shellpipe = {
    .name  = "shellpipe",
    .open  = shellpipe_open,
    .write = shellpipe_write,
    .ioctl = shellpipe_ioctl,
};

void drv_shellpipe_register(void)
{
    duneos_dev_register(&s_drv_shellpipe);
}

DUNEOS_DRIVER_REGISTER(5, drv_shellpipe_register);
