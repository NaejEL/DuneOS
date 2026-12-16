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
