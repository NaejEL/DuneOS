/*
 * drv_shellpipe — /dev/shellpipe, a sink device for streaming a
 * captured app's stdout straight to its shell. See <duneos/shellpipe.h>.
 *
 * The loader points a captured app's fd 1 here; each write() is forwarded to
 * the sink the shell registered, but only when the writing task is the one that
 * set it. A foreground child's task (SHELL-SPAWN-01) reaches the router the
 * supervisor registered, which relays its bytes to the parent. Any other task (a
 * background app sharing the global fd 1) is dropped, so its output cannot land
 * on another command's line. With nothing to forward to, writes are silently
 * dropped too (the device always reports the bytes as accepted), so an app that
 * prints without a shell attached never blocks or errors. An fd the supervisor
 * marked with DUNEOS_SHELLPIPE_IOC_STDERR carries a child's fd 2 instead, to its
 * own router. A read serves the stage
 * of a streaming pipeline that names /dev/shellpipe as its input file.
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

static _Atomic(duneos_shellpipe_child_fn)      s_router;
static _Atomic(duneos_shellpipe_child_read_fn) s_reader;
static _Atomic(duneos_shellpipe_child_fn)      s_err_router;

#define SHELLPIPE_PRIV_STDERR 1   /* duneos_devfd_t.priv[0]: this fd is a stderr sink */

void duneos_shellpipe_set_err_router(duneos_shellpipe_child_fn fn)
{
    atomic_store(&s_err_router, fn);
}

void duneos_shellpipe_set_child_reader(duneos_shellpipe_child_read_fn fn)
{
    atomic_store(&s_reader, fn);
}

void duneos_shellpipe_set_child_router(duneos_shellpipe_child_fn fn)
{
    atomic_store(&s_router, fn);
}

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
    (void)flags;
    if (fd) fd->priv[0] = 0;
    return 0;
}

static ssize_t shellpipe_write(duneos_devfd_t *fd, const void *buf, size_t len)
{
    if (fd && fd->priv[0] == SHELLPIPE_PRIV_STDERR) {
        duneos_shellpipe_child_fn err = atomic_load(&s_err_router);
        if (err && len) err(osal_task_current(), (const char *)buf, len);
        return (ssize_t)len;
    }
    osal_task_t owner = atomic_load(&s_owner);
    osal_task_t self  = osal_task_current();
    if (len && owner && owner == self) {
        s_sink((const char *)buf, (int)len, s_ctx);
    } else if (len) {
        duneos_shellpipe_child_fn route = atomic_load(&s_router);
        if (route) route(self, (const char *)buf, len);
    }
    return (ssize_t)len;
}

static ssize_t shellpipe_read(duneos_devfd_t *fd, void *buf, size_t len)
{
    (void)fd;
    duneos_shellpipe_child_read_fn rd = atomic_load(&s_reader);
    if (!rd || len == 0) return 0;
    ssize_t n = rd(osal_task_current(), buf, len);
    if (n < 0) { errno = (int)-n; return -1; }
    return n;
}

static int shellpipe_ioctl(duneos_devfd_t *fd, int cmd, void *arg)
{
    (void)arg;
    if (cmd == DUNEOS_SHELLPIPE_IOC_PROBE) return 0;
    if (cmd == DUNEOS_SHELLPIPE_IOC_STDERR && fd) {
        fd->priv[0] = SHELLPIPE_PRIV_STDERR;
        return 0;
    }
    errno = ENOTTY;
    return -1;
}

static const duneos_dev_driver_t s_drv_shellpipe = {
    .name  = "shellpipe",
    .open  = shellpipe_open,
    .read  = shellpipe_read,
    .write = shellpipe_write,
    .ioctl = shellpipe_ioctl,
    .write_waits = true,
    .read_waits  = true,
};

void drv_shellpipe_register(void)
{
    duneos_dev_register(&s_drv_shellpipe);
}

DUNEOS_DRIVER_REGISTER(5, drv_shellpipe_register);
