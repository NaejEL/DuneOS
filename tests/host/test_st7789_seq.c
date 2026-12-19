/*
 * lib/st7789/st7789_seq.c, compiled from the shipped source: the exact stream
 * of commands, parameter bytes and delays the init and the window emit, and
 * the RGB565 byte-swap (DUP-02).
 */

#include <errno.h>
#include <stdint.h>
#include <string.h>

#include "duneos/st7789_seq.h"
#include "tassert.h"

enum { K_CMD, K_DATA, K_DELAY };

typedef struct {
    int      kind;
    unsigned v;
} item_t;

typedef struct {
    item_t items[64];
    int    n;
    int    fail_at;
} rec_t;

static void push(rec_t *r, int kind, unsigned v)
{
    if (r->n < 64) { r->items[r->n].kind = kind; r->items[r->n].v = v; }
    r->n++;
}

static int r_cmd(void *ctx, uint8_t c)
{
    rec_t *r = ctx;
    if (r->fail_at >= 0 && r->n == r->fail_at) return -EIO;
    push(r, K_CMD, c);
    return 0;
}

static int r_data(void *ctx, const void *buf, size_t len)
{
    rec_t *r = ctx;
    const uint8_t *p = buf;
    for (size_t i = 0; i < len; i++) push(r, K_DATA, p[i]);
    return 0;
}

static int r_delay(void *ctx, unsigned ms)
{
    push(ctx, K_DELAY, ms);
    return 0;
}

static const st7789_io_t IO = { r_cmd, r_data, r_delay };

static void rec_init(rec_t *r)
{
    memset(r, 0, sizeof *r);
    r->fail_at = -1;
}

#define C(x) { K_CMD, (x) }
#define D(x) { K_DATA, (x) }
#define W(x) { K_DELAY, (x) }

static void expect(const rec_t *r, const item_t *want, int n, const char *what)
{
    if (r->n != n) {
        t_run++; t_fail++;
        fprintf(stderr, "  FAIL %s: %d items (want %d)\n", what, r->n, n);
        return;
    }
    for (int i = 0; i < n; i++) {
        if (r->items[i].kind != want[i].kind || r->items[i].v != want[i].v) {
            t_run++; t_fail++;
            fprintf(stderr, "  FAIL %s: item %d is (%d,0x%02X), want (%d,0x%02X)\n",
                    what, i, r->items[i].kind, r->items[i].v, want[i].kind, want[i].v);
            return;
        }
    }
    CHECK(1);
}

static void case_init_stream(uint8_t madctl, const char *what)
{
    const item_t want[] = {
        C(0x01), W(120),
        C(0x11), W(120),
        C(0x36), D(madctl),
        C(0x3A), D(0x55),
        C(0xB0), D(0x00), D(0xF0),
        C(0x21),
        C(0x13), W(10),
        C(0x29), W(10),
    };
    rec_t r;
    rec_init(&r);
    CHECK_INT(st7789_seq_init(&IO, &r, madctl), 0);
    expect(&r, want, (int)(sizeof want / sizeof want[0]), what);
}

static void case_init_stops_on_transport_error(void)
{
    rec_t r;
    rec_init(&r);
    r.fail_at = 4;
    CHECK_INT(st7789_seq_init(&IO, &r, 0x60), -EIO);
    CHECK_INT(r.n, 4);
}

static void case_init_rejects_a_bad_io(void)
{
    st7789_io_t half = { r_cmd, r_data, NULL };
    rec_t r;
    rec_init(&r);
    CHECK_INT(st7789_seq_init(NULL, &r, 0), -EINVAL);
    CHECK_INT(st7789_seq_init(&half, &r, 0), -EINVAL);
    CHECK_INT(r.n, 0);
}

static void case_sleep(void)
{
    rec_t r;
    const item_t in[]  = { C(0x10), W(5) };
    const item_t out[] = { C(0x11), W(120) };
    rec_init(&r);
    CHECK_INT(st7789_seq_sleep_in(&IO, &r), 0);
    expect(&r, in, 2, "sleep_in");
    rec_init(&r);
    CHECK_INT(st7789_seq_sleep_out(&IO, &r), 0);
    expect(&r, out, 2, "sleep_out");
}

static void case_invert(void)
{
    rec_t r;
    const item_t off[] = { C(0x20) };
    const item_t on[]  = { C(0x21) };
    rec_init(&r);
    CHECK_INT(st7789_seq_invert(&IO, &r, 0), 0);
    expect(&r, off, 1, "invert off");
    rec_init(&r);
    CHECK_INT(st7789_seq_invert(&IO, &r, 1), 0);
    expect(&r, on, 1, "invert on");
    CHECK_INT(st7789_seq_invert(NULL, &r, 0), -EINVAL);
}

static void window_case(const st7789_geom_t *g, uint16_t x, uint16_t y, uint16_t w,
                        uint16_t h, const uint8_t cas[4], const uint8_t ras[4],
                        const char *what)
{
    const item_t want[] = {
        C(0x2A), D(cas[0]), D(cas[1]), D(cas[2]), D(cas[3]),
        C(0x2B), D(ras[0]), D(ras[1]), D(ras[2]), D(ras[3]),
        C(0x2C),
    };
    rec_t r;
    rec_init(&r);
    CHECK_INT(st7789_seq_window(&IO, &r, g, x, y, w, h), 0);
    expect(&r, want, (int)(sizeof want / sizeof want[0]), what);
}

static void case_windows(void)
{
    const st7789_geom_t cardputer = { .swap_xy = 1, .col_offset = 53, .row_offset = 40 };
    const st7789_geom_t tembed    = { .swap_xy = 1, .col_offset = 35, .row_offset = 0 };
    const st7789_geom_t portrait  = { .swap_xy = 0, .col_offset = 52, .row_offset = 40 };

    window_case(&cardputer, 0, 0, 240, 135,
                (const uint8_t[]){ 0x00, 0x28, 0x01, 0x17 },
                (const uint8_t[]){ 0x00, 0x35, 0x00, 0xBB }, "cardputer full");
    window_case(&tembed, 0, 0, 320, 170,
                (const uint8_t[]){ 0x00, 0x00, 0x01, 0x3F },
                (const uint8_t[]){ 0x00, 0x23, 0x00, 0xCC }, "tembed full");
    window_case(&cardputer, 10, 5, 20, 8,
                (const uint8_t[]){ 0x00, 0x32, 0x00, 0x45 },
                (const uint8_t[]){ 0x00, 0x3A, 0x00, 0x41 }, "cardputer interior");
    window_case(&tembed, 10, 5, 20, 8,
                (const uint8_t[]){ 0x00, 0x0A, 0x00, 0x1D },
                (const uint8_t[]){ 0x00, 0x28, 0x00, 0x2F }, "tembed interior");
    /* swap_xy = 0: col_offset goes to CASET, row_offset to RASET. */
    window_case(&portrait, 3, 4, 10, 20,
                (const uint8_t[]){ 0x00, 0x37, 0x00, 0x40 },
                (const uint8_t[]){ 0x00, 0x2C, 0x00, 0x3F }, "portrait");
}

static void case_window_rejects_empty(void)
{
    const st7789_geom_t g = { 0 };
    rec_t r;
    rec_init(&r);
    CHECK_INT(st7789_seq_window(&IO, &r, &g, 0, 0, 0, 5), -EINVAL);
    CHECK_INT(st7789_seq_window(&IO, &r, &g, 0, 0, 5, 0), -EINVAL);
    CHECK_INT(st7789_seq_window(&IO, &r, NULL, 0, 0, 5, 5), -EINVAL);
    CHECK_INT(r.n, 0);
}

static void case_swap(void)
{
    uint16_t one = 0xF800, blue = 0x001F, out = 0;
    st7789_swap565(&out, &one, 1);
    CHECK_INT(out, 0x00F8);
    st7789_swap565(&out, &blue, 1);
    CHECK_INT(out, 0x1F00);

    static const size_t lens[] = { 0, 1, 320 };
    for (size_t k = 0; k < 3; k++) {
        size_t n = lens[k];
        uint16_t src[321], mid[321], back[321];
        for (size_t i = 0; i < 321; i++) { src[i] = (uint16_t)(i * 2654u + 7u); mid[i] = back[i] = 0xBEEF; }
        st7789_swap565(mid, src, n);
        st7789_swap565(back, mid, n);
        CHECK(memcmp(back, src, n * sizeof src[0]) == 0);
        CHECK_INT(mid[n], 0xBEEF);
        CHECK_INT(back[n], 0xBEEF);
    }

    uint16_t inplace[3] = { 0x1234, 0xABCD, 0x0001 };
    st7789_swap565(inplace, inplace, 3);
    CHECK_INT(inplace[0], 0x3412);
    CHECK_INT(inplace[1], 0xCDAB);
    CHECK_INT(inplace[2], 0x0100);
}

int main(void)
{
    case_init_stream(0x60, "init madctl 0x60");
    case_init_stream(0xA0, "init madctl 0xA0");
    case_init_stops_on_transport_error();
    case_init_rejects_a_bad_io();
    case_sleep();
    case_invert();
    case_windows();
    case_window_rejects_empty();
    case_swap();
    return t_report("test_st7789_seq");
}
