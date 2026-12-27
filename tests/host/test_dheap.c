/* lib/heap/dheap.c, the source the kernel ships: random work against a model that owns the contents of every block,
 * then the cases a random run does not reach. Built again with DHEAP_DEBUG and with blocks on 8 bytes. */
#include <stdint.h>
#include <stdlib.h>

#include "duneos/dheap.h"
#include "tassert.h"

#define SLOTS     300
#define REGION    300000u
#define MODEL_GAP 64u

static uint32_t s_seed;
static uint8_t s_mem[REGION + 2 * MODEL_GAP] __attribute__((aligned(4096)));
static unsigned s_after_free;

#ifdef DHEAP_DEBUG
void dheap_written_after_free(const void *where) { (void)where; s_after_free++; }
#endif

static uint32_t rnd(uint32_t n)
{
    s_seed = s_seed * 1664525u + 1013904223u;
    return (s_seed >> 8) % n;
}

typedef struct { uint8_t *p; size_t n; uint8_t fill; } slot_t;

static int intact(const slot_t *s, size_t n)
{
    for (size_t i = 0; i < n; i++)
        if (s->p[i] != s->fill) return 0;
    return 1;
}

static void fill(slot_t *s)
{
    s->fill = (uint8_t)rnd(256);
    memset(s->p, s->fill, s->n);
}

static size_t any_size(uint32_t biggest)
{
    return rnd(4) ? 1 + rnd(biggest / 16 + 1) : 1 + rnd(biggest);
}

static unsigned steps_of(dheap_t *h, size_t n, size_t align, void **p)
{
    dheap_steps = 0;
    *p = dheap_alloc(h, n, align);
    return dheap_steps;
}

static void random_work(size_t bytes, uint32_t biggest, unsigned skew, uint32_t seed)
{
    s_seed = seed;
    memset(s_mem, 0xA5, sizeof(s_mem));
    uint8_t *mem = s_mem + MODEL_GAP + skew;
    size_t first = rnd(2) ? bytes : bytes * 3 / 4;
    dheap_t *h = dheap_init(mem, first, bytes - first);
    CHECK(h != NULL);
    slot_t s[SLOTS] = { 0 };
    int bad = 0;
    unsigned most = 0;
    size_t low = dheap_free_bytes(h);
    CHECK_INT(dheap_free_bytes(h), dheap_capacity(h));
    for (int step = 0; step < 60000; step++) {
        if (step == 20000 && first != bytes) CHECK(dheap_join(h, (uintptr_t)mem + bytes));
        slot_t *x = &s[rnd(SLOTS)];
        if (x->p && !intact(x, x->n)) bad++;
        if (!x->p) {
            size_t align = rnd(5) ? 1 : (size_t)8u << rnd(6), largest = dheap_largest(h);
            x->n = any_size(biggest);
            unsigned steps = steps_of(h, x->n, align, (void **)&x->p);
            if (steps > most) most = steps;
            if (!x->p) {
                if (align == 1 && x->n <= largest) bad++;       /* what is announced is served */
                continue;
            }
            if ((uintptr_t)x->p % align || (uintptr_t)x->p % DHEAP_GRAIN) bad++;
            if (x->p < mem || x->p + x->n > mem + bytes) bad++;
            if (dheap_block_size(x->p) < x->n || dheap_block_size(x->p) > x->n + 40) bad++;
            fill(x);
        } else if (rnd(3)) {
            if (dheap_free(h, x->p) != DHEAP_OK) bad++;
            x->p = NULL;
        } else {
            size_t n = any_size(biggest), keep = n < x->n ? n : x->n, before = dheap_free_bytes(h);
            if (dheap_resize(h, x->p, n)) {
                if (!intact(x, keep)) bad++;
                x->n = n;
                fill(x);
            } else if (n <= x->n || dheap_free_bytes(h) != before) {
                bad++;
            }
        }
        if (step < 20000 || first == bytes) {
            if (dheap_free_bytes(h) < low) low = dheap_free_bytes(h);
            if (dheap_min_free(h) != low) bad++;
        }
        if (step % 64 == 0 && !dheap_check(h)) bad++;
    }
    CHECK(most <= DHEAP_STEPS_MAX);
    for (int i = 0; i < SLOTS; i++)
        if (s[i].p && dheap_free(h, s[i].p) != DHEAP_OK) bad++;
    CHECK(dheap_check(h));
    CHECK_INT(dheap_free_bytes(h), dheap_capacity(h));
    CHECK_INT(bad, 0);
    for (size_t i = 0; i < MODEL_GAP + skew; i++)
        if (s_mem[i] != 0xA5) bad++;
    for (size_t i = MODEL_GAP + skew + bytes; i < sizeof(s_mem); i++)
        if (s_mem[i] != 0xA5) bad++;
    CHECK_INT(bad, 0);
}

/* The whole region in one block, then a region taken to its last byte, for every block size. */
static void exhaustion(void)
{
    for (size_t bytes = 256; bytes <= 65536; bytes *= 2) {
        dheap_t *h = dheap_init(s_mem, bytes, 0);
        size_t all = dheap_largest(h);
        CHECK(all > 0 && all + dheap_table_bytes(h) + 2 * DHEAP_OVERHEAD >= bytes);
        void *p = dheap_alloc(h, all, 1);
        CHECK(p != NULL);
        CHECK_INT(dheap_free_bytes(h), 0);
        CHECK_INT(dheap_largest(h), 0);
        CHECK(dheap_alloc(h, 1, 1) == NULL);
        CHECK_INT(dheap_free(h, p), DHEAP_OK);

        for (size_t n = 1; n <= 200; n += 13) {
            unsigned blocks = 0;
            while (dheap_alloc(h, n, 1)) blocks++;
            CHECK(dheap_largest(h) < n);
            CHECK((blocks > 0 || n > all) && dheap_check(h));
            h = dheap_init(s_mem, bytes, 0);
        }
    }
}

/* Every second block of one class is freed: hundreds of free blocks, none of which fits. */
static void worst_case(void)
{
    enum { MANY = 1000 };
    static void *p[MANY];
    dheap_t *h = dheap_init(s_mem, REGION, 0);
    for (int i = 0; i < MANY; i++) p[i] = dheap_alloc(h, i % 2 ? 24 : 260 + 4u * (unsigned)(i % 9), 1);
    void *rest = dheap_alloc(h, dheap_largest(h), 1);
    CHECK(rest != NULL && p[MANY - 1] != NULL);
    for (int i = 0; i < MANY; i += 2) dheap_free(h, p[i]);
    CHECK(dheap_check(h));

    void *q;
    unsigned refused = steps_of(h, 312, 1, &q);           /* the class of the 500 free blocks, larger than all of them */
    CHECK(q == NULL);
    CHECK(refused > DHEAP_STEPS_FIT && refused <= DHEAP_STEPS_MAX);
    unsigned aligned = steps_of(h, 256, 4096, &q);
    CHECK(aligned <= DHEAP_STEPS_MAX);
    printf("test_dheap: 500 free blocks that do not fit: %u looked at, %u for an aligned one, bound %u\n", refused, aligned,
           DHEAP_STEPS_MAX);

    dheap_free(h, rest);
    unsigned served = steps_of(h, 312, 1, &q);
    CHECK(q != NULL && served <= DHEAP_STEPS_FIT + DHEAP_STEPS_ANY);
}

/* Small blocks from the high end, large ones from the low end. */
static void two_ends(void)
{
    dheap_t *h = dheap_init(s_mem, 65536, 0);
    uint8_t *small = dheap_alloc(h, 100, 1), *large = dheap_alloc(h, 4096, 1), *small2 = dheap_alloc(h, 100, 1);
    CHECK(large < small2 && small2 < small);
    CHECK(small + 100 + 64 > s_mem + 65536);
}

/* Of three free blocks that would do, the one that leaves the least; and a joined heap was never lower than it was. */
static void best_fit_and_join(void)
{
    dheap_t *h = dheap_init(s_mem, 32768, 32768);
    static const size_t SIZES[] = { 2300, 2060, 2200 };
    void *p[3];
    for (int i = 0; i < 3; i++) {
        p[i] = dheap_alloc(h, SIZES[i], 1);
        CHECK(dheap_alloc(h, 1100, 1) != NULL);            /* apart */
    }
    for (int i = 0; i < 3; i++) dheap_free(h, p[i]);
    CHECK(dheap_alloc(h, 2050, 1) == p[1]);

    size_t low = dheap_min_free(h), had = dheap_capacity(h), free_bytes = dheap_free_bytes(h);
    CHECK(low < free_bytes && dheap_join(h, (uintptr_t)s_mem + 65536));
    CHECK_INT(dheap_capacity(h) - had, 32768);
    CHECK_INT(dheap_free_bytes(h), free_bytes + 32768);
    CHECK_INT(dheap_min_free(h), low + 32768);
    CHECK(dheap_largest(h) > 32768);                       /* one piece with what was free in front of it */
}

static void refusals(void)
{
    static uint8_t tiny[16] __attribute__((aligned(16)));
    CHECK(dheap_init(tiny, sizeof(tiny), 0) == NULL);
    CHECK(dheap_init(NULL, 4096, 0) == NULL);
    dheap_t *h = dheap_init(s_mem, 4096, 4096);
    CHECK(dheap_alloc(h, 0, 1) == NULL);
    CHECK(dheap_alloc(h, SIZE_MAX, 1) == NULL);
    CHECK(dheap_alloc(h, SIZE_MAX - 3, 16) == NULL);
    CHECK(dheap_alloc(h, DHEAP_MAX_SIZE, 1) == NULL);
    CHECK(dheap_alloc(h, 16, (size_t)1 << 30) == NULL);

    uint8_t *a = dheap_alloc(h, 40, 1), *b = dheap_alloc(h, 40, 1), *c = dheap_alloc(h, 40, 1);
    memset(a, 0, 40);
    memset(b, 0, 40);
    memset(c, 0, 40);
    size_t before = dheap_free_bytes(h);
    CHECK(!dheap_resize(h, b, 0) && !dheap_resize(h, b, SIZE_MAX));
    CHECK_INT(dheap_free(h, b + 4), DHEAP_NOT_A_BLOCK);
    CHECK_INT(dheap_free(h, b + 1), DHEAP_NOT_A_BLOCK);
    CHECK_INT(dheap_free(h, s_mem), DHEAP_NOT_A_BLOCK);
    CHECK_INT(dheap_free(h, s_mem + 4096), DHEAP_NOT_A_BLOCK);
    CHECK_INT(dheap_free(h, s_mem - 4096), DHEAP_NOT_A_BLOCK);
    CHECK_INT(dheap_free_bytes(h), before);
    CHECK_INT(dheap_free(h, b), DHEAP_OK);
    before = dheap_free_bytes(h);
    CHECK_INT(dheap_free(h, b), DHEAP_FREED_TWICE);
    CHECK_INT(dheap_free_bytes(h), before);
    CHECK(dheap_check(h));
    /* c lies below b: once merged, its place holds no mark or the one of a free block. */
    CHECK_INT(dheap_free(h, c), DHEAP_OK);
    CHECK(dheap_free(h, c) != DHEAP_OK && dheap_free(h, b) != DHEAP_OK);
    CHECK(dheap_check(h));

    b = dheap_alloc(h, 40, 1);
    uint8_t *mem = b < a ? b : a;                          /* the lower one runs into the next */
    size_t size = dheap_block_size(mem);
    memset(mem, 0x20, size + DHEAP_OVERHEAD);
    CHECK_INT(dheap_free(h, mem), DHEAP_OVERRUN);
    CHECK(!dheap_check(h));

    h = dheap_init(s_mem, 4096, 0);
    CHECK(!dheap_join(h, (uintptr_t)s_mem + 4096));
    CHECK(!dheap_join(h, (uintptr_t)s_mem + 4096 + 8));
    CHECK(dheap_check(h));
}

static void debug_build(void)
{
#ifdef DHEAP_DEBUG
    s_after_free = 0;
    dheap_t *h = dheap_init(s_mem, 8192, 0);
    for (size_t n = 1; n < 40; n++) {
        uint8_t *p = dheap_alloc(h, n, 1);
        CHECK_INT(dheap_block_size(p), n);
        uint8_t keep = p[n];
        p[n] ^= 1;                                         /* one byte too far */
        CHECK_INT(dheap_free(h, p), DHEAP_OVERRUN);
        p[n] = keep;
        CHECK_INT(dheap_free(h, p), DHEAP_OK);
    }
    CHECK_INT(s_after_free, 0);
    uint8_t *p = dheap_alloc(h, 100, 1), *fence = dheap_alloc(h, 100, 1);
    dheap_free(h, p);
    p[50] = 1;
    CHECK(dheap_alloc(h, 100, 1) == p);
    CHECK(fence != NULL && s_after_free > 0);
#else
    CHECK_INT(s_after_free, 0);
#endif
}

int main(void)
{
    for (uint32_t seed = 1; seed <= 6; seed++) {
        random_work(4096, 600, seed % 5, seed);
        random_work(65536, 6000, seed % 3, seed * 7);
        random_work(REGION, 20000, seed % 4, seed * 11);
    }
    CHECK_INT(s_after_free, 0);
    exhaustion();
    worst_case();
    two_ends();
    best_fit_and_join();
    refusals();
    debug_build();
    return t_report("test_dheap");
}
