/*
 * lib/heap's regions with the memory of each chip: the tables the kernel ships (arch/.../heap_<chip>.h), the
 * reservations of a real image, at the chip's own addresses. What each address can do is written here a second time,
 * by hand, and every block is checked against it.
 */
#define _GNU_SOURCE
#include <pthread.h>
#include <stdint.h>
#include <stdlib.h>
#include <sys/mman.h>

#if defined(CHIP_ESP32)
#include "heap_esp32.h"
#elif defined(CHIP_ESP32S3) || defined(CHIP_ESP32S3_PSRAM)
#define S3_DCACHE_KB 16
#ifdef CHIP_ESP32S3_PSRAM
#define S3_PSRAM 1
#else
#define S3_PSRAM 0
#endif
#define S3_MEMPROT   0
#define S3_ROM_USB   0
#define S3_BLUETOOTH 0
#include "heap_esp32s3.h"
#elif defined(CHIP_RP2350)
#include "heap_rp2350.h"
static const dheap_hole_t HEAP_ROM_HOLES[] = { { 0, 0 } };
#else
#define P4_L2_CACHE 0x20000u
#define P4_REV3     0
#define P4_MEMPROT  0
#include "heap_esp32p4.h"
static const dheap_hole_t HEAP_ROM_HOLES[] = { { 0x4FF3FE98u, 0x4FF40000u } };   /* dram_end_usb_dwcotg_rom, ROM table */
#endif
#include "tassert.h"

#define KEPT DHEAP_RETENTION
#define DATA (DHEAP_8BIT | DHEAP_32BIT | DHEAP_INTERNAL | DHEAP_DEFAULT)
#define PLAIN (DHEAP_INTERNAL | DHEAP_8BIT)

typedef struct { uintptr_t start, end; uint32_t caps; } truth_t;
typedef struct { uintptr_t start, end, late_end; } want_t;

/* The images: heap start and end of code of the kernels of 2026-12-26 (their linker maps). */
#if defined(CHIP_ESP32)
#define NAME "M5Stack Core, ESP32"
static dheap_hole_t s_image[] = { { 0x3FFB0000, 0x3FFBD938 }, { 0x40080000, 0x4008E178 }, { 0x4008E178, 0x400A0000 } };
static const truth_t TRUTH[] = {
    { 0x3FFAE2A0, 0x3FFB0000, DATA | DHEAP_DMA }, { 0x3FFBD938, 0x3FFE0000, DATA | DHEAP_DMA },
    { 0x3FFE0440, 0x3FFE3F20, DATA | DHEAP_DMA | DHEAP_EXEC }, { 0x3FFE4350, 0x40000000, DATA | DHEAP_DMA | DHEAP_EXEC },
};
static const want_t WANT[] = {
    { 0x3FFAE2A0, 0x3FFB0000, 0x3FFB0000 }, { 0x3FFBD938, 0x3FFE0000, 0x3FFE0000 },
    { 0x3FFE0440, 0x3FFE0440, 0x3FFE3F20 }, { 0x3FFE4350, 0x3FFE4350, 0x40000000 },
};
#define MAP_AT   0x3FFAE000u
#define MAP_LEN  0x52000u
#define PSRAM_AT 0u
#elif defined(CHIP_ESP32S3) || defined(CHIP_ESP32S3_PSRAM)
static dheap_hole_t s_image[] = { { 0x3FC92200, 0x3FCA12E0 }, { 0x3FC84000, 0x3FC92200 }, { 0x600FFFE8, 0x60100000 },
                                  { 0x600FE000, 0x600FE06C } };
static const truth_t TRUTH[] = {
    { 0x3FCA12E0, 0x3FCEF130, DATA | DHEAP_DMA | DHEAP_SIMD | KEPT | DHEAP_EXEC },
    { 0x3FCEF958, 0x3FCEFFAC, DATA | DHEAP_DMA | DHEAP_SIMD | KEPT | DHEAP_EXEC },
    { 0x3FCF0000, 0x3FCF8000, DATA | DHEAP_DMA | DHEAP_SIMD },
    { 0x600FE06C, 0x600FFFE8, DATA | DHEAP_RTCRAM | DHEAP_EXEC },
#if S3_PSRAM
    { 0x3C200000, 0x3CA00000, DHEAP_DEFAULT | DHEAP_SPIRAM | DHEAP_8BIT | DHEAP_32BIT | DHEAP_SIMD },
#endif
};
static const want_t WANT[] = {
#if !S3_PSRAM
    { 0x3FCF0000, 0x3FCF8000, 0x3FCF8000 },
#endif
    { 0x3FCEF958, 0x3FCEFFAC, 0x3FCEFFAC }, { 0x3FCA12E0, 0x3FCE9710, 0x3FCEF130 },
#if S3_PSRAM
    { 0x3FCF0000, 0x3FCF8000, 0x3FCF8000 },
#endif
    { 0x600FE06C, 0x600FFFE8, 0x600FFFE8 },
};
#define MAP_AT   0x3FC88000u
#define MAP_LEN  0x70000u
#define RTC_AT   0x600FE000u
#define RTC_LEN  0x2000u
#if S3_PSRAM
#define NAME "T-Embed, ESP32-S3 with PSRAM"
#define PSRAM_AT 0x3C200000u
#else
#define NAME "CardPuter, ESP32-S3"
#define PSRAM_AT 0u
#endif
#elif defined(CHIP_RP2350)
#define NAME "RP2350-LCD-1.47-A"
static dheap_hole_t s_image[] = { { 0x20000000, 0x2000A910 }, { 0x2007D000, 0x2007EF38 } };
static const truth_t TRUTH[] = {
    { 0x2000A910, 0x2007D000, DATA | DHEAP_DMA | DHEAP_EXEC }, { 0x2007EF38, 0x20080000, DATA | DHEAP_DMA | DHEAP_EXEC },
};
static const want_t WANT[] = {
    { 0x2007EF38, 0x20080000, 0x20080000 }, { 0x2000A910, 0x2007D000, 0x2007D000 },
};
#define MAP_AT   0x20000000u
#define MAP_LEN  0x82000u
#define PSRAM_AT 0u
#else
#define NAME "Guition, ESP32-P4"
static dheap_hole_t s_image[] = { { 0x4FF00000, 0x4FF0FC00 }, { 0x4FF0FC00, 0x4FF1E880 }, { 0x30100000, 0x301000B4 },
                                  { 0x50108000, 0x50108018 }, { 0x50108018, 0x50108110 } };
static const truth_t TRUTH[] = {
    { 0x4FF1E880, 0x4FF3FE98, DATA | DHEAP_DMA | DHEAP_SIMD | KEPT | DHEAP_EXEC },
    { 0x4FF40000, 0x4FFA0000, DATA | DHEAP_DMA | DHEAP_SIMD | DHEAP_EXEC },
    { 0x50108110, 0x50110000, DATA | DHEAP_RTCRAM | DHEAP_EXEC },
    { 0x301000B4, 0x30102000, DATA | DHEAP_SPM },
    { 0x48000000, 0x48800000, DHEAP_DEFAULT | DHEAP_SPIRAM | DHEAP_8BIT | DHEAP_32BIT | DHEAP_SIMD },
};
static const want_t WANT[] = {
    { 0x4FF1E880, 0x4FF3AFC0, 0x4FF3FE98 }, { 0x4FF40000, 0x4FF40000, 0x4FFA0000 },
    { 0x50108110, 0x50110000, 0x50110000 }, { 0x301000B4, 0x30102000, 0x30102000 },
};
#define MAP_AT   0x4FF00000u
#define MAP_LEN  0xC0000u
#define RTC_AT   0x50108000u
#define RTC_LEN  0x8000u
#define SPM_AT   0x30100000u
#define PSRAM_AT 0x48000000u
#endif
#define PSRAM_LEN 0x800000u
#define COUNT(a) (sizeof(a) / sizeof((a)[0]))

static void map(uintptr_t at, size_t len)
{
    void *p = mmap((void *)at, len, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0);
    CHECK(p == (void *)at);
    if (p != (void *)at) exit(1);
}

static const truth_t *where(const void *p, size_t n)
{
    for (size_t i = 0; i < COUNT(TRUTH); i++)
        if ((uintptr_t)p >= TRUTH[i].start && (uintptr_t)p + n <= TRUTH[i].end) return &TRUTH[i];
    return NULL;
}

static unsigned s_pieces;

static void start(void)
{
    dheap_hole_t holes[16];
    dheap_piece_t out[DHEAP_REGIONS_MAX];
    unsigned n = 0;
    for (size_t i = 0; i < COUNT(s_image); i++) holes[n++] = s_image[i];
    for (size_t i = 0; i < COUNT(HEAP_ROM_HOLES); i++) holes[n++] = HEAP_ROM_HOLES[i];
    s_pieces = dheap_plan(HEAP_SPANS, COUNT(HEAP_SPANS), holes, n, out, DHEAP_REGIONS_MAX);
    CHECK_INT(s_pieces, COUNT(WANT));
    for (unsigned i = 0; i < s_pieces && i < COUNT(WANT); i++) {
        CHECK_INT(out[i].start, WANT[i].start);
        CHECK_INT(out[i].end, WANT[i].end);
        CHECK_INT(out[i].late_end, WANT[i].late_end);
    }
    dheap_regions_reset();
    for (unsigned i = s_pieces; i-- > 0;) CHECK(dheap_regions_add(&out[i]));
    if (PSRAM_AT) {
        dheap_piece_t ps = { PSRAM_AT, PSRAM_AT + PSRAM_LEN, PSRAM_AT + PSRAM_LEN,
                             { { DHEAP_SPIRAM | DHEAP_DEFAULT, 0, DHEAP_8BIT | DHEAP_32BIT | DHEAP_SIMD } } };
        CHECK(dheap_regions_add(&ps));
        s_pieces++;
    }
}

/* The cuts and joins of dheap_plan() that no chip's table asks for. */
static void plan(void)
{
    static const dheap_span_t LATE_FIRST[] = {
        { 0x1000, 0x3000, { { 1, 0, 0 } }, true },  { 0x3000, 0x5000, { { 1, 0, 0 } }, false },
        { 0x5000, 0x6000, { { 2, 0, 0 } }, false }, { 0x6000, 0x7000, { { 2, 0, 0 } }, false },
    };
    dheap_piece_t out[4];
    dheap_hole_t holes[] = { { 0x5E00, 0x5E02 }, { 0x1800, 0x2000 }, { 0x1900, 0x1A00 }, { 0, 0 } };
    CHECK_INT(dheap_plan(LATE_FIRST, 4, NULL, 0, out, 4), 3);
    CHECK(out[0].start == 0x1000 && out[0].end == 0x1000 && out[0].late_end == 0x3000);
    CHECK(out[1].start == 0x3000 && out[1].end == 0x5000 && out[1].late_end == 0x5000);
    CHECK(out[2].start == 0x5000 && out[2].end == 0x7000);
    CHECK_INT(dheap_plan(LATE_FIRST, 1, holes, 4, out, 4), 2);
    CHECK(out[0].late_end == 0x1800 && out[1].start == 0x2000);
    CHECK_INT(dheap_plan(LATE_FIRST, 4, holes, 4, out, 2), 3);          /* more than fits */
    CHECK_INT(dheap_plan(&LATE_FIRST[2], 2, holes, 4, out, 4), 2);
    CHECK(out[0].end == 0x5E00 && out[1].start == 0x5E04);              /* whole words */
}

static const uint32_t ASKED[] = {
    PLAIN, PLAIN, DHEAP_DEFAULT | DHEAP_INTERNAL, DHEAP_DEFAULT, DHEAP_DMA, DHEAP_DMA | DHEAP_INTERNAL, DHEAP_8BIT,
    DHEAP_SPIRAM | DHEAP_8BIT, DHEAP_RETENTION | DHEAP_8BIT, DHEAP_EXEC | DHEAP_32BIT, DHEAP_RTCRAM, DHEAP_SIMD, DHEAP_SPM,
};

enum { SLOTS = 600 };
typedef struct { uint8_t *p; size_t n; uint32_t caps; uint8_t fill; } slot_t;

static uint32_t rnd(uint32_t *seed, uint32_t n)
{
    *seed = *seed * 1664525u + 1013904223u;
    return (*seed >> 8) % n;
}

static void look(const dheap_t *h, uintptr_t a, uintptr_t b, uint32_t caps, void *good)
{
    (void)a; (void)b; (void)caps;
    *(bool *)good = dheap_check(h);
}

static bool look_check(unsigned i)
{
    bool good = true;
    dheap_regions_look(i, look, &good);
    return good;
}

static void random_work(uint32_t seed)
{
    static slot_t s[SLOTS];
    memset(s, 0, sizeof(s));
    int bad = 0;
    unsigned refused = 0;
    for (int step = 0; step < 200000; step++) {
        if (step == 5000) dheap_regions_late();
        slot_t *x = &s[rnd(&seed, SLOTS)];
        if (x->p)
            for (size_t i = 0; i < x->n; i++)
                if (x->p[i] != x->fill) { bad++; break; }
        if (!x->p) {
            size_t align = rnd(&seed, 6) ? 4 : (size_t)8u << rnd(&seed, 8);
            x->caps = ASKED[rnd(&seed, COUNT(ASKED))];
            x->n = 1 + rnd(&seed, rnd(&seed, 20) ? 700 : 24000);
            x->p = dheap_regions_alloc(x->n, align, x->caps);
            if (!x->p) {
                refused++;
                continue;
            }
            const truth_t *t = where(x->p, x->n);
            if (!t || (t->caps & x->caps) != x->caps || (uintptr_t)x->p % (align > DHEAP_GRAIN ? align : DHEAP_GRAIN)) bad++;
        } else if (rnd(&seed, 4)) {
            if (dheap_regions_free(x->p) != DHEAP_OK) bad++;
            x->p = NULL;
            continue;
        } else {
            size_t n = 1 + rnd(&seed, 3000), keep = n < x->n ? n : x->n;
            dheap_error_t err;
            uint8_t *q = dheap_regions_realloc(x->p, n, 4, x->caps, &err);
            if (err != DHEAP_OK) bad++;
            if (!q) continue;
            for (size_t i = 0; i < keep; i++)
                if (q[i] != x->fill) { bad++; break; }
            const truth_t *t = where(q, n);
            if (!t || (t->caps & x->caps) != x->caps) bad++;
            x->p = q;
            x->n = n;
        }
        x->fill = (uint8_t)rnd(&seed, 256);
        memset(x->p, x->fill, x->n);
        if (step % 256 == 0)
            for (unsigned i = 0; i < s_pieces; i++) if (!look_check(i)) bad++;
    }
    for (int i = 0; i < SLOTS; i++)
        if (s[i].p && dheap_regions_free(s[i].p) != DHEAP_OK) bad++;
    dheap_info_t all;
    dheap_regions_info(0, &all);
    CHECK_INT(all.free, all.total);
    CHECK_INT(bad, 0);
    CHECK(refused > 0);
}

/* Each kind of request until it is refused: everything it may use is used, and nothing else. */
static void exhaustion(void)
{
    static void *held[4000];
    for (size_t a = 0; a < COUNT(ASKED); a++) {
        dheap_info_t before, after, other, other_after;
        dheap_regions_info(ASKED[a], &before);
        dheap_regions_info(0, &other);
        unsigned n = 0;
        for (size_t size = 65536; size >= 16; size /= 2)
            while (n < COUNT(held) && (held[n] = dheap_regions_alloc(size, 4, ASKED[a]))) n++;
        dheap_regions_info(ASKED[a], &after);
        dheap_regions_info(0, &other_after);
        CHECK(n < COUNT(held) && after.largest < 16);
        CHECK(after.free <= before.free / 64 + 64);
        CHECK_INT(other.free - other_after.free, before.free - after.free);
        while (n--) CHECK_INT(dheap_regions_free(held[n]), DHEAP_OK);
    }
}

static void *s_swap[64];

static void *worker(void *arg)
{
    uint32_t seed = (uint32_t)(uintptr_t)arg;
    intptr_t bad = 0;
    for (int i = 0; i < 200000; i++) {
        size_t n = 16 + rnd(&seed, 500);
        uint32_t *p = dheap_regions_alloc(n, 4, PLAIN);
        if (p) {
            p[0] = (uint32_t)n;
            memset(p + 1, (int)(n & 0xFF), n - 4);
        }
        p = __atomic_exchange_n(&s_swap[rnd(&seed, COUNT(s_swap))], p, __ATOMIC_ACQ_REL);
        if (!p) continue;                                  /* most often a block of the other thread */
        for (size_t k = 4; k < p[0]; k++)
            if (((uint8_t *)p)[k] != (uint8_t)p[0]) { bad++; break; }
        if (dheap_regions_free(p) != DHEAP_OK) bad++;
    }
    return (void *)bad;
}

static void two_threads(void)
{
    pthread_t t[2];
    void *bad = NULL;
    for (uintptr_t i = 0; i < 2; i++) pthread_create(&t[i], NULL, worker, (void *)(i + 5));
    for (int i = 0; i < 2; i++) {
        pthread_join(t[i], &bad);
        CHECK(bad == NULL);
    }
    for (size_t i = 0; i < COUNT(s_swap); i++) if (s_swap[i]) dheap_regions_free(s_swap[i]);
    dheap_info_t all;
    dheap_regions_info(0, &all);
    CHECK_INT(all.free, all.total);
}

/* Every region is full but for one hole, which has room for both threads at any time: each call takes it off its list
 * and puts it back, and the other thread must not take that moment for a lack of memory. */
#define HOLE 8192u
static void *in_the_hole(void *arg)
{
    for (int i = 0; i < 400000; i++) {
        void *p = dheap_regions_alloc(2000, 4, PLAIN);
        if (!p) return arg;
        dheap_regions_free(p);
    }
    return NULL;
}

static void one_hole(void)
{
    typedef struct held { struct held *next; } held_t;
    held_t *full = NULL, *p;
    void *hole = dheap_regions_alloc(HOLE, 4, PLAIN);
    for (size_t n = DHEAP_MIN << 17; n >= DHEAP_MIN; n /= 2)
        while ((p = dheap_regions_alloc(n, 4, PLAIN))) { p->next = full; full = p; }
    CHECK(dheap_regions_alloc(DHEAP_MIN, 4, PLAIN) == NULL);
    CHECK_INT(dheap_regions_free(hole), DHEAP_OK);
    pthread_t t[2];
    void *bad = NULL;
    for (int i = 0; i < 2; i++) pthread_create(&t[i], NULL, in_the_hole, s_swap);
    for (int i = 0; i < 2; i++) {
        pthread_join(t[i], &bad);
        CHECK(bad == NULL);
    }
    while (full) {
        p = full->next;
        CHECK_INT(dheap_regions_free(full), DHEAP_OK);
        full = p;
    }
}

#ifdef SPM_AT
/* The ESP32-P4's low half goes first: the 384 KB above it are whole as long as it has room. */
static void low_half_first(void)
{
    void *held[128];
    unsigned k = 0;
    while (k < COUNT(held) && (uintptr_t)(held[k] = dheap_regions_alloc(4096, 4, PLAIN)) < 0x4FF40000u) k++;
    CHECK(k * 4096u > 0x4FF3FE98u - 0x4FF1E880u - 2u * 4096u);
    CHECK_INT(dheap_regions_free(held[k]), DHEAP_OK);
    dheap_info_t all;
    dheap_regions_info(PLAIN, &all);
    CHECK(all.largest > 0x4FFA0000u - 0x4FF40000u - 512u);
    while (k--) CHECK_INT(dheap_regions_free(held[k]), DHEAP_OK);
}
#endif

/* ESP-IDF's PSRAM driver sets internal memory aside by giving a block of it back as a piece of its own. */
static void nested(void)
{
    size_t n = 32768;
    uint8_t *block = dheap_regions_alloc(n, 4, DHEAP_DMA | DHEAP_INTERNAL);
    dheap_piece_t in = { (uintptr_t)block, (uintptr_t)block + n - 1, (uintptr_t)block + n - 1,
                         { { 0, DHEAP_DMA | DHEAP_INTERNAL, DHEAP_DEFAULT | DHEAP_8BIT | DHEAP_32BIT } } };
    CHECK(dheap_regions_add(&in));
    void *held[200];
    unsigned inside = 0, k = 0;
    while (k < COUNT(held) && (held[k] = dheap_regions_alloc(8000, 4, DHEAP_DMA))) {
        inside += (uint8_t *)held[k] > block && (uint8_t *)held[k] < block + n;
        k++;
    }
    CHECK_INT(inside, 4);
    while (k--) CHECK_INT(dheap_regions_free(held[k]), DHEAP_OK);
    s_pieces++;
    for (unsigned i = 0; i < s_pieces; i++) CHECK(look_check(i));
}

int main(void)
{
    map(MAP_AT, MAP_LEN);
#ifdef RTC_AT
    map(RTC_AT, RTC_LEN);
#endif
#ifdef SPM_AT
    map(SPM_AT, 0x2000);
#endif
    if (PSRAM_AT) map(PSRAM_AT, PSRAM_LEN);

    plan();
    start();
    dheap_info_t early, late;
    dheap_regions_info(PLAIN, &early);
    dheap_regions_late();
    dheap_regions_info(PLAIN, &late);
    printf("%s: internal %zu B before the start-up stacks, %zu after, largest %zu, tables", NAME, early.free, late.free,
           late.largest);
#ifdef CHIP_RP2350
    CHECK_INT(late.free, early.free);            /* no memory comes late: the start-up's stacks stay stacks */
#else
    CHECK(late.free > early.free);
#endif
    size_t truth = 0;
    for (size_t i = 0; i < COUNT(TRUTH); i++) if (TRUTH[i].caps & DHEAP_INTERNAL) truth += TRUTH[i].end - TRUTH[i].start;
    printf(" %zu B\n", truth - late.total);

    for (uint32_t seed = 1; seed <= 3; seed++) {
        start();
        random_work(seed);
    }
    exhaustion();
    two_threads();
    one_hole();
#ifdef SPM_AT
    low_half_first();
#endif
    CHECK_INT(dheap_regions_free((void *)(uintptr_t)(MAP_AT + 64)), DHEAP_NOT_A_BLOCK);
    CHECK_INT(dheap_regions_free(&early), DHEAP_NOT_A_BLOCK);
    nested();
    return t_report("test_dheap_regions " NAME);
}
