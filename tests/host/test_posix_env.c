/*
 * POSIX-04 AC5 — the block a parent hands its child, from the shipped
 * posix_env.c: encode, decode, the 512 byte bound.
 */
#include <errno.h>
#include <stdint.h>
#include <string.h>

#include "duneos/posix_env.h"
#include "tassert.h"

static void test_round_trip_keeps_order_and_values(void)
{
    char *env[] = { "A=1", "PATH=/bin:/sd/bin", "EMPTY=", NULL };
    uint8_t blk[DUNEOS_ENV_MAX];
    size_t len = 0;
    CHECK_INT(duneos_env_encode(env, blk, sizeof(blk), &len), 0);
    CHECK_INT(len, 4 + 18 + 7);

    const char *out[8];
    size_t n = 99;
    CHECK_INT(duneos_env_decode(blk, len, out, 8, &n), 0);
    CHECK_INT(n, 3);
    CHECK_STR(out[0], "A=1");
    CHECK_STR(out[1], "PATH=/bin:/sd/bin");
    CHECK_STR(out[2], "EMPTY=");
}

static void test_empty_environment_is_an_empty_block(void)
{
    char *env[] = { NULL };
    uint8_t blk[DUNEOS_ENV_MAX];
    size_t len = 99, n = 99;
    CHECK_INT(duneos_env_encode(env, blk, sizeof(blk), &len), 0);
    CHECK_INT(len, 0);
    const char *out[2] = { "x", "y" };
    CHECK_INT(duneos_env_decode(blk, len, out, 2, &n), 0);
    CHECK_INT(n, 0);

    CHECK_INT(duneos_env_encode(NULL, blk, sizeof(blk), &len), 0);
    CHECK_INT(len, 0);
}

/* "N=" + filler + NUL entries summing to `total` bytes encoded. */
static int encode_total(size_t total, size_t *len)
{
    static char e1[260], e2[260];
    char *env[] = { e1, e2, NULL };
    size_t first = total / 2, second = total - first;
    memset(e1, 'x', sizeof(e1));
    memset(e2, 'y', sizeof(e2));
    e1[0] = 'A'; e1[1] = '=';
    e2[0] = 'B'; e2[1] = '=';
    e1[first - 1] = '\0';
    e2[second - 1] = '\0';
    uint8_t blk[DUNEOS_ENV_MAX];
    return duneos_env_encode(env, blk, sizeof(blk), len);
}

static void test_the_bound_is_512_bytes(void)
{
    size_t len = 0;
    CHECK_INT(encode_total(DUNEOS_ENV_MAX, &len), 0);
    CHECK_INT(len, DUNEOS_ENV_MAX);
    CHECK_INT(encode_total(DUNEOS_ENV_MAX + 1, &len), -E2BIG);
}

static void test_an_entry_without_an_equal_sign_is_refused(void)
{
    char *env[] = { "A=1", "NOEQUALS", NULL };
    uint8_t blk[DUNEOS_ENV_MAX];
    size_t len = 0;
    CHECK_INT(duneos_env_encode(env, blk, sizeof(blk), &len), -EINVAL);
    char *empty[] = { "", NULL };
    CHECK_INT(duneos_env_encode(empty, blk, sizeof(blk), &len), -EINVAL);
}

static void test_a_truncated_block_decodes_to_no_entries(void)
{
    const uint8_t blk[] = { 'A', '=', '1', '\0', 'B', '=', '2' };
    const char *out[4];
    size_t n = 99;
    CHECK_INT(duneos_env_decode(blk, sizeof(blk), out, 4, &n), -EINVAL);
    CHECK_INT(n, 0);

    const uint8_t noeq[] = { 'A', 'B', '\0' };
    CHECK_INT(duneos_env_decode(noeq, sizeof(noeq), out, 4, &n), -EINVAL);
    CHECK_INT(n, 0);
}

static void test_more_entries_than_the_caller_holds_is_refused(void)
{
    const uint8_t blk[] = { 'A', '=', '\0', 'B', '=', '\0' };
    const char *out[1];
    size_t n = 99;
    CHECK_INT(duneos_env_decode(blk, sizeof(blk), out, 1, &n), -E2BIG);
    CHECK_INT(n, 0);
}

static void test_a_block_over_the_bound_is_refused(void)
{
    uint8_t blk[DUNEOS_ENV_MAX + 2];
    memset(blk, 'a', sizeof(blk));
    blk[1] = '=';
    blk[sizeof(blk) - 1] = '\0';
    size_t n;
    CHECK_INT(duneos_env_decode(blk, sizeof(blk), NULL, 8, &n), -EINVAL);
}

int main(void)
{
    test_round_trip_keeps_order_and_values();
    test_empty_environment_is_an_empty_block();
    test_the_bound_is_512_bytes();
    test_an_entry_without_an_equal_sign_is_refused();
    test_a_truncated_block_decodes_to_no_entries();
    test_more_entries_than_the_caller_holds_is_refused();
    test_a_block_over_the_bound_is_refused();
    return t_report("test_posix_env");
}
