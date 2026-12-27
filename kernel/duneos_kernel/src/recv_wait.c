#include "duneos/recv_wait.h"

#include <errno.h>
#include <string.h>

void duneos_recv_wake_msg(duneos_msg_t *out)
{
    memset(out, 0, sizeof(*out));
    out->len = DUNEOS_RECV_WAKE_LEN;
}

int duneos_recv_wait(const duneos_recv_ops_t *ops, void *ctx, duneos_msg_t *out,
                     uint32_t timeout_ms, int *err)
{
    *err = 0;
    if (ops->signal_point(ctx)) {
        *err = EINTR;
        return -1;
    }
    const uint32_t start = ops->now_ms(ctx);
    uint32_t left = timeout_ms;
    for (;;) {
        int got = ops->receive(ctx, out, left);
        bool sig = ops->signal_point(ctx);
        if (got != 0) {
            if (sig) *err = EINTR;
            return -1;
        }
        if (out->len != DUNEOS_RECV_WAKE_LEN) return (int)out->len;
        if (sig) {
            *err = EINTR;
            return -1;
        }
        if (timeout_ms == DUNEOS_RECV_FOREVER) continue;
        uint32_t elapsed = (uint32_t)(ops->now_ms(ctx) - start);
        /* Both ends are truncated: the counted milliseconds may be nearly one short. */
        if (elapsed > timeout_ms || timeout_ms == 0) return -1;
        left = elapsed < timeout_ms ? timeout_ms - elapsed : 1u;
    }
}
