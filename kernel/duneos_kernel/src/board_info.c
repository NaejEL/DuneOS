#include "board_info.h"

#include <limits.h>
#include <string.h>

static bool cmp_bytes(board_info_cmp_t *c, const char *p, size_t n)
{
    char piece[16];
    while (n) {
        size_t want = n < sizeof piece ? n : sizeof piece;
        int got = c->rd(c->rctx, piece, want);
        if (got <= 0 || memcmp(piece, p, (size_t)got) != 0) return false;
        p += got;
        n -= (size_t)got;
    }
    return true;
}

void board_info_cmp_emit(void *ctx, const char *buf, int n)
{
    board_info_cmp_t *c = ctx;
    if (c->differ) return;

    const char *p = buf;
    size_t left = (size_t)n;
    if (c->first) {
        c->first = false;
        const char *h = strstr(buf, "heap: ");
        if (!h) { c->differ = true; return; }
        size_t head = (size_t)(h - buf) + 6;
        if (!cmp_bytes(c, buf, head)) { c->differ = true; return; }

        unsigned old = 0;
        int digits = 0;
        char ch = 0;
        for (;;) {
            if (c->rd(c->rctx, &ch, 1) != 1) { c->differ = true; return; }
            if (ch < '0' || ch > '9') break;
            unsigned d = (unsigned)(ch - '0');
            if ((digits == 1 && old == 0) || old > (UINT_MAX - d) / 10u) {
                c->differ = true;
                return;
            }
            old = old * 10 + d;
            digits++;
        }
        unsigned gap = old > c->heap_new ? old - c->heap_new : c->heap_new - old;
        if (digits == 0 || gap >= BOARD_INFO_HEAP_TOLERANCE) { c->differ = true; return; }

        p = buf + head;
        while (*p >= '0' && *p <= '9') p++;
        if (*p != ch) { c->differ = true; return; }
        p++;
        left = (size_t)(buf + n - p);
    }
    if (!cmp_bytes(c, p, left)) c->differ = true;
}

bool board_info_cmp_end(board_info_cmp_t *c)
{
    if (c->differ) return true;
    char extra;
    return c->rd(c->rctx, &extra, 1) != 0;
}
