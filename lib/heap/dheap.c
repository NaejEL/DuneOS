/*
 * Boundary tags and size classes. The word in front of a block (its tag) holds the size of the block, whether it is
 * free, whether the one before it is, and a mark in its high bits that a stray write is unlikely to leave.
 * A free block holds, in its own memory, the next and the previous block of its class and, in its last word, its own
 * position, which is how a block that is freed finds the one before it.
 *
 * Four classes per doubling of the size, one bit each: the lowest class at or above a size is found in two
 * instructions. Between two neighbours nobody is ever free on both sides, and a block is cut at the size asked.
 */
#include "duneos/dheap.h"

struct dheap {
    uint32_t free_bytes;
    uint32_t min_free;
    uint32_t end;                      /* position of the closing tag: used, size 0 */
    uint32_t classes;
    uint32_t map[2];                   /* one bit per class that has a block */
    uint32_t list[];                   /* position of the first block, 0 for none */
};

#define FREE       1u
#define PREV_FREE  2u
#define SIZE_MASK  DHEAP_MAX_SIZE
#define MARK_MASK  0xF8000000u
#define MARK       0xA8000000u
#define CLASSES    64u
#define SMALLEST   (DHEAP_OVERHEAD + DHEAP_MIN)

#ifdef DHEAP_COUNT_STEPS
unsigned dheap_steps;
#define STEP() (dheap_steps++)
#else
#define STEP() ((void)0)
#endif

#define ALWAYS static inline __attribute__((always_inline))

ALWAYS uint32_t *at(const dheap_t *h, uint32_t pos) { return (uint32_t *)((uintptr_t)h + pos); }
ALWAYS uint32_t size_of(uint32_t tag) { return tag & SIZE_MASK; }
ALWAYS uint32_t pos_of(const dheap_t *h, const void *p) { return (uint32_t)((uintptr_t)p - (uintptr_t)h) - DHEAP_OVERHEAD; }
/* The tag after block `b`; and, one word lower, the last word of `b`. */
ALWAYS uint32_t after(uint32_t b, uint32_t size) { return b + DHEAP_OVERHEAD + size; }

ALWAYS uint32_t round_up(uint32_t n)
{
    if (n < DHEAP_MIN) return DHEAP_MIN;
    return ((n + DHEAP_OVERHEAD + DHEAP_GRAIN - 1u) & ~(DHEAP_GRAIN - 1u)) - DHEAP_OVERHEAD;
}

ALWAYS uint32_t class_raw(uint32_t size)
{
    uint32_t log2 = 31u - (uint32_t)__builtin_clz(size);
    return 4u * log2 + (size >> (log2 - 2u)) - 16u;     /* 8 bytes: class 0 */
}

ALWAYS uint32_t class_of(const dheap_t *h, uint32_t size)
{
    uint32_t c = class_raw(size);
    return c < h->classes ? c : h->classes - 1u;
}

/* dheap_may_fit() reads the map while another core changes it. */
ALWAYS void map_write(dheap_t *h, uint32_t w, uint32_t bits) { __atomic_store_n(&h->map[w], bits, __ATOMIC_RELAXED); }

/* The first class from `c` on that has a block; CLASSES when there is none. */
ALWAYS uint32_t class_from(const dheap_t *h, uint32_t c)
{
    for (uint32_t w = c / 32u, low = c % 32u; w < 2u; w++, low = 0) {
        uint32_t m = __atomic_load_n(&h->map[w], __ATOMIC_RELAXED) >> low << low;
        if (m) return w * 32u + (uint32_t)__builtin_ctz(m);
    }
    return CLASSES;
}

#ifdef DHEAP_DEBUG
#define TAIL       4u
#define TAIL_KEY   0x5AC3963Cu
#define PAD        0xA5u
#define PATTERN    0xFEFEFEFEu
#define EDGE       1024u
#define SAME_LIST(h, a, b) false       /* put() writes the pattern */

/* What the pattern covers of the free block `b`: all but the links and the last word, or its two ends. */
static void pattern(const dheap_t *h, uint32_t b, uint32_t size, bool check)
{
    uint32_t from = b + 3u * 4u, to = b + size;
    for (uint32_t w = from; w < to; w += 4u) {
        if (w - from == EDGE && to - w > EDGE) w = to - EDGE;
        if (!check) *at(h, w) = PATTERN;
        else if (*at(h, w) != PATTERN) dheap_written_after_free(at(h, w));
    }
}

static void tail_write(dheap_t *h, uint32_t b, uint32_t have, uint32_t asked)
{
    uint8_t *p = (uint8_t *)(at(h, b) + 1);
    for (uint32_t i = asked; i < have - TAIL; i++) p[i] = PAD;
    *at(h, b + have) = asked ^ TAIL_KEY;
}

static bool tail_good(const dheap_t *h, uint32_t b, uint32_t have)
{
    const uint8_t *p = (const uint8_t *)(at(h, b) + 1);
    uint32_t asked = *at(h, b + have) ^ TAIL_KEY;
    if (asked > have - TAIL || have - TAIL - asked > DHEAP_MIN + SMALLEST) return false;
    for (uint32_t i = asked; i < have - TAIL; i++) if (p[i] != PAD) return false;
    return true;
}
#else
#define TAIL 0u
#define SAME_LIST(h, a, b)             (class_of(h, a) == class_of(h, b))
#define pattern(h, b, size, check)     ((void)0)
#define tail_write(h, b, have, asked)  ((void)0)
#define tail_good(h, b, have)          true
#endif

/* A block that is free from now on, neighbours already merged. */
static void put(dheap_t *h, uint32_t b, uint32_t size)
{
    uint32_t c = class_of(h, size), first = h->list[c];
    uint32_t *w = at(h, b);
    w[0] = MARK | size | FREE;
    w[1] = first;
    w[2] = 0;
    *at(h, b + size) = b;
    *at(h, after(b, size)) |= PREV_FREE;
    if (first) at(h, first)[2] = b;
    h->list[c] = b;
    map_write(h, c / 32u, h->map[c / 32u] | 1u << (c % 32u));
    pattern(h, b, size, false);
}

static void take(dheap_t *h, uint32_t b)
{
    const uint32_t *w = at(h, b);
    uint32_t next = w[1], prev = w[2];
    pattern(h, b, size_of(w[0]), true);
    if (next) at(h, next)[2] = prev;
    if (prev) {
        at(h, prev)[1] = next;
        return;
    }
    uint32_t c = class_of(h, size_of(w[0]));
    h->list[c] = next;
    if (!next) map_write(h, c / 32u, h->map[c / 32u] & ~(1u << (c % 32u)));
}

/* Bytes to leave free in front of an aligned block inside `b`: none, or enough for a block. */
ALWAYS uint32_t gap_for(const dheap_t *h, uint32_t b, uint32_t align)
{
    uintptr_t p = (uintptr_t)at(h, b) + DHEAP_OVERHEAD;
    uint32_t gap = (uint32_t)(-p & (align - 1u));
    while (gap && gap < SMALLEST) gap += align;
    return gap;
}

/* The smallest block that fits among the first `steps` of the classes [from, to). */
static uint32_t best(const dheap_t *h, uint32_t n, uint32_t align, uint32_t from, uint32_t to, uint32_t steps)
{
    uint32_t found = 0, found_size = UINT32_MAX;
    for (uint32_t c = class_from(h, from); c < to; c = class_from(h, c + 1u)) {
        for (uint32_t b = h->list[c]; b; b = at(h, b)[1]) {
            STEP();
            uint32_t size = size_of(*at(h, b));
            if (size >= n && size < found_size && (align <= DHEAP_GRAIN || size - n >= gap_for(h, b, align))) {
                found = b;
                found_size = size;
                if (size == n) return b;
            }
            if (--steps == 0) return found;
        }
        if (found) break;
    }
    return found;
}

/*/*
 * Three looks, each of a fixed length: the classes where a block may or may not do, the first class where every block
 * does, and, when there is none, the first ones again but further. DHEAP_STEPS_MAX blocks in all, with interrupts
 * masked: longer looks gained nothing on recorded and on random work.
 */
static uint32_t find(const dheap_t *h, uint32_t n, uint32_t align)
{
    uint32_t from = class_of(h, n), sure;
    if (align <= DHEAP_GRAIN) {
        sure = from + 1u;
    } else {
        if (align > SIZE_MASK - n - SMALLEST) return 0;
        sure = class_raw(n + align + SMALLEST) + 1u;
    }
    if (sure > CLASSES) sure = CLASSES;
    uint32_t c = class_from(h, from);
    bool some = c < sure;
    if (some) {
        uint32_t b = best(h, n, align, c, sure, DHEAP_STEPS_FIT);
        if (b) return b;
        c = class_from(h, sure);
    }
    if (c < CLASSES) return best(h, n, align, c, c + 1u, DHEAP_STEPS_ANY);
    return some ? best(h, n, align, from, sure, DHEAP_STEPS_LAST) : 0;
}

/* Ends the used block `b`, `size` long, at `n`: what is left goes back when a block can be made of it. */
ALWAYS uint32_t cut(dheap_t *h, uint32_t b, uint32_t size, uint32_t n)
{
    if (size - n < SMALLEST) return size;
    uint32_t rest = after(b, n), left = size - n - DHEAP_OVERHEAD;
    uint32_t next = after(rest, left), tag = *at(h, next);
    if (tag & FREE) {
        take(h, next);
        left += DHEAP_OVERHEAD + size_of(tag);
    }
    put(h, rest, left);
    return n;
}

ALWAYS void lower(dheap_t *h, uint32_t bytes)
{
    h->free_bytes -= bytes;
    if (h->free_bytes < h->min_free) h->min_free = h->free_bytes;
}

bool dheap_may_fit(const dheap_t *h, size_t size)
{
    return size <= h->end && class_from(h, class_of(h, round_up((uint32_t)size + TAIL))) != CLASSES;
}

void *dheap_alloc(dheap_t *h, size_t size, size_t align)
{
    if (size - 1u >= SIZE_MASK - DHEAP_GRAIN - TAIL) return NULL;
    uint32_t n = round_up((uint32_t)size + TAIL);
    uint32_t b = find(h, n, (uint32_t)align);
    if (!b) return NULL;

    uint32_t have = size_of(*at(h, b)), flags = 0, gap = 0;
    if (align > DHEAP_GRAIN) gap = gap_for(h, b, (uint32_t)align);
    else if (n <= DHEAP_SMALL && have - n >= SMALLEST) gap = have - n;
    if (gap && SAME_LIST(h, gap - DHEAP_OVERHEAD, have)) {
        /* What stays free is where it was and in the same class: it only gets shorter. */
        *at(h, b) = MARK | (gap - DHEAP_OVERHEAD) | FREE;
        *at(h, b + gap - DHEAP_OVERHEAD) = b;
    } else {
        take(h, b);
        if (gap) put(h, b, gap - DHEAP_OVERHEAD);
    }
    if (gap) {
        b += gap;
        have -= gap;
        flags = PREV_FREE;
    }
    *at(h, after(b, have)) &= ~PREV_FREE;
    have = cut(h, b, have, n);
    uint32_t *tag = at(h, b);
    *tag = MARK | have | flags;
    lower(h, have + DHEAP_OVERHEAD);
    tail_write(h, b, have, (uint32_t)size);
    return tag + 1;
}

static inline dheap_error_t inspect(const dheap_t *h, uint32_t b, uint32_t tag)
{
    if ((tag & (MARK_MASK | FREE)) != MARK) return (tag & MARK_MASK) == MARK ? DHEAP_FREED_TWICE : DHEAP_NOT_A_BLOCK;
    uint32_t size = size_of(tag);
    if (size < DHEAP_MIN || size > h->end - b - DHEAP_OVERHEAD) return DHEAP_NOT_A_BLOCK;
    if ((*at(h, after(b, size)) & (MARK_MASK | PREV_FREE)) != MARK || !tail_good(h, b, size)) return DHEAP_OVERRUN;
    return DHEAP_OK;
}

dheap_error_t dheap_inspect(const dheap_t *h, const void *p)
{
    uint32_t b = pos_of(h, p);
    if ((b & 3u) || b < sizeof(dheap_t) || b >= h->end) return DHEAP_NOT_A_BLOCK;
    return inspect(h, b, *at(h, b));
}

dheap_error_t dheap_free(dheap_t *h, void *p)
{
    dheap_error_t bad = dheap_inspect(h, p);
    if (bad) return bad;
    uint32_t b = pos_of(h, p), tag = *at(h, b), size = size_of(tag);
    h->free_bytes += size + DHEAP_OVERHEAD;

    uint32_t next = after(b, size), next_tag = *at(h, next);
    if (next_tag & FREE) {
        take(h, next);
        size += DHEAP_OVERHEAD + size_of(next_tag);
    }
    if (tag & PREV_FREE) {
        uint32_t prev = *at(h, b - DHEAP_OVERHEAD);
        *at(h, b) = 0;                               /* a second free of the same address finds no mark */
        take(h, prev);
        size += b - prev;
        b = prev;
    }
    put(h, b, size);
    return DHEAP_OK;
}

bool dheap_resize(dheap_t *h, void *p, size_t size)
{
    if (size - 1u >= SIZE_MASK - DHEAP_GRAIN - TAIL) return false;
    uint32_t n = round_up((uint32_t)size + TAIL), b = pos_of(h, p), tag = *at(h, b), had = size_of(tag), have = had;
    if (n > have) {
        uint32_t next = after(b, have), next_tag = *at(h, next);
        if (!(next_tag & FREE) || have + DHEAP_OVERHEAD + size_of(next_tag) < n) return false;
        take(h, next);
        have += DHEAP_OVERHEAD + size_of(next_tag);
        *at(h, after(b, have)) &= ~PREV_FREE;
    }
    have = cut(h, b, have, n);
    *at(h, b) = MARK | have | (tag & PREV_FREE);
    h->free_bytes += had;
    lower(h, have);
    tail_write(h, b, have, (uint32_t)size);
    return true;
}

dheap_t *dheap_init(void *start, size_t size, size_t later)
{
    uintptr_t lo = ((uintptr_t)start + DHEAP_GRAIN - 1u) & ~(uintptr_t)(DHEAP_GRAIN - 1u);
    uintptr_t hi = ((uintptr_t)start + size) & ~(uintptr_t)(DHEAP_GRAIN - 1u);
    if (!start || size > DHEAP_MAX_SIZE || later > DHEAP_MAX_SIZE - size ||
        size < sizeof(dheap_t) + 2u * DHEAP_GRAIN + 2u * DHEAP_OVERHEAD + DHEAP_MIN) {
        return NULL;
    }

    uint32_t classes = class_raw((uint32_t)(size + later)) + 1u;
    if (classes > CLASSES) classes = CLASSES;
    /* The first tag is where the block behind it is aligned. */
    uint32_t b = round_up((uint32_t)(sizeof(dheap_t) + classes * sizeof(uint32_t)));
    if (hi - lo < b + 2u * DHEAP_OVERHEAD + DHEAP_MIN) return NULL;

    dheap_t *h = (dheap_t *)lo;
    uint32_t end = (uint32_t)(hi - lo) - DHEAP_OVERHEAD;
    h->end = end;
    h->classes = classes;
    h->map[0] = h->map[1] = 0;
    for (uint32_t c = 0; c < classes; c++) h->list[c] = 0;
    h->free_bytes = h->min_free = end - b;
    *at(h, end) = MARK;
    put(h, b, end - b - DHEAP_OVERHEAD);
    return h;
}

bool dheap_join(dheap_t *h, uintptr_t new_end)
{
    uint32_t old = h->end, end = (uint32_t)((new_end & ~(uintptr_t)(DHEAP_GRAIN - 1u)) - (uintptr_t)h) - DHEAP_OVERHEAD;
    if (new_end <= (uintptr_t)at(h, old) || end - old < SMALLEST || end > SIZE_MASK) return false;
    /* The closing tag becomes the tag of a used block as long as the new memory, which is then freed. */
    h->end = end;
    *at(h, end) = MARK;
    *at(h, old) = (*at(h, old) & PREV_FREE) | MARK | (end - old - DHEAP_OVERHEAD);
    tail_write(h, old, end - old - DHEAP_OVERHEAD, end - old - DHEAP_OVERHEAD - TAIL);
    uint32_t low = h->min_free, was = h->free_bytes;
    dheap_free(h, at(h, old) + 1);
    /* The heap was never lower than this, the new memory counted. */
    h->min_free = low + (h->free_bytes - was);
    return true;
}

size_t dheap_block_size(const void *p)
{
    const uint32_t *tag = (const uint32_t *)p - 1;
#ifdef DHEAP_DEBUG
    return tag[size_of(*tag) / 4u] ^ TAIL_KEY;
#else
    return size_of(*tag);
#endif
}
size_t dheap_free_bytes(const dheap_t *h) { return h->free_bytes; }
size_t dheap_min_free(const dheap_t *h) { return h->min_free; }
size_t dheap_table_bytes(const dheap_t *h) { return round_up((uint32_t)(sizeof(dheap_t) + h->classes * sizeof(uint32_t))) + DHEAP_OVERHEAD; }
size_t dheap_capacity(const dheap_t *h) { return h->end + DHEAP_OVERHEAD - dheap_table_bytes(h); }

size_t dheap_largest(const dheap_t *h)
{
    uint32_t w = h->map[1] ? 1u : 0u, largest = 0, steps = DHEAP_STEPS_LAST;
    if (!h->map[w]) return 0;
    for (uint32_t b = h->list[w * 32u + 31u - (uint32_t)__builtin_clz(h->map[w])]; b && steps; b = at(h, b)[1], steps--) {
        uint32_t size = size_of(*at(h, b));
        if (size > largest) largest = size;
    }
    return largest > TAIL ? largest - TAIL : 0;
}

void dheap_walk(const dheap_t *h, bool (*each)(void *p, size_t size, bool used, void *arg), void *arg)
{
    for (uint32_t b = (uint32_t)dheap_table_bytes(h) - DHEAP_OVERHEAD; b < h->end;) {
        uint32_t tag = *at(h, b), size = size_of(tag);
        if ((tag & MARK_MASK) != MARK || size < DHEAP_MIN) return;
        if (!each(at(h, b) + 1, size, !(tag & FREE), arg)) return;
        b = after(b, size);
    }
}

bool dheap_check(const dheap_t *h)
{
    uint32_t free_blocks = 0, free_bytes = 0, prev = 0, b = (uint32_t)dheap_table_bytes(h) - DHEAP_OVERHEAD;
    while (b < h->end) {
        uint32_t tag = *at(h, b), size = size_of(tag);
        if ((tag & MARK_MASK) != MARK || size < DHEAP_MIN || size > h->end - b - DHEAP_OVERHEAD) return false;
        if (((uintptr_t)at(h, b) + DHEAP_OVERHEAD) % DHEAP_GRAIN) return false;
        if (!!(tag & PREV_FREE) != !!prev || (prev && *at(h, b - DHEAP_OVERHEAD) != prev)) return false;
        if (tag & FREE) {
            if (prev) return false;
            free_blocks++;
            free_bytes += size + DHEAP_OVERHEAD;
        }
        prev = (tag & FREE) ? b : 0;
        if (!prev && !tail_good(h, b, size)) return false;
        b = after(b, size);
    }
    if (b != h->end || (*at(h, b) & ~PREV_FREE) != MARK || !!(*at(h, b) & PREV_FREE) != !!prev) return false;
    if (free_bytes != h->free_bytes || h->min_free > h->free_bytes) return false;
    for (uint32_t c = 0; c < CLASSES; c++) {
        uint32_t first = c < h->classes ? h->list[c] : 0, before = 0;
        if (!!first != !!(h->map[c / 32u] >> (c % 32u) & 1u)) return false;
        for (uint32_t f = first; f; before = f, f = at(h, f)[1]) {
            uint32_t tag = f < h->end ? *at(h, f) : 0;
            if ((tag & (MARK_MASK | FREE)) != (MARK | FREE) || class_of(h, size_of(tag)) != c || at(h, f)[2] != before ||
                free_blocks-- == 0) {
                return false;
            }
        }
    }
    return free_blocks == 0;
}
