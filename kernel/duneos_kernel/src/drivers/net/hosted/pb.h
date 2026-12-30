#pragma once
/*
 * pb.h — the part of protobuf's wire format that the companion's messages use: integers and
 * length-delimited fields. Written as protobuf-c writes proto3: a zero or an empty string is left out,
 * a nested message is there even when empty.
 */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct {
    uint8_t *buf;
    size_t   cap, len;
    bool     full;      /* something did not fit: the buffer is not a message */
} pb_writer_t;

void   pb_int  (pb_writer_t *w, unsigned field, int64_t v);     /* int32, uint32, bool, enum */
void   pb_bytes(pb_writer_t *w, unsigned field, const void *p, size_t n);
/* A nested message: what is written between the two is inside. */
size_t pb_open (pb_writer_t *w, unsigned field);
void   pb_close(pb_writer_t *w, size_t mark);

typedef struct {
    const uint8_t *p, *end;
    bool           bad;
} pb_reader_t;

typedef struct {
    unsigned       field;
    bool           nested;      /* data and len, else num */
    uint64_t       num;
    const uint8_t *data;
    size_t         len;
} pb_field_t;

static inline pb_reader_t pb_reader(const void *p, size_t n)
{
    return (pb_reader_t){ .p = p, .end = (const uint8_t *)p + n };
}

/* The next field. False at the end, and at the first byte that is no protobuf (`bad`). */
bool pb_next(pb_reader_t *r, pb_field_t *f);
