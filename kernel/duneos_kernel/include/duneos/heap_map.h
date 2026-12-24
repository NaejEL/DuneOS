#pragma once

/*
 * Which of the ESP32-S3's two idle RAM regions DuneOS takes over, decided from the chip, the data
 * cache size and the allocator's own region table. Pure policy: the HAL reads the table, this
 * header judges it, so the host suite compiles it without ESP-IDF (tests/host/test_heap_map.c).
 *
 * heap32: the 32 KB bank the data cache does not use. It goes back to the allocator, served first.
 * pool16: half of a 32 KB data cache, read through that cache. It never goes to the allocator: a
 *         stack, a DMA buffer or an ISR datum there would fault during a flash write.
 */

#include <errno.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#ifdef __cplusplus
extern "C" {
#endif

#define HEAP_MAP_PRIOS 3

typedef enum {
    HEAP_MAP_CHIP_OTHER = 0,
    HEAP_MAP_CHIP_ESP32S3,
} heap_map_chip_t;

/* One row of the allocator's region table that touches a window; caps are those of the row's
 * type, one word per priority. */
typedef struct {
    uint32_t    start;
    uint32_t    size;
    const char *type;
    uint32_t    caps[HEAP_MAP_PRIOS];
} heap_map_row_t;

typedef struct {
    uint32_t start;
    uint32_t size;
} heap_map_window_t;

typedef struct {
    heap_map_chip_t       chip;
    unsigned              dcache_kb;
    bool                  psram;
    heap_map_window_t     heap32;
    heap_map_window_t     pool16;
    const heap_map_row_t *rows;
    size_t                nrows;
    uint32_t              forbidden_caps;
} heap_map_input_t;

typedef struct {
    bool        heap32;
    bool        pool16;
    uint32_t    heap32_caps[HEAP_MAP_PRIOS];
    const char *reason;
} heap_map_plan_t;

#define HEAP_MAP_TYPE_NAME "DRAM"

static inline bool heap_map_overlaps(const heap_map_window_t *w, const heap_map_row_t *r)
{
    uint64_t wend = (uint64_t)w->start + w->size;
    uint64_t rend = (uint64_t)r->start + r->size;
    return r->start < wend && w->start < rend;
}

/* The row that is exactly the window, or NULL with *why naming what differs. */
static inline const heap_map_row_t *heap_map_find(const heap_map_input_t *in,
                                                  const heap_map_window_t *w,
                                                  const char **why)
{
    const heap_map_row_t *hit = NULL;
    for (size_t i = 0; i < in->nrows; i++) {
        const heap_map_row_t *r = &in->rows[i];
        if (!heap_map_overlaps(w, r)) {
            continue;
        }
        if (hit) {
            *why = "several region rows overlap the window";
            return NULL;
        }
        hit = r;
    }
    if (!hit) {
        *why = "no region row at the window";
        return NULL;
    }
    if (hit->start != w->start) {
        *why = "region row starts elsewhere";
        return NULL;
    }
    if (hit->size != w->size) {
        *why = "region row has another size";
        return NULL;
    }
    if (!hit->type || strcmp(hit->type, HEAP_MAP_TYPE_NAME) != 0) {
        *why = "region row has another memory type";
        return NULL;
    }
    return hit;
}

/* The one plan. Returns 0 with at least one region taken, -ENOTSUP when the chip, the cache or a
 * PSRAM board give none (reason NULL: nothing to say), -EINVAL when the table disagrees with the constants: then
 * no region is taken at all and reason names what differs. */
static inline int heap_map_plan(const heap_map_input_t *in, heap_map_plan_t *out)
{
    memset(out, 0, sizeof(*out));
    if (in->chip != HEAP_MAP_CHIP_ESP32S3) {
        return -ENOTSUP;
    }
    if (in->dcache_kb != 16 && in->dcache_kb != 32) {
        return -ENOTSUP;
    }
    /* With PSRAM, the board run of the T-Embed lost 3.4-4.0 kB of internal free in every state
     * for a cause not found; the rule holds on boards without PSRAM only. */
    if (in->psram) {
        return -ENOTSUP;
    }

    const char *why = NULL;
    const heap_map_row_t *r = heap_map_find(in, &in->heap32, &why);
    uint32_t all = 0;
    if (r) {
        for (int p = 0; p < HEAP_MAP_PRIOS; p++) {
            all |= r->caps[p];
        }
        if (r->caps[0] != 0 || all == 0) {
            why = "32 KB region type is not served at medium priority";
        } else if (all & in->forbidden_caps) {
            why = "32 KB region type carries a forbidden capability";
        }
    }
    if (!why && in->dcache_kb == 16) {
        (void)heap_map_find(in, &in->pool16, &why);
    }
    if (why) {
        out->reason = why;
        return -EINVAL;
    }
    out->heap32 = true;
    out->heap32_caps[0] = all;
    out->pool16 = in->dcache_kb == 16;
    return 0;
}

#ifdef __cplusplus
}
#endif
