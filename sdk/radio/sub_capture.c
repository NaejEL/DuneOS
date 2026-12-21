/*
 * sub_capture — see <duneos/sub_capture.h>.
 */

#include "duneos/sub_capture.h"

#include "duneos/lirc_ioctl.h"

#include <errno.h>
#include <stdio.h>
#include <string.h>

#define NAME_FORMAT "raw_%03u.sub"

void sub_cap_init(sub_cap_t *c, int32_t *out, size_t cap)
{
    c->out    = out;
    c->cap    = cap < SUB_CAPTURE_MAX_SAMPLES ? cap : SUB_CAPTURE_MAX_SAMPLES;
    c->n      = 0;
    c->pend   = 0;
    c->status = SUB_CAP_MORE;
    c->overflows = 0;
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

/* The ring dropped words: close the run being merged with a long space so the
 * samples after the gap keep alternating. Nothing recorded yet, nothing to
 * close. */
static void mark_gap(sub_cap_t *c)
{
    c->overflows++;
    if (c->pend > 0) add_run(c, -SUB_CAPTURE_MAX_US);
    else if (c->pend < 0) c->pend = -SUB_CAPTURE_MAX_US;
}

sub_cap_status_t sub_cap_feed(sub_cap_t *c, const uint32_t *words, size_t n)
{
    for (size_t i = 0; i < n && c->status == SUB_CAP_MORE; i++) {
        uint32_t w  = words[i];
        uint32_t us = LIRC_VALUE(w);
        if (LIRC_IS_OVERFLOW(w)) {
            mark_gap(c);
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

/* ----- RSSI gate ----------------------------------------------------------- */

void sub_gate_init(sub_gate_t *g, int thresh_dbm, uint32_t hold_us, uint32_t pre_us)
{
    memset(g, 0, sizeof(*g));
    g->thresh_dbm = thresh_dbm;
    g->hold_us    = hold_us;
    g->pre_us     = pre_us;
}

void sub_gate_poll(sub_gate_t *g, int dbm)
{
    if (dbm < g->thresh_dbm) return;
    if (g->clock_us >= g->open_until_us && g->pre_us > 0 && g->hist_n > 0) {
        g->flush_hist    = true;
        g->flush_from_us = g->clock_us > g->pre_us ? g->clock_us - g->pre_us : 0;
    }
    g->open_until_us = g->clock_us + g->hold_us;
}

static uint32_t word_us(uint32_t w)
{
    return LIRC_VALUE(w);
}

static bool word_is_run(uint32_t w)
{
    return LIRC_IS_PULSE(w) || LIRC_IS_SPACE(w) || LIRC_IS_TIMEOUT(w);
}

/* Appends one kept word, dropping spaces before the first pulse and turning a
 * closed stretch into one long space. */
static void gate_emit(sub_gate_t *g, uint32_t w, uint32_t *out, size_t cap, size_t *n)
{
    if (!word_is_run(w) && !LIRC_IS_OVERFLOW(w)) return;
    if (LIRC_IS_OVERFLOW(w)) {
        if (g->started && *n < cap) out[(*n)++] = w;
        return;
    }
    if (!g->started) {
        if (!LIRC_IS_PULSE(w)) return;
        g->started = true;
    }
    if (g->gap) {
        g->gap = false;
        if (*n < cap) out[(*n)++] = LIRC_MODE2_SPACE | (uint32_t)SUB_CAPTURE_MAX_US;
        if (!LIRC_IS_PULSE(w)) return;
    }
    if (*n < cap) out[(*n)++] = w;
}

size_t sub_gate_filter(sub_gate_t *g, const uint32_t *in, size_t n,
                       uint32_t *out, size_t out_cap)
{
    size_t o = 0;
    if (g->flush_hist) {
        g->flush_hist = false;
        for (size_t i = 0; i < g->hist_n; i++)
            if (g->hist_t[i] >= g->flush_from_us) gate_emit(g, g->hist[i], out, out_cap, &o);
        g->gap = g->gap && g->hist_n == 0;
        g->hist_n = 0;
    }
    for (size_t i = 0; i < n; i++) {
        uint32_t w = in[i];
        bool open = g->clock_us < g->open_until_us;
        if (open) {
            gate_emit(g, w, out, out_cap, &o);
        } else {
            if (g->started) g->gap = true;
            if (word_is_run(w)) {
                if (g->hist_n == SUB_GATE_HIST) {
                    memmove(g->hist, g->hist + 1, (SUB_GATE_HIST - 1) * sizeof(g->hist[0]));
                    memmove(g->hist_t, g->hist_t + 1, (SUB_GATE_HIST - 1) * sizeof(g->hist_t[0]));
                    g->hist_n--;
                }
                g->hist[g->hist_n]   = w;
                g->hist_t[g->hist_n] = g->clock_us;
                g->hist_n++;
            }
        }
        if (word_is_run(w)) g->clock_us += word_us(w);
    }
    return o;
}
