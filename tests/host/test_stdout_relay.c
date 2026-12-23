/*
 * SHELL-SPAWN-01: the bounded buffer between a child's stdout and its reader (its
 * parent, or the next stage of a streaming pipeline), from the shipped source.
 */
#include <errno.h>
#include <stdlib.h>

#include "duneos/stdout_relay.h"
#include "tassert.h"

static void test_order_across_wraparound(void)
{
    duneos_stdout_relay_t r;
    duneos_stdout_relay_init(&r);
    char out[DUNEOS_STDOUT_RELAY_CAP + 1];

    /* Fill, drain most, refill past the end of the array: bytes keep their order. */
    char fill[DUNEOS_STDOUT_RELAY_CAP];
    for (size_t i = 0; i < sizeof(fill); i++) fill[i] = (char)('a' + i % 26);
    CHECK_INT(duneos_stdout_relay_push(&r, fill, sizeof(fill), true), (long)sizeof(fill));
    CHECK_INT(duneos_stdout_relay_pop(&r, out, 500), 500);
    CHECK(memcmp(out, fill, 500) == 0);

    CHECK_INT(duneos_stdout_relay_push(&r, "0123456789", 10, true), 10);
    size_t n = duneos_stdout_relay_pop(&r, out, sizeof(out));
    CHECK_INT(n, 12 + 10);
    CHECK(memcmp(out, fill + 500, 12) == 0);
    CHECK(memcmp(out + 12, "0123456789", 10) == 0);
}

static void test_capacity_bound(void)
{
    CHECK(DUNEOS_STDOUT_RELAY_CAP <= 512);
    duneos_stdout_relay_t r;
    duneos_stdout_relay_init(&r);
    char big[1000];
    memset(big, 'x', sizeof(big));
    CHECK_INT(duneos_stdout_relay_push(&r, big, sizeof(big), true), DUNEOS_STDOUT_RELAY_CAP);
}

static void test_full_with_reader_would_block(void)
{
    duneos_stdout_relay_t r;
    duneos_stdout_relay_init(&r);
    char big[DUNEOS_STDOUT_RELAY_CAP];
    memset(big, 'y', sizeof(big));
    CHECK_INT(duneos_stdout_relay_push(&r, big, sizeof(big), true), DUNEOS_STDOUT_RELAY_CAP);
    CHECK_INT(duneos_stdout_relay_push(&r, "z", 1, true), -EAGAIN);

    /* Nothing was lost: every byte pushed comes out, none of the refused one. */
    char out[DUNEOS_STDOUT_RELAY_CAP + 4];
    CHECK_INT(duneos_stdout_relay_pop(&r, out, sizeof(out)), DUNEOS_STDOUT_RELAY_CAP);
    CHECK(memcmp(out, big, sizeof(big)) == 0);
    CHECK_INT(duneos_stdout_relay_push(&r, "z", 1, true), 1);
}

static void test_no_reader_drops(void)
{
    duneos_stdout_relay_t r;
    duneos_stdout_relay_init(&r);
    char big[DUNEOS_STDOUT_RELAY_CAP];
    memset(big, 'y', sizeof(big));
    duneos_stdout_relay_push(&r, big, sizeof(big), true);
    CHECK_INT(duneos_stdout_relay_push(&r, "lost", 4, false), 4);
    CHECK_INT(r.len, DUNEOS_STDOUT_RELAY_CAP);
    CHECK_INT(duneos_stdout_relay_push(&r, "", 0, true), 0);
}

static void test_pull(void)
{
    duneos_stdout_relay_t r;
    duneos_stdout_relay_init(&r);
    char out[8];
    CHECK_INT(duneos_stdout_relay_pull(&r, out, sizeof(out), false), -EAGAIN);
    CHECK_INT(duneos_stdout_relay_pull(&r, out, sizeof(out), true), 0);

    duneos_stdout_relay_push(&r, "abcde", 5, true);
    /* A writer that is done still leaves what it wrote: end of stream comes after. */
    CHECK_INT(duneos_stdout_relay_pull(&r, out, 3, true), 3);
    CHECK(memcmp(out, "abc", 3) == 0);
    CHECK_INT(duneos_stdout_relay_pull(&r, out, sizeof(out), true), 2);
    CHECK(memcmp(out, "de", 2) == 0);
    CHECK_INT(duneos_stdout_relay_pull(&r, out, sizeof(out), true), 0);
}

/* A long stream through the 512 B buffer, the writer blocked whenever it is full
 * and the reader slow (a few bytes a turn): every byte arrives once, in order, and
 * the end of the stream shows only after the last one is drained. */
static void test_long_stream_slow_reader(void)
{
    duneos_stdout_relay_t r;
    duneos_stdout_relay_init(&r);
    enum { TOTAL = 5000 };
    static char src[TOTAL], dst[TOTAL];
    for (int i = 0; i < TOTAL; i++) src[i] = (char)('a' + (i * 7) % 26);
    size_t sent = 0, got = 0;
    int blocked = 0;
    bool done = false;
    for (int turn = 0; got < TOTAL; turn++) {
        if (sent < TOTAL) {
            ssize_t n = duneos_stdout_relay_push(&r, src + sent, TOTAL - sent, true);
            if (n == -EAGAIN) blocked++;
            else sent += (size_t)n;
            if (sent == TOTAL) done = true;
        }
        if (turn % 40 != 39) continue;
        char tmp[7];
        ssize_t n = duneos_stdout_relay_pull(&r, tmp, sizeof(tmp), done);
        if (n > 0) { memcpy(dst + got, tmp, (size_t)n); got += (size_t)n; }
        else CHECK(n == -EAGAIN || !done);
    }
    CHECK(blocked > 0);
    CHECK(memcmp(src, dst, TOTAL) == 0);
    char tmp[4];
    CHECK_INT(duneos_stdout_relay_pull(&r, tmp, sizeof(tmp), true), 0);
    CHECK_INT(duneos_stdout_relay_pull(&r, tmp, sizeof(tmp), false), -EAGAIN);
}

typedef struct {
    char   console[2048];
    size_t len;
    int    locked;
} console_t;

static void con_lock(void *c)   { ((console_t *)c)->locked++; }
static void con_unlock(void *c) { ((console_t *)c)->locked--; }
static void con_emit(duneos_stdio_stream_t st, const char *d, size_t n, void *c)
{
    console_t *k = c;
    CHECK_INT(k->locked, 0);
    CHECK(st == STDIO_STREAM_OUT || st == STDIO_STREAM_ERR);
    memcpy(k->console + k->len, d, n);
    k->len += n;
}

typedef struct {
    duneos_stdout_relay_t out, err;
    duneos_stdio_order_t  order;
} child_t;

static void child_init(child_t *c)
{
    duneos_stdout_relay_init(&c->out);
    duneos_stdout_relay_init(&c->err);
    duneos_stdio_order_init(&c->order);
}

static void child_write(child_t *c, duneos_stdio_stream_t st, const char *s)
{
    duneos_stdout_relay_t *r = st == STDIO_STREAM_ERR ? &c->err : &c->out;
    CHECK_INT(duneos_stdio_push(&c->order, r, st, s, strlen(s), true), (long)strlen(s));
}

/* LINUX-01 item 1: a refusal on fd 2 longer than the drain's 64 B piece, written
 * before the sentinel on fd 1, reaches the console whole and before it. */
static void test_drain_keeps_write_order(void)
{
    child_t c;
    child_init(&c);
    char err[160];
    memset(err, 'e', sizeof(err) - 2);
    err[sizeof(err) - 2] = '\n';
    err[sizeof(err) - 1] = 0;

    child_write(&c, STDIO_STREAM_OUT, "first\n");
    child_write(&c, STDIO_STREAM_ERR, "source: ");
    child_write(&c, STDIO_STREAM_ERR, err);
    child_write(&c, STDIO_STREAM_OUT, "__DBT_x:1\n");

    console_t k = {0};
    const duneos_stdio_drain_ops_t ops = { con_lock, con_unlock, con_emit, &k };
    duneos_stdio_drain(&c.order, &c.out, &c.err, &ops);

    char want[512];
    int w = snprintf(want, sizeof(want), "first\nsource: %s__DBT_x:1\n", err);
    CHECK_INT(k.len, w);
    CHECK(memcmp(k.console, want, (size_t)w) == 0);
    k.console[k.len] = 0;
    const char *sent = strstr(k.console, "__DBT_x");
    CHECK(sent != NULL && sent > k.console && sent[-1] == '\n');
    CHECK_INT(c.order.cnt, 0);
    CHECK_INT(c.out.len, 0);
    CHECK_INT(c.err.len, 0);
}

static void test_order_log_full_would_block_and_loses_nothing(void)
{
    child_t c;
    child_init(&c);
    for (int i = 0; i < DUNEOS_STDIO_ORDER_RUNS; i++)
        child_write(&c, (duneos_stdio_stream_t)(i & 1), "x");
    CHECK_INT(duneos_stdio_push(&c.order, &c.out, STDIO_STREAM_OUT, "y", 1, true), -EAGAIN);
    CHECK_INT(c.out.len, DUNEOS_STDIO_ORDER_RUNS / 2);

    console_t k = {0};
    const duneos_stdio_drain_ops_t ops = { con_lock, con_unlock, con_emit, &k };
    duneos_stdio_drain(&c.order, &c.out, &c.err, &ops);
    CHECK_INT(k.len, DUNEOS_STDIO_ORDER_RUNS);
    CHECK_INT(duneos_stdio_push(&c.order, &c.out, STDIO_STREAM_OUT, "y", 1, true), 1);

    child_t d;
    child_init(&d);
    for (int i = 0; i < 100; i++) child_write(&d, STDIO_STREAM_ERR, "z");
    CHECK_INT(d.order.cnt, 1);
}

static void test_order_dropped_with_no_reader(void)
{
    child_t c;
    child_init(&c);
    CHECK_INT(duneos_stdio_push(&c.order, &c.err, STDIO_STREAM_ERR, "gone", 4, false), 4);
    CHECK_INT(c.order.cnt, 0);
    CHECK_INT(c.err.len, 0);
}

int main(void)
{
    test_drain_keeps_write_order();
    test_order_log_full_would_block_and_loses_nothing();
    test_order_dropped_with_no_reader();
    test_long_stream_slow_reader();
    test_order_across_wraparound();
    test_capacity_bound();
    test_full_with_reader_would_block();
    test_no_reader_drops();
    test_pull();
    return t_report("test_stdout_relay");
}
