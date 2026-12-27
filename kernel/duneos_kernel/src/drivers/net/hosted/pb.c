#include "pb.h"

#include <string.h>

enum { VARINT = 0, FIXED64 = 1, BYTES = 2, FIXED32 = 5 };

#define VARINT_MAX 10

static size_t varint(uint8_t out[VARINT_MAX], uint64_t v)
{
    size_t n = 0;
    do {
        out[n++] = (uint8_t)((v & 0x7f) | (v > 0x7f ? 0x80 : 0));
        v >>= 7;
    } while (v);
    return n;
}

static void put(pb_writer_t *w, const void *p, size_t n)
{
    if (w->full || n > w->cap - w->len) {
        w->full = true;
        return;
    }
    if (n) memcpy(w->buf + w->len, p, n);
    w->len += n;
}

static void put_varint(pb_writer_t *w, uint64_t v)
{
    uint8_t b[VARINT_MAX];
    put(w, b, varint(b, v));
}

void pb_int(pb_writer_t *w, unsigned field, int64_t v)
{
    if (v == 0) return;
    put_varint(w, field << 3 | VARINT);
    put_varint(w, (uint64_t)v);
}

void pb_bytes(pb_writer_t *w, unsigned field, const void *p, size_t n)
{
    if (n == 0) return;
    put_varint(w, field << 3 | BYTES);
    put_varint(w, n);
    put(w, p, n);
}

size_t pb_open(pb_writer_t *w, unsigned field)
{
    put_varint(w, field << 3 | BYTES);
    return w->len;
}

/* The length goes in front once it is known. */
void pb_close(pb_writer_t *w, size_t mark)
{
    if (w->full) return;
    uint8_t b[VARINT_MAX];
    size_t  body = w->len - mark, n = varint(b, body);
    if (n > w->cap - w->len) {
        w->full = true;
        return;
    }
    memmove(w->buf + mark + n, w->buf + mark, body);
    memcpy(w->buf + mark, b, n);
    w->len += n;
}

static bool get_varint(pb_reader_t *r, uint64_t *out)
{
    uint64_t v = 0;
    for (unsigned shift = 0; shift < 7 * VARINT_MAX && r->p < r->end; shift += 7) {
        uint8_t b = *r->p++;
        v |= (uint64_t)(b & 0x7f) << shift;
        if (!(b & 0x80)) {
            *out = v;
            return true;
        }
    }
    return false;
}

static bool get(pb_reader_t *r, pb_field_t *f)
{
    uint64_t key, len;
    if (!get_varint(r, &key) || key >> 32 || (key >> 3) == 0) return false;
    *f = (pb_field_t){ .field = (unsigned)(key >> 3) };
    switch (key & 7) {
    case VARINT:
        return get_varint(r, &f->num);
    case BYTES:
        if (!get_varint(r, &len) || len > (size_t)(r->end - r->p)) return false;
        f->nested = true;
        break;
    case FIXED64: len = 8; break;       /* the messages have none: stepped over */
    case FIXED32: len = 4; break;
    default:      return false;
    }
    if (len > (size_t)(r->end - r->p)) return false;
    f->data = r->p;
    f->len  = (size_t)len;
    r->p   += len;
    return true;
}

bool pb_next(pb_reader_t *r, pb_field_t *f)
{
    if (r->bad || r->p == r->end) return false;
    if (get(r, f)) return true;
    r->bad = true;
    return false;
}
