#include "bala_safe_core.h"

#include <stdbool.h>

#include "duneos/m5bala.h"

extern int usleep(unsigned int useconds);

int bala_safe_run(const bala_safe_ops_t *ops)
{
    bool answered = false;
    for (int i = 0; i < BALA_SAFE_PROBES && !answered; i++) {
        answered = ops->present(ops->ctx) == 0;
        if (!answered && i + 1 < BALA_SAFE_PROBES) ops->pause_ms(ops->ctx, BALA_SAFE_PAUSE_MS);
    }
    if (ops->stop(ops->ctx) != 0) {
        if (!answered) return 0;
        ops->log(ops->ctx, "bala_safe: base answers but did not stop");
        return 1;
    }
    ops->log(ops->ctx, "bala_safe: base zeroed");
    return 0;
}

typedef struct {
    int              fd;
    bala_safe_log_fn log;
} fd_ctx_t;

static int fd_present(void *c)
{
    return m5bala_probe(((fd_ctx_t *)c)->fd);
}

static int fd_stop(void *c)
{
    return m5bala_stop(((fd_ctx_t *)c)->fd);
}

static void fd_pause(void *c, unsigned ms)
{
    (void)c;
    usleep(ms * 1000u);
}

static void fd_log(void *c, const char *line)
{
    ((fd_ctx_t *)c)->log(line);
}

int bala_safe_run_fd(int fd, bala_safe_log_fn log)
{
    fd_ctx_t c = { fd, log };
    bala_safe_ops_t ops = { &c, fd_present, fd_stop, fd_pause, fd_log };
    return bala_safe_run(&ops);
}

int bala_safe_run_blank(int fd, bala_safe_log_fn log, bala_safe_blank_fn blank)
{
    int rc = fd >= 0 ? bala_safe_run_fd(fd, log) : 0;
    if (blank && blank() != 0) log("bala_safe: ledstrip not blanked");
    return rc;
}
