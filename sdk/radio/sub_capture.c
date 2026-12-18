/*
 * sub_capture — see <duneos/sub_capture.h>.
 */

#include "duneos/sub_capture.h"

#include "duneos/lirc_ioctl.h"

#include <errno.h>
#include <stdio.h>

#define NAME_FORMAT "raw_%03u.sub"

void sub_cap_init(sub_cap_t *c, int32_t *out, size_t cap)
{
    c->out    = out;
    c->cap    = cap < SUB_CAPTURE_MAX_SAMPLES ? cap : SUB_CAPTURE_MAX_SAMPLES;
    c->n      = 0;
    c->pend   = 0;
    c->status = SUB_CAP_MORE;
}

static int sign_of(int32_t v)
{
    return v < 0 ? -1 : 1;
}

/* Moves the merged run into the array; false when the array is full. */
static int commit(sub_cap_t *c)
{
    if (c->pend == 0) return 1;
    if (c->n >= c->cap) return 0;
    c->out[c->n++] = c->pend;
    c->pend = 0;
    return 1;
}

static void add_run(sub_cap_t *c, int32_t signed_us)
{
    if (c->pend != 0 && sign_of(c->pend) == sign_of(signed_us)) {
        int32_t sum = (int32_t)(c->pend + signed_us);
        int32_t mag = sum < 0 ? -sum : sum;
        c->pend = mag > SUB_CAPTURE_MAX_US
                      ? (sum < 0 ? -SUB_CAPTURE_MAX_US : SUB_CAPTURE_MAX_US)
                      : sum;
        return;
    }
    if (!commit(c)) {
        c->status = SUB_CAP_FULL;
        return;
    }
    c->pend = signed_us;
}

static int32_t clamp_run(uint32_t us)
{
    return us > (uint32_t)SUB_CAPTURE_MAX_US ? SUB_CAPTURE_MAX_US : (int32_t)us;
}

sub_cap_status_t sub_cap_feed(sub_cap_t *c, const uint32_t *words, size_t n)
{
    for (size_t i = 0; i < n && c->status == SUB_CAP_MORE; i++) {
        uint32_t w  = words[i];
        uint32_t us = LIRC_VALUE(w);
        if (LIRC_IS_OVERFLOW(w)) {
            c->status = SUB_CAP_OVERFLOW;
        } else if (us == 0) {
            continue;
        } else if (LIRC_IS_PULSE(w)) {
            add_run(c, clamp_run(us));
        } else if (LIRC_IS_SPACE(w) || LIRC_IS_TIMEOUT(w)) {
            if (c->n == 0 && c->pend == 0) continue;
            add_run(c, -clamp_run(us));
        }
    }
    return c->status;
}

size_t sub_cap_finish(sub_cap_t *c)
{
    if (!commit(c) && c->status == SUB_CAP_MORE) c->status = SUB_CAP_FULL;
    return c->n;
}

int sub_capture_pick_name(int (*taken)(void *ctx, const char *name), void *ctx,
                          char *out, size_t cap)
{
    if (!taken || !out || cap < SUB_CAPTURE_NAME_MAX) return -EINVAL;
    for (unsigned i = 0; i < SUB_CAPTURE_NAME_COUNT; i++) {
        snprintf(out, cap, NAME_FORMAT, i);
        if (!taken(ctx, out)) return 0;
    }
    out[0] = '\0';
    return -ENOSPC;
}
