#include "duneos/ir_encode.h"
#include "duneos/lirc_ioctl.h"

#include <errno.h>

/* Timing constants, kept in lock-step with ir_decode.c. */
enum { NEC_HDR_MARK = 9000, NEC_HDR_SPACE = 4500, NEC_RPT_SPACE = 2250,
       NEC_BIT_MARK = 562, NEC_ZERO_SPACE = 562, NEC_ONE_SPACE = 1687 };
enum { RC5_HALF = 889, RC5_BITS = 14 };
enum { SIRC_HDR_MARK = 2400, SIRC_SPACE = 600, SIRC_ONE_MARK = 1200,
       SIRC_ZERO_MARK = 600 };

/* A cursor over the caller's buffer: every append is bounds-checked, and the
 * first overflow sticks so the caller sees one -EINVAL rather than a partial
 * frame. */
typedef struct {
    uint32_t *out;
    size_t    cap;
    size_t    n;
    bool      overflow;
} wbuf_t;

static void put(wbuf_t *w, uint32_t tag, uint32_t us)
{
    if (w->n >= w->cap) { w->overflow = true; return; }
    w->out[w->n++] = tag | (us & LIRC_VALUE_MASK);
}

static void pulse(wbuf_t *w, uint32_t us) { put(w, LIRC_MODE2_PULSE, us); }
static void space(wbuf_t *w, uint32_t us) { put(w, LIRC_MODE2_SPACE, us); }

/* ----- NEC --------------------------------------------------------------- */

static int encode_nec(const ir_frame_t *f, wbuf_t *w)
{
    if (f->repeat) {
        pulse(w, NEC_HDR_MARK);
        space(w, NEC_RPT_SPACE);
        pulse(w, NEC_BIT_MARK);
        return 0;
    }

    uint8_t a, na, c, nc;
    if (f->proto == IR_PROTO_NEC) {
        a  = (uint8_t)f->address;
        na = (uint8_t)~a;
    } else {
        a  = (uint8_t)f->address;
        na = (uint8_t)(f->address >> 8);
    }
    c  = (uint8_t)f->command;
    nc = (uint8_t)~c;
    uint32_t v = (uint32_t)a | ((uint32_t)na << 8) | ((uint32_t)c << 16) |
                 ((uint32_t)nc << 24);

    pulse(w, NEC_HDR_MARK);
    space(w, NEC_HDR_SPACE);
    for (int b = 0; b < 32; b++) {
        pulse(w, NEC_BIT_MARK);
        space(w, (v >> b) & 1u ? NEC_ONE_SPACE : NEC_ZERO_SPACE);
    }
    pulse(w, NEC_BIT_MARK);
    return 0;
}

/* ----- RC5 / RC5X: 14 Manchester bits, MSB-first, 1 = space-then-mark ----- */

static int encode_rc5(const ir_frame_t *f, wbuf_t *w)
{
    unsigned s2     = f->proto == IR_PROTO_RC5 ? 1u : 0u;
    unsigned toggle = f->toggle ? 1u : 0u;
    uint16_t v = (uint16_t)((1u << 13) | (s2 << 12) | (toggle << 11) |
                            ((f->address & 0x1Fu) << 6) | (f->command & 0x3Fu));

    /* Two half-bit levels per bit: 1 -> {space, mark}, 0 -> {mark, space}.
     * The leading half of the first bit is the idle space; the decoder skips a
     * leading space, so the emitted frame starts at the first mark and ends at
     * the last (ir_decode.c re-adds a trailing 0 half lost to the idle). */
    uint8_t half[2 * RC5_BITS];
    for (int b = 0; b < RC5_BITS; b++) {
        unsigned bit = (v >> (RC5_BITS - 1 - b)) & 1u;
        half[2 * b]     = bit ? 0u : 1u;
        half[2 * b + 1] = bit ? 1u : 0u;
    }

    size_t first = 0, last = 0;
    bool   seen = false;
    for (size_t i = 0; i < sizeof(half); i++) {
        if (half[i]) { if (!seen) { first = i; seen = true; } last = i; }
    }
    if (!seen) return -EINVAL;

    size_t i = first;
    while (i <= last) {
        size_t run = 1;
        while (i + run <= last && half[i + run] == half[i]) run++;
        uint32_t us = (uint32_t)run * RC5_HALF;
        if (half[i]) pulse(w, us);
        else         space(w, us);
        i += run;
    }
    return 0;
}

/* ----- Sony SIRC: 2400/600 header, 1200 = 1 / 600 = 0 marks, LSB-first ---- */

static int encode_sirc(const ir_frame_t *f, wbuf_t *w)
{
    int bits;
    uint32_t v;
    switch (f->proto) {
    case IR_PROTO_SIRC12:
        bits = 12;
        v = (f->command & 0x7Fu) | ((uint32_t)(f->address & 0x1Fu) << 7);
        break;
    case IR_PROTO_SIRC15:
        bits = 15;
        v = (f->command & 0x7Fu) | ((uint32_t)(f->address & 0xFFu) << 7);
        break;
    case IR_PROTO_SIRC20:
        bits = 20;
        v = (f->command & 0x7Fu) | ((uint32_t)(f->address & 0x1Fu) << 7) |
            ((uint32_t)(f->extended & 0xFFu) << 12);
        break;
    default:
        return -EINVAL;
    }

    pulse(w, SIRC_HDR_MARK);
    space(w, SIRC_SPACE);
    for (int b = 0; b < bits; b++) {
        pulse(w, (v >> b) & 1u ? SIRC_ONE_MARK : SIRC_ZERO_MARK);
        /* No trailing space after the last bit: the frame ends on a mark, as
         * the decoder expects. */
        if (b != bits - 1) space(w, SIRC_SPACE);
    }
    return 0;
}

int ir_encode(const ir_frame_t *frame, uint32_t *out, size_t cap)
{
    if (!frame || !out) return -EINVAL;
    wbuf_t w = { .out = out, .cap = cap };

    int rc;
    switch (frame->proto) {
    case IR_PROTO_NEC:
    case IR_PROTO_NEC_EXT:
        rc = encode_nec(frame, &w);
        break;
    case IR_PROTO_RC5:
    case IR_PROTO_RC5X:
        rc = encode_rc5(frame, &w);
        break;
    case IR_PROTO_SIRC12:
    case IR_PROTO_SIRC15:
    case IR_PROTO_SIRC20:
        rc = encode_sirc(frame, &w);
        break;
    default:
        return -EINVAL;
    }
    if (rc < 0) return rc;
    if (w.overflow) return -EINVAL;
    return (int)w.n;
}

int ir_encode_raw(const uint32_t *durations_us, size_t n,
                  uint32_t *out, size_t cap)
{
    if (!durations_us || !out || n == 0) return -EINVAL;
    if (n > cap) return -EINVAL;
    for (size_t i = 0; i < n; i++) {
        uint32_t tag = (i % 2) == 0 ? LIRC_MODE2_PULSE : LIRC_MODE2_SPACE;
        out[i] = tag | (durations_us[i] & LIRC_VALUE_MASK);
    }
    return (int)n;
}
