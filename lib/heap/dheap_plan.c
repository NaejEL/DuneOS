#include "duneos/dheap_regions.h"

#include <string.h>

/* Below this a piece is not worth its table. */
#define PIECE_MIN 256u

static void sort(dheap_hole_t *a, unsigned n)
{
    for (unsigned i = 1; i < n; i++) {
        dheap_hole_t x = a[i];
        unsigned j = i;
        for (; j > 0 && a[j - 1].start > x.start; j--) a[j] = a[j - 1];
        a[j] = x;
    }
}

static bool same(const dheap_caps_t *a, const dheap_caps_t *b) { return memcmp(a, b, sizeof(*a)) == 0; }

/* One free stretch of a span. A piece that is all late has end == start until it finds one to join. */
static bool add(dheap_piece_t *out, unsigned *n, unsigned max, uintptr_t start, uintptr_t end, const dheap_span_t *s)
{
    for (unsigned i = 0; i < *n; i++) {
        dheap_piece_t *p = &out[i];
        if (!same(&p->caps, &s->caps)) continue;
        bool early = p->end > p->start;
        if (p->late_end == start && (s->late || p->end == p->late_end)) {
            p->late_end = end;
            if (!s->late) p->end = end;
            return true;
        }
        if (end == p->start && (!s->late || !early)) {
            p->start = start;
            if (s->late) p->end = start;
            else if (!early) p->end = end;
            return true;
        }
    }
    if (end - start < PIECE_MIN) return true;
    if (*n == max) return false;
    out[(*n)++] = (dheap_piece_t){ .start = start, .end = s->late ? start : end, .late_end = end, .caps = s->caps };
    return true;
}

unsigned dheap_plan(const dheap_span_t *spans, unsigned nspans, dheap_hole_t *holes, unsigned nholes,
                    dheap_piece_t *out, unsigned max)
{
    unsigned n = 0;
    sort(holes, nholes);
    for (unsigned s = 0; s < nspans; s++) {
        uintptr_t from = spans[s].start;
        for (unsigned i = 0; i <= nholes; i++) {
            uintptr_t to = i < nholes ? holes[i].start : spans[s].end;
            uintptr_t next = i < nholes ? holes[i].end : spans[s].end;
            if (to > spans[s].end) to = spans[s].end;
            from = (from + 3u) & ~(uintptr_t)3u;
            to &= ~(uintptr_t)3u;
            if (to > from && !add(out, &n, max, from, to, &spans[s])) return max + 1u;
            if (next > from) from = next;
            if (from >= spans[s].end) break;
        }
    }
    return n;
}
