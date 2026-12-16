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

int main(void)
{
    test_long_stream_slow_reader();
    test_order_across_wraparound();
    test_capacity_bound();
    test_full_with_reader_would_block();
    test_no_reader_drops();
    test_pull();
    return t_report("test_stdout_relay");
}
