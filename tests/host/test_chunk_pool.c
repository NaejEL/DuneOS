/*
 * duneos/chunk_pool.h — the fixed pool behind /tmp's first chunks (RAM-05), compiled from the
 * shipped header over a 16 KB block like the one the ESP32-S3 reserves.
 */

#include <stdint.h>

#include "duneos/chunk_pool.h"
#include "tassert.h"

#define BLOCK 16384u
#define CHUNK 2048u

static _Alignas(16) uint8_t g_block[BLOCK];

static int free_count(const chunk_pool_t *p)
{
    int n = 0;
    for (void **c = p->free_head; c; c = *c) n++;
    return n;
}

static void test_a_16k_block_holds_exactly_8_chunks(void)
{
    chunk_pool_t p;
    CHECK_INT(chunk_pool_init(&p, g_block, BLOCK, CHUNK), 0);
    CHECK_INT(p.count, 8);
    void *got[9];
    for (int i = 0; i < 8; i++) {
        got[i] = chunk_pool_alloc(&p);
        CHECK(got[i] != NULL);
        CHECK(chunk_pool_owns(&p, got[i]));
        CHECK_INT(((uint8_t *)got[i] - g_block) % CHUNK, 0);
        for (int j = 0; j < i; j++) CHECK(got[i] != got[j]);
    }
    got[8] = chunk_pool_alloc(&p);
    CHECK(got[8] == NULL);
    for (int i = 0; i < 8; i++) CHECK_INT(chunk_pool_release(&p, got[i]), 0);
    CHECK_INT(free_count(&p), 8);
}

static void test_a_freed_chunk_is_reused(void)
{
    chunk_pool_t p;
    CHECK_INT(chunk_pool_init(&p, g_block, BLOCK, CHUNK), 0);
    void *a = chunk_pool_alloc(&p);
    void *b = chunk_pool_alloc(&p);
    CHECK_INT(chunk_pool_release(&p, a), 0);
    CHECK(chunk_pool_alloc(&p) == a);
    CHECK(chunk_pool_alloc(&p) != b);
}

static void test_a_foreign_pointer_is_refused(void)
{
    chunk_pool_t p;
    CHECK_INT(chunk_pool_init(&p, g_block, BLOCK, CHUNK), 0);
    uint8_t outside[64];
    CHECK_INT(chunk_pool_owns(&p, outside), 0);
    CHECK_INT(chunk_pool_release(&p, outside), -EINVAL);
    CHECK_INT(chunk_pool_owns(&p, g_block + BLOCK), 0);
    CHECK_INT(chunk_pool_release(&p, g_block + BLOCK), -EINVAL);
    CHECK_INT(free_count(&p), 8);
}

static void test_a_misaligned_pointer_is_refused(void)
{
    chunk_pool_t p;
    CHECK_INT(chunk_pool_init(&p, g_block, BLOCK, CHUNK), 0);
    void *a = chunk_pool_alloc(&p);
    CHECK_INT(chunk_pool_release(&p, (uint8_t *)a + 8), -EINVAL);
    CHECK_INT(chunk_pool_release(&p, (uint8_t *)a + CHUNK - 1), -EINVAL);
    CHECK_INT(free_count(&p), 7);
    CHECK_INT(chunk_pool_release(&p, a), 0);
    CHECK_INT(free_count(&p), 8);
}

static void test_a_double_free_is_refused_and_the_list_survives(void)
{
    chunk_pool_t p;
    CHECK_INT(chunk_pool_init(&p, g_block, BLOCK, CHUNK), 0);
    void *a = chunk_pool_alloc(&p);
    void *b = chunk_pool_alloc(&p);
    CHECK_INT(chunk_pool_release(&p, a), 0);
    CHECK_INT(chunk_pool_release(&p, a), -EALREADY);
    CHECK_INT(chunk_pool_release(&p, b), 0);
    CHECK_INT(chunk_pool_release(&p, b), -EALREADY);
    CHECK_INT(free_count(&p), 8);
    void *seen[8];
    for (int i = 0; i < 8; i++) {
        seen[i] = chunk_pool_alloc(&p);
        CHECK(seen[i] != NULL);
        for (int j = 0; j < i; j++) CHECK(seen[i] != seen[j]);
    }
    CHECK(chunk_pool_alloc(&p) == NULL);
}

static void test_an_unusable_block_is_refused(void)
{
    chunk_pool_t p;
    CHECK_INT(chunk_pool_init(&p, NULL, BLOCK, CHUNK), -EINVAL);
    CHECK_INT(chunk_pool_init(&p, g_block, CHUNK - 1, CHUNK), -EINVAL);
    CHECK_INT(chunk_pool_init(&p, g_block + 1, BLOCK, CHUNK), -EINVAL);
    CHECK_INT(chunk_pool_init(&p, g_block, BLOCK, 3), -EINVAL);
    CHECK(chunk_pool_alloc(&p) == NULL);
    CHECK_INT(chunk_pool_owns(&p, g_block), 0);
}

int main(void)
{
    test_a_16k_block_holds_exactly_8_chunks();
    test_a_freed_chunk_is_reused();
    test_a_foreign_pointer_is_refused();
    test_a_misaligned_pointer_is_refused();
    test_a_double_free_is_refused_and_the_list_survives();
    test_an_unusable_block_is_refused();
    return t_report("test_chunk_pool");
}
