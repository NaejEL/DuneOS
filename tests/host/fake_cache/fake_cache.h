#pragma once

/* The S3's two cached ranges, and what was asked of the caches. */
#include <stdbool.h>
#include <stdint.h>

#define CACHE_LL_LEVEL_EXT_MEM 1
#define CACHE_LL_ID_ALL        0
typedef enum { CACHE_TYPE_DATA, CACHE_TYPE_INSTRUCTION, CACHE_TYPE_ALL } cache_type_t;

typedef struct { uint32_t from, to; unsigned gaps; } fake_span_t;
extern fake_span_t fake_written, fake_forgotten;

static inline bool fake_cached(uint32_t a)
{
    return (a >= 0x3C000000u && a < 0x3E000000u) || (a >= 0x42000000u && a < 0x44000000u);
}

static inline bool cache_ll_vaddr_to_cache_level_id(uint32_t start, uint32_t len, uint32_t *level, uint32_t *id)
{
    uint32_t end = start + len - 1;
    if (!fake_cached(start) || !fake_cached(end) || (start ^ end) >> 26) return false;
    *level = 1;
    *id = 0;
    return true;
}

static inline void fake_note(fake_span_t *s, uint32_t a, uint32_t n)
{
    if (s->from == s->to) s->from = a;
    else if (a != s->to) s->gaps++;
    s->to = a + n;
}

static inline void cache_ll_writeback_addr(int level, cache_type_t t, uint32_t id, uint32_t a, uint32_t n)
{
    (void)level; (void)t; (void)id;
    fake_note(&fake_written, a, n);
}

static inline void cache_ll_invalidate_addr(int level, cache_type_t t, uint32_t id, uint32_t a, uint32_t n)
{
    (void)level; (void)t; (void)id;
    fake_note(&fake_forgotten, a, n);
}
