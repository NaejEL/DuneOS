#include "duneos/stdout_relay.h"

#include <errno.h>

void duneos_stdout_relay_init(duneos_stdout_relay_t *r)
{
    r->head = 0;
    r->len  = 0;
}

ssize_t duneos_stdout_relay_push(duneos_stdout_relay_t *r, const char *data,
                                 size_t len, bool reader_alive)
{
    if (!reader_alive || len == 0) return (ssize_t)len;

    size_t room = DUNEOS_STDOUT_RELAY_CAP - r->len;
    if (room == 0) return -EAGAIN;

    size_t n = len < room ? len : room;
    size_t tail = ((size_t)r->head + r->len) % DUNEOS_STDOUT_RELAY_CAP;
    for (size_t i = 0; i < n; i++) {
        r->buf[tail] = data[i];
        tail = (tail + 1) % DUNEOS_STDOUT_RELAY_CAP;
    }
    r->len = (uint16_t)(r->len + n);
    return (ssize_t)n;
}

size_t duneos_stdout_relay_pop(duneos_stdout_relay_t *r, char *out, size_t max)
{
    size_t n = r->len < max ? r->len : max;
    for (size_t i = 0; i < n; i++) {
        out[i] = r->buf[r->head];
        r->head = (uint16_t)((r->head + 1) % DUNEOS_STDOUT_RELAY_CAP);
    }
    r->len = (uint16_t)(r->len - n);
    return n;
}

ssize_t duneos_stdout_relay_pull(duneos_stdout_relay_t *r, char *out, size_t max,
                                 bool writer_done)
{
    if (max == 0) return 0;
    size_t n = duneos_stdout_relay_pop(r, out, max);
    if (n) return (ssize_t)n;
    return writer_done ? 0 : -EAGAIN;
}

#define RUN_STREAM (1u << 15)
#define RUN_COUNT  (RUN_STREAM - 1u)

void duneos_stdio_order_init(duneos_stdio_order_t *o)
{
    o->head = 0;
    o->cnt  = 0;
}

static uint16_t run_tag(duneos_stdio_stream_t s)
{
    return s == STDIO_STREAM_ERR ? RUN_STREAM : 0;
}

ssize_t duneos_stdio_push(duneos_stdio_order_t *o, duneos_stdout_relay_t *relay,
                          duneos_stdio_stream_t stream, const char *data, size_t len,
                          bool reader_alive)
{
    if (!reader_alive || len == 0) return (ssize_t)len;

    uint16_t *last = o->cnt ? &o->run[(o->head + o->cnt - 1) % DUNEOS_STDIO_ORDER_RUNS] : NULL;
    bool merge = last && (*last & RUN_STREAM) == run_tag(stream) && (*last & RUN_COUNT) < RUN_COUNT;
    if (!merge && o->cnt == DUNEOS_STDIO_ORDER_RUNS) return -EAGAIN;

    ssize_t n = duneos_stdout_relay_push(relay, data, len > RUN_COUNT ? RUN_COUNT : len, true);
    if (n <= 0) return n;

    if (merge) {
        size_t sum = (size_t)(*last & RUN_COUNT) + (size_t)n;
        if (sum > RUN_COUNT) sum = RUN_COUNT;
        *last = (uint16_t)(run_tag(stream) | sum);
    } else {
        o->run[(o->head + o->cnt) % DUNEOS_STDIO_ORDER_RUNS] = (uint16_t)(run_tag(stream) | (size_t)n);
        o->cnt++;
    }
    return n;
}

size_t duneos_stdio_pop(duneos_stdio_order_t *o, duneos_stdout_relay_t *out_relay,
                        duneos_stdout_relay_t *err_relay, char *out, size_t max,
                        duneos_stdio_stream_t *stream)
{
    if (!o->cnt || max == 0) return 0;
    uint16_t *first = &o->run[o->head];
    duneos_stdio_stream_t s = (*first & RUN_STREAM) ? STDIO_STREAM_ERR : STDIO_STREAM_OUT;
    size_t want = *first & RUN_COUNT;
    if (want > max) want = max;

    size_t n = duneos_stdout_relay_pop(s == STDIO_STREAM_ERR ? err_relay : out_relay, out, want);
    *stream = s;
    size_t left = (size_t)(*first & RUN_COUNT) - n;
    if (left == 0) {
        o->head = (uint8_t)((o->head + 1) % DUNEOS_STDIO_ORDER_RUNS);
        o->cnt--;
    } else {
        *first = (uint16_t)(run_tag(s) | left);
    }
    return n;
}

void duneos_stdio_drain(duneos_stdio_order_t *o, duneos_stdout_relay_t *out_relay,
                        duneos_stdout_relay_t *err_relay, const duneos_stdio_drain_ops_t *ops)
{
    char tmp[64];
    for (;;) {
        duneos_stdio_stream_t st;
        ops->lock(ops->ctx);
        size_t n = duneos_stdio_pop(o, out_relay, err_relay, tmp, sizeof(tmp), &st);
        ops->unlock(ops->ctx);
        if (!n) break;
        ops->emit(st, tmp, n, ops->ctx);
    }
}
