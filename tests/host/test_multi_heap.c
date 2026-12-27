/* The heap API of the kernel's pools, over kernel/duneos_posix's two kinds and (MULTI_HEAP_DHEAP) over lib/heap: random
 * work against a model that owns the contents of every block. */
#include <stdint.h>
#include <stdlib.h>

#include "multi_heap.h"
#include "tassert.h"

#define SLOTS 64

#ifdef MULTI_HEAP_DHEAP
#include "duneos/dheap_report.h"
static unsigned s_refused;
void dheap_refused(const char *what, const void *p, dheap_error_t why) { (void)what; (void)p; (void)why; s_refused++; }
#endif

static uint32_t s_seed;

static uint32_t rnd(uint32_t n)
{
    s_seed = s_seed * 1664525u + 1013904223u;
    return (s_seed >> 8) % n;
}

typedef struct { uint8_t *p; size_t n; uint8_t fill; } slot_t;

static int intact(const slot_t *s)
{
    for (size_t i = 0; i < s->n; i++)
        if (s->p[i] != s->fill) return 0;
    return 1;
}

static void fill(slot_t *s)
{
    s->fill = (uint8_t)rnd(256);
    memset(s->p, s->fill, s->n);
}

static void exercise(size_t bytes, size_t biggest, uint32_t seed)
{
    s_seed = seed;
    uint8_t *mem = aligned_alloc(16, bytes + 32);
    memset(mem, 0xA5, bytes + 32);
    multi_heap_handle_t h = multi_heap_register(mem + 8, bytes);
    CHECK(h != NULL);
    size_t empty = multi_heap_free_size(h);
    slot_t s[SLOTS] = { 0 };
    int bad = 0;
    for (int step = 0; step < 40000; step++) {
        slot_t *x = &s[rnd(SLOTS)];
        if (x->p && !intact(x)) bad++;
        if (!x->p) {
            size_t align = rnd(4) ? 0 : (size_t)16u << rnd(4);
            x->n = 1 + rnd((uint32_t)biggest);
            x->p = align ? multi_heap_aligned_alloc(h, x->n, align) : multi_heap_malloc(h, x->n);
            if (!x->p) continue;
            if ((uintptr_t)x->p % (align ? align : 4u)) bad++;
            if (x->p < mem + 8 || x->p + x->n > mem + 8 + bytes) bad++;
            if (multi_heap_get_allocated_size(h, x->p) < x->n) bad++;
            fill(x);
        } else if (rnd(3)) {
            multi_heap_free(h, x->p);
            x->p = NULL;
        } else {
            size_t n = 1 + rnd((uint32_t)biggest), keep = n < x->n ? n : x->n;
            uint8_t *q = multi_heap_realloc(h, x->p, n);
            if (!q) continue;
            for (size_t i = 0; i < keep; i++)
                if (q[i] != x->fill) { bad++; break; }
            x->p = q;
            x->n = n;
            fill(x);
        }
        if (step % 64 == 0 && !multi_heap_check(h, false)) bad++;
    }
    CHECK_INT(bad, 0);
    for (int i = 0; i < SLOTS; i++) multi_heap_free(h, s[i].p);
    CHECK(multi_heap_check(h, false));
    CHECK_INT(multi_heap_free_size(h), empty);
    multi_heap_info_t info;
    multi_heap_get_info(h, &info);
#ifdef MULTI_HEAP_DHEAP                                    /* the blocks are not counted, the word in front of one is */
    CHECK_INT(info.total_allocated_bytes, 0);
    CHECK_INT(info.largest_free_block + 4, empty);
    CHECK_INT(s_refused, 0);
#else
    CHECK_INT(info.allocated_blocks, 0);
    CHECK_INT(info.free_blocks, 1);
    CHECK_INT(info.largest_free_block, empty);
#endif
    CHECK(info.minimum_free_bytes < empty);
    for (int i = 0; i < 8; i++) CHECK(mem[i] == 0xA5);
    for (size_t i = bytes + 8; i < bytes + 32; i++) CHECK(mem[i] == 0xA5);
    free(mem);
}

static void test_limits(void)
{
    static uint8_t tiny[16], small[256];
    CHECK(multi_heap_register(tiny, sizeof(tiny)) == NULL);
    multi_heap_handle_t h = multi_heap_register(small, sizeof(small));
    CHECK(h != NULL);
    CHECK(multi_heap_malloc(h, 0) == NULL);
    CHECK(multi_heap_malloc(h, 1000) == NULL);
    CHECK(multi_heap_malloc(h, SIZE_MAX - 3) == NULL);
    CHECK(multi_heap_aligned_alloc(h, 8, 24) == NULL);
    void *p = multi_heap_malloc(h, 10);
    CHECK(p != NULL);
    CHECK(multi_heap_realloc(h, p, 0) == NULL);
    multi_heap_free(h, NULL);
    CHECK(multi_heap_check(h, false));
#ifdef MULTI_HEAP_DHEAP
    p = multi_heap_malloc(h, 10);
    multi_heap_free(h, p);
    multi_heap_free(h, p);
    CHECK(multi_heap_realloc(h, p, 20) == NULL);
    CHECK_INT(s_refused, 2);
    CHECK(multi_heap_check(h, false));
    s_refused = 0;
#endif
}

int main(void)
{
    test_limits();
    for (uint32_t seed = 1; seed <= 6; seed++) {
        exercise(8 * 1024, 400, seed);          /* a small pool: the list */
        exercise(32 * 1024 + 4, 3000, seed);
        exercise(256 * 1024, 20000, seed);      /* TLSF */
    }
    return t_report("test_multi_heap");
}
