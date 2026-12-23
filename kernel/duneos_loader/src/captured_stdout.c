/*
 * captured_stdout.c — where a captured run's fd 1 goes (SHELL-02, ADR 016).
 *
 * NOT a standalone unit: loader.c includes it, and so does
 * tests/host/test_captured_stdout.c with open/close/ioctl/fstat stubbed, so the
 * klog macros, TAG, osal_mutex_* and the esp_err_t codes come from the includer.
 *
 * The fd table is global and open() returns the lowest free fd, so an fd 1 that
 * is ever free can be taken by any task. fd 1 is bound to /dev/shellpipe once,
 * on the first captured run, and a healthy run never touches it: it only
 * switches the sink the device forwards to (none = writes are dropped).
 *
 * The bind opens the device on whatever fd is free and puts it on fd 1 with the
 * table's dup2, which detaches the old file and installs the new one in one
 * critical section, so fd 1 is never free; the temporary fd is then closed.
 * When the open itself lands on a free fd 1 there is nothing more to do. What
 * fd 1 named (the boot console at the first bind, whatever an app left there
 * later) is closed by that dup2 when it was the file's last fd.
 *
 * Each run first probes fd 1 (DUNEOS_SHELLPIPE_IOC_PROBE). An app that did
 * close(1) or dup2(x, 1) is healed by rebinding. A failed open or dup2 refuses
 * the run with one error log; fd 1 keeps what it had and the next run tries
 * again.
 *
 * A host test defines STDOUT_DUP2 before including this file.
 */

#include <errno.h>
#include <fcntl.h>
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <unistd.h>

#ifndef STDOUT_DUP2
#include "duneos/vfs_posix.h"
#define STDOUT_DUP2(old, new) duneos_vfs_dup2(duneos_vfs_get(), (old), (new))
#endif

#define SHELLPIPE_DEV "/dev/shellpipe"

static bool s_stdout_bound;

typedef void (*stdout_body_fn)(void *arg);

typedef struct {
    char  *buf;
    size_t len;
    size_t cap;
    bool   oom;
    bool   closed;
} stdout_collect_t;

/* Not on the run's stack: /dev/shellpipe only forwards the run's own task to the
 * sink, but the buffer still outlives the run and every access takes the lock. */
static stdout_collect_t s_collect;
static osal_mutex_t     s_collect_lock;

/* 0 or -errno. */
static int stdout_bind(void)
{
    if (s_stdout_bound) {
        if (ioctl(STDOUT_FILENO, DUNEOS_SHELLPIPE_IOC_PROBE) == 0) return 0;
        klog_w(TAG, "stdout: fd 1 is no longer " SHELLPIPE_DEV " (errno %d), rebinding", errno);
        s_stdout_bound = false;
    }

    int fd = open(SHELLPIPE_DEV, O_WRONLY);
    if (fd < 0) {
        int err = errno;
        klog_e(TAG, "stdout: open " SHELLPIPE_DEV " failed: errno %d", err);
        return err > 0 ? -err : -EIO;
    }
    if (fd != STDOUT_FILENO) {
        int rc = STDOUT_DUP2(fd, STDOUT_FILENO);
        close(fd);
        if (rc < 0) {
            klog_e(TAG, "stdout: binding fd 1 failed: errno %d", -rc);
            return rc;
        }
    }
    s_stdout_bound = true;
    return 0;
}

static void stdout_collect_sink(const char *data, int len, void *ctx)
{
    stdout_collect_t *c = ctx;
    if (len <= 0) return;

    osal_mutex_lock(s_collect_lock);
    if (!c->closed && !c->oom) {
        size_t need = c->len + (size_t)len + 1;
        if (need > c->cap) {
            size_t ncap = c->cap ? c->cap : 256;
            while (ncap < need) ncap *= 2;
            char *nb = realloc(c->buf, ncap);
            if (nb) { c->buf = nb; c->cap = ncap; }
            else    { c->oom = true; }
        }
        if (!c->oom) {
            memcpy(c->buf + c->len, data, (size_t)len);
            c->len += (size_t)len;
        }
    }
    osal_mutex_unlock(s_collect_lock);
}

static esp_err_t stdout_run_streamed(stdout_body_fn body, void *arg,
                                     duneos_shell_sink_fn sink, void *ctx)
{
    int rc = stdout_bind();
    if (rc != 0) return ESP_FAIL;

    duneos_shellpipe_set_sink(sink, ctx);
    body(arg);
    duneos_shellpipe_set_sink(NULL, NULL);
    return ESP_OK;
}

static esp_err_t stdout_run_buffered(stdout_body_fn body, void *arg,
                                     char **out_buf, size_t *out_len)
{
    if (!s_collect_lock) {
        s_collect_lock = osal_mutex_create();
        if (!s_collect_lock) return ESP_ERR_NO_MEM;
    }
    osal_mutex_lock(s_collect_lock);
    memset(&s_collect, 0, sizeof(s_collect));
    osal_mutex_unlock(s_collect_lock);

    esp_err_t err = stdout_run_streamed(body, arg, stdout_collect_sink, &s_collect);
    if (err != ESP_OK) return err;

    osal_mutex_lock(s_collect_lock);
    stdout_collect_t c = s_collect;
    memset(&s_collect, 0, sizeof(s_collect));
    s_collect.closed = true;
    osal_mutex_unlock(s_collect_lock);

    if (c.oom) {
        free(c.buf);
        return ESP_ERR_NO_MEM;
    }
    if (!c.buf) {
        c.buf = malloc(1);
        if (!c.buf) return ESP_ERR_NO_MEM;
    }
    c.buf[c.len] = '\0';
    *out_buf = c.buf;
    *out_len = c.len;
    return ESP_OK;
}
