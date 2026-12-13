/*
 * captured_stdout.c — where a captured run's fd 1 goes (SHELL-02, ADR 016).
 *
 * NOT a standalone unit: loader.c includes it, and so does
 * tests/host/test_captured_stdout.c with open/close/ioctl/fstat stubbed, so the
 * klog macros, TAG, osal_mutex_* and the esp_err_t codes come from the includer.
 *
 * ESP-IDF fds are global and open() returns the lowest free one. Closing fd 1
 * and opening the sink after every run made each run depend on that open
 * landing on fd 1 again; one failure left fd 1 free for good and the next
 * open() of any task took it. fd 1 is therefore bound to /dev/shellpipe once,
 * on the first captured run, and a healthy run never closes it: it only
 * switches the sink the device forwards to (none = writes are dropped).
 *
 * Each run first probes fd 1 (DUNEOS_SHELLPIPE_IOC_PROBE). An app that did
 * close(1) or dup2(x, 1) is healed by rebinding. The loader closes fd 1 only
 * when it is entitled to: at the first bind (the boot console, SHELL-02 Q1b)
 * and when a probe shows an app replaced its own binding. After a failed
 * attempt fd 1 is free; if another task has taken it since, the loader does
 * not close that fd and refuses the run (-EBUSY) until it is free again.
 */

#include <errno.h>
#include <fcntl.h>
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <unistd.h>

#define SHELLPIPE_DEV "/dev/shellpipe"

static bool s_stdout_bound;
static bool s_fd1_closable = true;

typedef void (*stdout_body_fn)(void *arg);

typedef struct {
    char  *buf;
    size_t len;
    size_t cap;
    bool   oom;
    bool   closed;
} stdout_collect_t;

/* Not on the run's stack: a task other than the shell can write fd 1 while the
 * sink is set, and one may still be inside the sink when the run ends, so the
 * buffer outlives the run and every access takes the lock. */
static stdout_collect_t s_collect;
static osal_mutex_t     s_collect_lock;

static bool stdout_fd1_occupied(void)
{
    struct stat st;
    return fstat(STDOUT_FILENO, &st) == 0;
}

/* 0 or -errno: -EBUSY when fd 1 holds something the loader may not close,
 * -ENOTSUP when the open landed somewhere other than fd 1. */
static int stdout_bind(void)
{
    if (s_stdout_bound) {
        if (ioctl(STDOUT_FILENO, DUNEOS_SHELLPIPE_IOC_PROBE) == 0) return 0;
        klog_w(TAG, "stdout: fd 1 is no longer " SHELLPIPE_DEV " (errno %d), rebinding", errno);
        s_stdout_bound = false;
        s_fd1_closable = true;
    }

    if (s_fd1_closable) {
        close(STDOUT_FILENO);
        s_fd1_closable = false;
    } else if (stdout_fd1_occupied()) {
        klog_e(TAG, "stdout: fd 1 is held by another task, run refused");
        return -EBUSY;
    }

    int fd = open(SHELLPIPE_DEV, O_WRONLY);
    int err = errno;
    if (fd < 0) {
        klog_e(TAG, "stdout: open " SHELLPIPE_DEV " failed: errno %d", err);
        return err > 0 ? -err : -EIO;
    }
    if (fd != STDOUT_FILENO) {
        close(fd);
        klog_e(TAG, "stdout: expected fd 1, got %d (errno %d)", fd, err);
        return -ENOTSUP;
    }
    s_stdout_bound = true;
    return 0;
}

static esp_err_t stdout_bind_err(int rc)
{
    if (rc == -ENOTSUP) return ESP_ERR_NOT_SUPPORTED;
    if (rc == -EBUSY) return ESP_ERR_INVALID_STATE;
    return ESP_FAIL;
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
    if (rc != 0) return stdout_bind_err(rc);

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
