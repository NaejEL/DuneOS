/*
 * kernel/duneos_kernel/include/duneos/tmpfs_store.h — the chunked file store
 * behind /tmp (TMPFS-01), compiled from the shipped header with a fake heap
 * that can run out.
 */

#include <stdint.h>
#include <stdlib.h>

#include "duneos/chunk_pool.h"
#include "duneos/tmpfs_store.h"
#include "tassert.h"

static size_t g_heap;
static int    g_live;
static size_t g_largest;

static void *fake_alloc(size_t size)
{
    if (size > g_heap) return NULL;
    if (size > g_largest) g_largest = size;
    g_heap -= size;
    g_live++;
    return malloc(size);
}

static void fake_release(void *p)
{
    g_heap += sizeof(tmpfs_chunk_t);
    g_live--;
    free(p);
}

static size_t fake_free(void) { return g_heap; }

static tmpfs_store_ops_t ops(size_t reserve)
{
    tmpfs_store_ops_t o = { fake_alloc, fake_release, fake_free, reserve, NULL, NULL };
    return o;
}

static void reset_heap(size_t bytes)
{
    g_heap = bytes;
    g_live = 0;
    g_largest = 0;
}

static size_t put(tmpfs_file_t *f, size_t pos, const void *b, size_t n,
                  const tmpfs_store_ops_t *o)
{
    int err;
    return tmpfs_file_write(f, pos, b, n, o, &err);
}

static uint8_t pattern(size_t i) { return (uint8_t)((i * 31u + (i >> 8)) & 0xffu); }

static void test_boundary_write(void)
{
    reset_heap(1u << 20);
    tmpfs_store_ops_t o = ops(0);
    tmpfs_file_t f = {0};
    uint8_t in[TMPFS_CHUNK_DATA * 2 + 100], out[sizeof(in)];
    for (size_t i = 0; i < sizeof(in); i++) in[i] = pattern(i);

    CHECK_INT(put(&f, 0, in, TMPFS_CHUNK_DATA - 10, &o), TMPFS_CHUNK_DATA - 10);
    CHECK_INT(f.nchunks, 1);
    CHECK_INT(put(&f, TMPFS_CHUNK_DATA - 10, in + TMPFS_CHUNK_DATA - 10, 20, &o), 20);
    CHECK_INT(f.nchunks, 2);
    CHECK_INT(put(&f, TMPFS_CHUNK_DATA + 10, in + TMPFS_CHUNK_DATA + 10,
                  sizeof(in) - TMPFS_CHUNK_DATA - 10, &o),
              sizeof(in) - TMPFS_CHUNK_DATA - 10);
    CHECK_INT(f.size, sizeof(in));
    CHECK_INT(f.nchunks, 3);
    CHECK_INT(tmpfs_file_read(&f, 0, out, sizeof(out)), sizeof(in));
    CHECK(memcmp(in, out, sizeof(in)) == 0);
    tmpfs_file_clear(&f, &o);
    CHECK_INT(g_live, 0);
}

static void test_big_file_odd_pieces(void)
{
    enum { TOTAL = 100 * 1024 };
    reset_heap(1u << 20);
    tmpfs_store_ops_t o = ops(0);
    tmpfs_file_t f = {0};
    uint8_t *in = malloc(TOTAL), *out = malloc(TOTAL);
    for (size_t i = 0; i < TOTAL; i++) in[i] = pattern(i);

    static const size_t odd[] = { 1, 7, 251, 2039, 2040, 2041, 4093, 13, 509 };
    size_t pos = 0, k = 0;
    while (pos < TOTAL) {
        size_t n = odd[k++ % (sizeof(odd) / sizeof(odd[0]))];
        if (n > TOTAL - pos) n = TOTAL - pos;
        CHECK_INT(put(&f, pos, in + pos, n, &o), n);
        pos += n;
    }
    CHECK_INT(f.size, TOTAL);
    CHECK_INT(g_largest, sizeof(tmpfs_chunk_t));

    size_t got = 0, rd = 0;
    while (got < TOTAL) {
        size_t n = tmpfs_file_read(&f, got, out + got, 777);
        if (n == 0) break;
        got += n;
        rd++;
    }
    CHECK_INT(got, TOTAL);
    CHECK(rd > 100);
    CHECK(memcmp(in, out, TOTAL) == 0);
    CHECK_INT(tmpfs_file_read(&f, TOTAL, out, 10), 0);
    tmpfs_file_clear(&f, &o);
    CHECK_INT(g_live, 0);
    free(in);
    free(out);
}

static void test_seek_overwrite(void)
{
    reset_heap(1u << 20);
    tmpfs_store_ops_t o = ops(0);
    tmpfs_file_t f = {0};
    uint8_t base[3 * TMPFS_CHUNK_DATA];
    memset(base, 'a', sizeof(base));
    put(&f, 0, base, sizeof(base), &o);

    size_t at = TMPFS_CHUNK_DATA - 3;
    CHECK_INT(put(&f, at, "XXXXXX", 6, &o), 6);
    CHECK_INT(f.size, sizeof(base));
    CHECK_INT(f.nchunks, 3);
    uint8_t out[16];
    CHECK_INT(tmpfs_file_read(&f, at - 2, out, 10), 10);
    CHECK(memcmp(out, "aaXXXXXXaa", 10) == 0);

    CHECK_INT(put(&f, sizeof(base) - 2, "YYYY", 4, &o), 4);
    CHECK_INT(f.size, sizeof(base) + 2);

    size_t gap = sizeof(base) + 5000;
    CHECK_INT(put(&f, gap, "Z", 1, &o), 1);
    CHECK_INT(f.size, gap + 1);
    uint8_t z[8];
    CHECK_INT(tmpfs_file_read(&f, gap - 4, z, 5), 5);
    CHECK(memcmp(z, "\0\0\0\0Z", 5) == 0);
    tmpfs_file_clear(&f, &o);
}

static void test_truncate(void)
{
    reset_heap(1u << 20);
    tmpfs_store_ops_t o = ops(0);
    tmpfs_file_t f = {0};
    uint8_t buf[5000];
    memset(buf, 'q', sizeof(buf));
    put(&f, 0, buf, sizeof(buf), &o);
    CHECK_INT(g_live, 3);
    tmpfs_file_clear(&f, &o);
    CHECK_INT(f.size, 0);
    CHECK_INT(f.nchunks, 0);
    CHECK(f.head == NULL && f.tail == NULL);
    CHECK_INT(g_live, 0);
    CHECK_INT(tmpfs_file_read(&f, 0, buf, 10), 0);
    CHECK_INT(put(&f, 0, "hi", 2, &o), 2);
    CHECK_INT(f.nchunks, 1);
    tmpfs_file_clear(&f, &o);
}

static void test_shrink_restores_size(void)
{
    reset_heap(1u << 20);
    tmpfs_store_ops_t o = ops(0);
    tmpfs_file_t f = {0};
    uint8_t buf[3 * TMPFS_CHUNK_DATA];
    memset(buf, 'k', sizeof(buf));
    put(&f, 0, buf, 100, &o);
    put(&f, 100, buf, sizeof(buf), &o);
    CHECK_INT(f.nchunks, 4);

    tmpfs_file_truncate(&f, 100, &o);
    CHECK_INT(f.size, 100);
    CHECK_INT(f.nchunks, 1);
    CHECK_INT(g_live, 1);
    CHECK(f.tail == f.head && f.head->next == NULL);
    for (size_t i = 100; i < TMPFS_CHUNK_DATA; i++) CHECK_INT(f.head->data[i], 0);

    tmpfs_file_truncate(&f, 5000, &o);
    CHECK_INT(f.size, 100);

    CHECK_INT(put(&f, 100, "ab", 2, &o), 2);
    uint8_t out[2];
    tmpfs_file_read(&f, 100, out, 2);
    CHECK(memcmp(out, "ab", 2) == 0);

    tmpfs_file_truncate(&f, 0, &o);
    CHECK_INT(f.size, 0);
    CHECK(f.head == NULL);
    CHECK_INT(g_live, 0);
}

static void test_append(void)
{
    reset_heap(1u << 20);
    tmpfs_store_ops_t o = ops(0);
    tmpfs_file_t f = {0};
    uint8_t chunk[TMPFS_CHUNK_DATA - 1];
    memset(chunk, 'a', sizeof(chunk));
    put(&f, 0, chunk, sizeof(chunk), &o);
    put(&f, f.size, "bc", 2, &o);
    put(&f, f.size, "d", 1, &o);
    CHECK_INT(f.size, TMPFS_CHUNK_DATA + 2);
    CHECK_INT(f.nchunks, 2);
    uint8_t out[5];
    CHECK_INT(tmpfs_file_read(&f, sizeof(chunk), out, 4), 3);
    CHECK(memcmp(out, "bcd", 3) == 0);
    CHECK_INT(tmpfs_file_read(&f, sizeof(chunk) - 1, out, 5), 4);
    tmpfs_file_clear(&f, &o);
}

static void test_alloc_failure(void)
{
    tmpfs_store_ops_t o = ops(0);
    tmpfs_file_t f = {0};
    uint8_t in[4 * TMPFS_CHUNK_DATA], out[sizeof(in)];
    for (size_t i = 0; i < sizeof(in); i++) in[i] = pattern(i);

    reset_heap(2 * sizeof(tmpfs_chunk_t));
    int err = 0;
    size_t n = tmpfs_file_write(&f, 0, in, sizeof(in), &o, &err);
    CHECK_INT(n, 2 * TMPFS_CHUNK_DATA);
    CHECK_INT(err, 0);
    CHECK_INT(f.size, 2 * TMPFS_CHUNK_DATA);
    CHECK_INT(tmpfs_file_read(&f, 0, out, sizeof(out)), 2 * TMPFS_CHUNK_DATA);
    CHECK(memcmp(in, out, 2 * TMPFS_CHUNK_DATA) == 0);

    n = tmpfs_file_write(&f, f.size, in, 10, &o, &err);
    CHECK_INT(n, 0);
    CHECK_INT(err, ENOSPC);
    CHECK_INT(f.size, 2 * TMPFS_CHUNK_DATA);
    CHECK_INT(tmpfs_file_read(&f, 0, out, sizeof(out)), 2 * TMPFS_CHUNK_DATA);

    g_heap += sizeof(tmpfs_chunk_t);
    n = tmpfs_file_write(&f, f.size - 5, in, 20, &o, &err);
    CHECK_INT(n, 20);
    tmpfs_file_clear(&f, &o);
    CHECK_INT(g_live, 0);
}

static void test_reserve_floor(void)
{
    enum { RESERVE = 8 * 1024 };
    tmpfs_store_ops_t o = ops(RESERVE);
    tmpfs_file_t f = {0};
    uint8_t buf[TMPFS_CHUNK_DATA];
    memset(buf, 'r', sizeof(buf));

    reset_heap(RESERVE + 3 * sizeof(tmpfs_chunk_t));
    size_t total = 0;
    int err = 0;
    for (;;) {
        size_t n = tmpfs_file_write(&f, total, buf, sizeof(buf), &o, &err);
        if (n == 0) break;
        total += n;
    }
    CHECK_INT(err, ENOSPC);
    CHECK_INT(total, 3 * TMPFS_CHUNK_DATA);
    CHECK(g_heap >= (size_t)RESERVE);
    CHECK_INT(f.size, total);
    tmpfs_file_clear(&f, &o);
    CHECK_INT(g_heap, RESERVE + 3 * sizeof(tmpfs_chunk_t));
}

/* The klog ring is 16 KiB and `klog | grep` stores the whole dump in the
 * pipeline scratch: the board's free heap, less the 32 KiB reserve, is all
 * /tmp may use (SHELL-BG-01 board run, CardPuter with services running). */
static void test_klog_dump_needs_free_heap(void)
{
    enum { RESERVE = 32 * 1024, DUMP = 16 * 1024 + 1200 };
    tmpfs_store_ops_t o = ops(RESERVE);
    static uint8_t dump[DUMP];
    memset(dump, 'k', sizeof(dump));

    tmpfs_file_t small = {0};
    reset_heap(RESERVE + 6 * TMPFS_CHUNK_BYTES);
    size_t wrote = put(&small, 0, dump, sizeof(dump), &o);
    CHECK(wrote < sizeof(dump));
    tmpfs_file_clear(&small, &o);
    CHECK_INT(g_live, 0);

    tmpfs_file_t whole = {0};
    reset_heap(RESERVE + (DUMP / TMPFS_CHUNK_DATA + 2) * TMPFS_CHUNK_BYTES);
    CHECK_INT(put(&whole, 0, dump, sizeof(dump), &o), sizeof(dump));
    tmpfs_file_clear(&whole, &o);
}

/* RAM-02: a published state file is rewritten while free heap is under the
 * reserve, so O_TRUNC must not hand its chunk back. */
static void test_reset_keeps_first_chunk_below_reserve(void)
{
    enum { RESERVE = 32 * 1024 };
    tmpfs_store_ops_t o = ops(RESERVE);
    tmpfs_file_t f = {0};
    uint8_t in[TMPFS_CHUNK_DATA], out[TMPFS_CHUNK_DATA];
    memset(in, 'a', sizeof(in));

    reset_heap(RESERVE + 4 * sizeof(tmpfs_chunk_t));
    CHECK_INT(put(&f, 0, in, sizeof(in), &o), sizeof(in));
    CHECK_INT(g_live, 1);

    g_heap = RESERVE - 1;
    int live_before = g_live;
    size_t heap_before = g_heap;

    tmpfs_file_reset(&f, &o);
    CHECK_INT(f.size, 0);
    CHECK_INT(f.nchunks, 1);
    CHECK_INT(g_live, live_before);
    CHECK_INT(g_heap, heap_before);

    memset(in, 'b', 100);
    CHECK_INT(put(&f, 0, in, 100, &o), 100);
    CHECK_INT(g_live, live_before);
    CHECK_INT(g_heap, heap_before);
    CHECK_INT(f.size, 100);
    CHECK_INT(tmpfs_file_read(&f, 0, out, sizeof(out)), 100);
    CHECK(memcmp(out, in, 100) == 0);

    for (size_t i = 100; i < TMPFS_CHUNK_DATA; i++) CHECK_INT(f.head->data[i], 0);
    CHECK_INT(put(&f, 200, "z", 1, &o), 1);
    CHECK_INT(tmpfs_file_read(&f, 100, out, 100), 100);
    for (size_t i = 0; i < 100; i++) CHECK_INT(out[i], 0);

    tmpfs_file_reset(&f, &o);
    CHECK_INT(tmpfs_file_read(&f, 0, out, 10), 0);
    CHECK_INT(f.size, 0);
    for (size_t i = 0; i < TMPFS_CHUNK_DATA; i++) CHECK_INT(f.head->data[i], 0);

    tmpfs_file_clear(&f, &o);
    CHECK_INT(g_live, 0);
}

static void test_reset_below_reserve_new_file_still_refused(void)
{
    enum { RESERVE = 32 * 1024 };
    tmpfs_store_ops_t o = ops(RESERVE);
    tmpfs_file_t kept = {0}, fresh = {0};

    reset_heap(RESERVE + sizeof(tmpfs_chunk_t));
    CHECK_INT(put(&kept, 0, "x", 1, &o), 1);
    tmpfs_file_reset(&kept, &o);

    int err = 0;
    CHECK_INT(tmpfs_file_write(&fresh, 0, "y", 1, &o, &err), 0);
    CHECK_INT(err, ENOSPC);
    CHECK(fresh.head == NULL);
    CHECK_INT(put(&kept, 0, "z", 1, &o), 1);
    tmpfs_file_clear(&kept, &o);
}

static void test_reset_drops_the_tail_and_unlink_frees_the_kept_chunk(void)
{
    reset_heap(1u << 20);
    tmpfs_store_ops_t o = ops(0);
    tmpfs_file_t f = {0};
    uint8_t buf[3 * TMPFS_CHUNK_DATA];
    memset(buf, 'k', sizeof(buf));
    put(&f, 0, buf, sizeof(buf), &o);
    CHECK_INT(g_live, 3);

    tmpfs_file_reset(&f, &o);
    CHECK_INT(g_live, 1);
    CHECK(f.head == f.tail && f.head->next == NULL);

    tmpfs_file_clear(&f, &o);
    CHECK_INT(g_live, 0);
    CHECK(f.head == NULL);

    tmpfs_file_reset(&f, &o);
    CHECK_INT(g_live, 0);
}

static void test_chunk_overhead(void)
{
    CHECK_INT(sizeof(tmpfs_chunk_t) <= TMPFS_CHUNK_BYTES, 1);
    CHECK(TMPFS_CHUNK_DATA * 100 >= TMPFS_CHUNK_BYTES * 99);
}

static void test_control_name_predicate(void)
{
    static const char *const yes[] = { ".exec_args", ".exec_args.1", ".exec_args.12345" };
    static const char *const no[] = { ".exec_args.", ".exec_args.1a", ".exec_argsx",
                                      "exec_args", ".pipe0_0", "x.exec_args" };
    for (unsigned i = 0; i < sizeof yes / sizeof yes[0]; i++) CHECK(tmpfs_name_is_control(yes[i]));
    for (unsigned i = 0; i < sizeof no / sizeof no[0]; i++) CHECK(!tmpfs_name_is_control(no[i]));
}

static void test_control_file_dips_below_reserve(void)
{
    const size_t reserve = 32u * 1024u;
    uint8_t buf[300];
    memset(buf, 'a', sizeof buf);

    reset_heap(reserve - 1);
    tmpfs_store_ops_t o = ops(reserve);
    tmpfs_file_t ctl = {0};
    ctl.control = 1;
    tmpfs_file_t data = {0};
    int err = 0;
    CHECK_INT(tmpfs_file_write(&ctl, 0, buf, sizeof buf, &o, &err), sizeof buf);
    CHECK_INT(tmpfs_file_write(&data, 0, buf, sizeof buf, &o, &err), 0);
    CHECK_INT(err, ENOSPC);

    /* a control file growing past its first chunk gets no second one */
    uint8_t big[TMPFS_CHUNK_DATA + 100];
    memset(big, 'b', sizeof big);
    tmpfs_file_clear(&ctl, &o);
    CHECK(ctl.control);
    reset_heap(reserve - 1);
    size_t n = tmpfs_file_write(&ctl, 0, big, sizeof big, &o, &err);
    CHECK_INT(n, TMPFS_CHUNK_DATA);
    CHECK_INT(n < sizeof big, 1);
    CHECK_INT(tmpfs_file_write(&ctl, n, big, 100, &o, &err), 0);
    CHECK_INT(err, ENOSPC);
    tmpfs_file_clear(&ctl, &o);
}

static void test_control_file_keeps_the_floor(void)
{
    uint8_t buf[64] = {0};
    int err = 0;
    reset_heap(sizeof(tmpfs_chunk_t) + TMPFS_CONTROL_FLOOR - 1);
    tmpfs_store_ops_t o = ops(32u * 1024u);
    tmpfs_file_t ctl = {0};
    ctl.control = 1;
    CHECK_INT(tmpfs_file_write(&ctl, 0, buf, sizeof buf, &o, &err), 0);
    CHECK_INT(err, ENOSPC);

    reset_heap(sizeof(tmpfs_chunk_t) + TMPFS_CONTROL_FLOOR);
    CHECK_INT(tmpfs_file_write(&ctl, 0, buf, sizeof buf, &o, &err), sizeof buf);
    tmpfs_file_clear(&ctl, &o);
}

static void test_above_reserve_is_unchanged(void)
{
    const size_t reserve = 32u * 1024u;
    uint8_t buf[64] = {0};
    int err = 0;
    reset_heap(reserve + sizeof(tmpfs_chunk_t));
    tmpfs_store_ops_t o = ops(reserve);
    tmpfs_file_t data = {0};
    tmpfs_file_t ctl = {0};
    ctl.control = 1;
    CHECK_INT(tmpfs_file_write(&data, 0, buf, sizeof buf, &o, &err), sizeof buf);
    reset_heap(reserve + sizeof(tmpfs_chunk_t));
    CHECK_INT(tmpfs_file_write(&ctl, 0, buf, sizeof buf, &o, &err), sizeof buf);
    tmpfs_file_clear(&data, &o);
    tmpfs_file_clear(&ctl, &o);
}

/* RAM-05: a chunk pool in front of the heap. */
#define POOL_CHUNKS 4

static _Alignas(16) uint8_t g_pool_mem[POOL_CHUNKS * TMPFS_CHUNK_BYTES];
static chunk_pool_t g_pool;

static void *fake_pool_alloc(void) { return chunk_pool_alloc(&g_pool); }

static int fake_pool_release(void *p)
{
    if (!chunk_pool_owns(&g_pool, p)) return 0;
    chunk_pool_release(&g_pool, p);
    return 1;
}

static tmpfs_store_ops_t pool_ops(size_t reserve)
{
    tmpfs_store_ops_t o = ops(reserve);
    o.pool_alloc = fake_pool_alloc;
    o.pool_release = fake_pool_release;
    return o;
}

static void reset_pool(void)
{
    CHECK_INT(chunk_pool_init(&g_pool, g_pool_mem, sizeof(g_pool_mem), TMPFS_CHUNK_BYTES), 0);
}

static size_t pool_free(void)
{
    size_t n = 0;
    for (void **c = g_pool.free_head; c; c = *c) n++;
    return n;
}

static void test_pool_chunk_is_granted_below_the_reserve(void)
{
    const size_t reserve = 32u * 1024u;
    uint8_t buf[64] = {0};
    int err = 0;
    reset_heap(1000);
    reset_pool();
    tmpfs_store_ops_t o = pool_ops(reserve);
    tmpfs_file_t f = {0};
    CHECK_INT(tmpfs_file_write(&f, 0, buf, sizeof buf, &o, &err), sizeof buf);
    CHECK(chunk_pool_owns(&g_pool, f.head));
    CHECK_INT(g_live, 0);
    CHECK_INT(pool_free(), POOL_CHUNKS - 1);
    tmpfs_file_clear(&f, &o);
    CHECK_INT(pool_free(), POOL_CHUNKS);
}

static void test_pool_chunks_are_zeroed_when_reused(void)
{
    uint8_t buf[TMPFS_CHUNK_DATA];
    int err = 0;
    memset(buf, 0xAB, sizeof buf);
    reset_heap(1u << 20);
    reset_pool();
    tmpfs_store_ops_t o = pool_ops(0);
    tmpfs_file_t f = {0};
    CHECK_INT(tmpfs_file_write(&f, 0, buf, sizeof buf, &o, &err), sizeof buf);
    tmpfs_file_clear(&f, &o);
    tmpfs_file_t g = {0};
    CHECK_INT(tmpfs_file_write(&g, 10, "x", 1, &o, &err), 1);
    uint8_t out[11];
    CHECK_INT(tmpfs_file_read(&g, 0, out, sizeof out), sizeof out);
    for (int i = 0; i < 10; i++) CHECK_INT(out[i], 0);
    tmpfs_file_clear(&g, &o);
}

static void test_a_full_pool_falls_back_to_the_heap_under_the_reserve(void)
{
    const size_t reserve = 8u * 1024u;
    static uint8_t in[(POOL_CHUNKS + 3) * TMPFS_CHUNK_DATA];
    int err = 0;
    for (size_t i = 0; i < sizeof in; i++) in[i] = pattern(i);
    reset_heap(reserve + sizeof(tmpfs_chunk_t));
    reset_pool();
    tmpfs_store_ops_t o = pool_ops(reserve);
    tmpfs_file_t f = {0};

    size_t n = tmpfs_file_write(&f, 0, in, sizeof in, &o, &err);
    CHECK_INT(n, (POOL_CHUNKS + 1) * TMPFS_CHUNK_DATA);
    CHECK_INT(f.nchunks, POOL_CHUNKS + 1);
    CHECK_INT(g_live, 1);
    CHECK_INT(pool_free(), 0);

    static uint8_t out[sizeof in];
    CHECK_INT(tmpfs_file_read(&f, 0, out, sizeof out), n);
    CHECK(memcmp(in, out, n) == 0);

    CHECK_INT(tmpfs_file_write(&f, n, in, 10, &o, &err), 0);
    CHECK_INT(err, ENOSPC);

    tmpfs_file_clear(&f, &o);
    CHECK_INT(g_live, 0);
    CHECK_INT(pool_free(), POOL_CHUNKS);
}

static void test_the_control_floor_still_serves_the_first_chunk_when_the_pool_is_full(void)
{
    uint8_t buf[64] = {0};
    int err = 0;
    reset_heap(TMPFS_CONTROL_FLOOR + sizeof(tmpfs_chunk_t));
    reset_pool();
    while (chunk_pool_alloc(&g_pool)) {}
    tmpfs_store_ops_t o = pool_ops(32u * 1024u);
    tmpfs_file_t ctl = {0};
    ctl.control = 1;
    CHECK_INT(tmpfs_file_write(&ctl, 0, buf, sizeof buf, &o, &err), sizeof buf);
    CHECK_INT(g_live, 1);
    tmpfs_file_clear(&ctl, &o);

    reset_heap(TMPFS_CONTROL_FLOOR + sizeof(tmpfs_chunk_t) - 1);
    tmpfs_file_t ctl2 = {0};
    ctl2.control = 1;
    CHECK_INT(tmpfs_file_write(&ctl2, 0, buf, sizeof buf, &o, &err), 0);
    CHECK_INT(err, ENOSPC);
}

static void test_each_chunk_is_released_to_its_origin(void)
{
    static uint8_t in[(POOL_CHUNKS + 2) * TMPFS_CHUNK_DATA];
    int err = 0;
    reset_heap(1u << 20);
    reset_pool();
    tmpfs_store_ops_t o = pool_ops(0);
    tmpfs_file_t f = {0};
    CHECK_INT(tmpfs_file_write(&f, 0, in, sizeof in, &o, &err), sizeof in);
    CHECK_INT(g_live, 2);

    tmpfs_file_truncate(&f, TMPFS_CHUNK_DATA * 3, &o);
    CHECK_INT(g_live, 0);
    CHECK_INT(pool_free(), 1);

    tmpfs_file_reset(&f, &o);
    CHECK_INT(f.nchunks, 1);
    CHECK_INT(pool_free(), POOL_CHUNKS - 1);

    tmpfs_file_clear(&f, &o);
    CHECK_INT(pool_free(), POOL_CHUNKS);
    CHECK_INT(g_live, 0);
}

static void test_without_a_pool_the_ops_behave_as_before(void)
{
    uint8_t buf[64] = {0};
    int err = 0;
    reset_heap(1u << 20);
    tmpfs_store_ops_t o = ops(0);
    CHECK(o.pool_alloc == NULL);
    CHECK(o.pool_release == NULL);
    tmpfs_file_t f = {0};
    CHECK_INT(tmpfs_file_write(&f, 0, buf, sizeof buf, &o, &err), sizeof buf);
    CHECK_INT(g_live, 1);
    tmpfs_file_clear(&f, &o);
    CHECK_INT(g_live, 0);
}

int main(void)
{
    test_boundary_write();
    test_big_file_odd_pieces();
    test_seek_overwrite();
    test_truncate();
    test_shrink_restores_size();
    test_append();
    test_alloc_failure();
    test_reserve_floor();
    test_klog_dump_needs_free_heap();
    test_reset_keeps_first_chunk_below_reserve();
    test_reset_below_reserve_new_file_still_refused();
    test_reset_drops_the_tail_and_unlink_frees_the_kept_chunk();
    test_chunk_overhead();
    test_control_name_predicate();
    test_control_file_dips_below_reserve();
    test_control_file_keeps_the_floor();
    test_above_reserve_is_unchanged();
    test_pool_chunk_is_granted_below_the_reserve();
    test_pool_chunks_are_zeroed_when_reused();
    test_a_full_pool_falls_back_to_the_heap_under_the_reserve();
    test_the_control_floor_still_serves_the_first_chunk_when_the_pool_is_full();
    test_each_chunk_is_released_to_its_origin();
    test_without_a_pool_the_ops_behave_as_before();
    return t_report("test_tmpfs_store");
}
