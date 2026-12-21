#include "duneos/ir_encode.h"
#include "duneos/lirc_ioctl.h"
#include "ir_timing.h"

#include <errno.h>

enum { RC5_BITS = 14 };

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

/* ----- pulse-distance protocols ------------------------------------------ */

/* Header, `nbits` of `value` LSB-first as a mark and a space each, a stop
 * mark: the frame ends on a mark, as the decoder expects. */
static void pdm(wbuf_t *w, const ir_pdm_t *s, uint64_t value, unsigned nbits)
{
    pulse(w, s->hdr_mark);
    space(w, s->hdr_space);
    for (unsigned b = 0; b < nbits; b++) {
        pulse(w, s->bit_mark);
        space(w, (value >> b) & 1u ? s->one_space : s->zero_space);
    }
    pulse(w, s->bit_mark);
}

static uint64_t mask(unsigned bits) { return ((uint64_t)1 << bits) - 1; }

static int encode_nec_family(const ir_frame_t *f, wbuf_t *w)
{
    if (f->repeat && f->proto == IR_PROTO_NEC) {
        pulse(w, IR_PDM_NEC.hdr_mark);
        space(w, IR_NEC_RPT_SPACE);
        pulse(w, IR_PDM_NEC.bit_mark);
        return 0;
    }

    uint64_t a = f->address, c = f->command, v;
    unsigned nbits = 32;
    switch (f->proto) {
    case IR_PROTO_NEC:
        a &= 0xFF; c &= 0xFF;
        v = a | (~a & 0xFF) << 8 | c << 16 | (~c & 0xFF) << 24;
        break;
    case IR_PROTO_NEC_EXT:
        v = (a & 0xFFFF) | (c & 0xFFFF) << 16;
        break;
    case IR_PROTO_NEC42:
        a &= 0x1FFF; c &= 0xFF;
        v = a | (~a & 0x1FFF) << 13 | c << 26 | (~c & 0xFF) << 34;
        nbits = 42;
        break;
    default: /* IR_PROTO_NEC42_EXT */
        v = (a & 0x1FFF) | ((a >> 13) & 0x1FFF) << 13 | (c & 0xFF) << 26 |
            ((c >> 8) & 0xFF) << 34;
        nbits = 42;
        break;
    }
    pdm(w, &IR_PDM_NEC, v, nbits);
    return 0;
}

static int encode_samsung(const ir_frame_t *f, wbuf_t *w)
{
    uint64_t a = f->address & 0xFF, c = f->command & 0xFF;
    pdm(w, &IR_PDM_SAMSUNG, a | a << 8 | c << 16 | (~c & 0xFF) << 24, 32);
    return 0;
}

/* Pioneer is NEC's layout plus one more, zero, bit. */
static int encode_pioneer(const ir_frame_t *f, wbuf_t *w)
{
    uint64_t a = f->address & 0xFF, c = f->command & 0xFF;
    pdm(w, &IR_PDM_PIONEER, a | (~a & 0xFF) << 8 | c << 16 | (~c & 0xFF) << 24, 33);
    return 0;
}

static int encode_rca(const ir_frame_t *f, wbuf_t *w)
{
    uint64_t a = f->address & 0xF, c = f->command & 0xFF;
    pdm(w, &IR_PDM_RCA, a | c << 4 | (~a & 0xF) << 12 | (~c & 0xFF) << 16, 24);
    return 0;
}

static int encode_kaseikyo(const ir_frame_t *f, wbuf_t *w)
{
    uint32_t a = f->address, c = f->command;
    uint8_t id = (a >> 24) & 3, genre1 = (a >> 4) & 0xF, genre2 = a & 0xF;
    uint16_t vendor = (uint16_t)(a >> 8);
    uint8_t d[6];
    d[0] = (uint8_t)vendor;
    d[1] = (uint8_t)(vendor >> 8);
    uint8_t vp = d[0] ^ d[1];
    vp = (uint8_t)((vp & 0xF) ^ (vp >> 4));
    d[2] = (uint8_t)((vp & 0xF) | (genre1 << 4));
    d[3] = (uint8_t)(genre2 | ((c & 0xF) << 4));
    d[4] = (uint8_t)((id << 6) | ((c >> 4) & 0x3F));
    d[5] = d[2] ^ d[3] ^ d[4];
    uint64_t v = 0;
    for (int i = 0; i < 6; i++) v |= (uint64_t)d[i] << (8 * i);
    pdm(w, &IR_PDM_KASEIKYO, v & mask(48), 48);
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
        uint32_t us = (uint32_t)run * IR_RC5_HALF;
        if (half[i]) pulse(w, us);
        else         space(w, us);
        i += run;
    }
    return 0;
}

/* ----- RC6 mode 0: 444 us unit, 1 = mark-space, a double-width toggle ----- */

static int encode_rc6(const ir_frame_t *f, wbuf_t *w)
{
    /* Start (1), mode (000), toggle, 8 address and 8 command bits, MSB first;
     * the toggle bit is twice as wide. */
    uint8_t bits[21];
    size_t nb = 0;
    bits[nb++] = 1;
    bits[nb++] = 0; bits[nb++] = 0; bits[nb++] = 0;
    bits[nb++] = f->toggle ? 1u : 0u;
    for (int i = 7; i >= 0; i--) bits[nb++] = (f->address >> i) & 1u;
    for (int i = 7; i >= 0; i--) bits[nb++] = (f->command >> i) & 1u;

    uint8_t level[44];
    size_t nu = 0;
    for (size_t b = 0; b < nb; b++) {
        size_t width = b == 4 ? 2 : 1;
        for (size_t j = 0; j < width; j++) level[nu++] = bits[b];
        for (size_t j = 0; j < width; j++) level[nu++] = !bits[b];
    }
    /* The last space is the idle line, which the frame does not carry. */
    if (!level[nu - 1]) nu--;

    pulse(w, IR_RC6_LEAD_MARK);
    space(w, IR_RC6_LEAD_SPACE);
    for (size_t i = 0; i < nu;) {
        size_t run = 1;
        while (i + run < nu && level[i + run] == level[i]) run++;
        if (level[i]) pulse(w, (uint32_t)run * IR_RC6_UNIT);
        else          space(w, (uint32_t)run * IR_RC6_UNIT);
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
        v = (f->command & 0x7Fu) | ((uint32_t)(f->address & 0x1FFFu) << 7);
        break;
    default:
        return -EINVAL;
    }

    pulse(w, IR_SIRC_HDR_MARK);
    space(w, IR_SIRC_SPACE);
    for (int b = 0; b < bits; b++) {
        pulse(w, (v >> b) & 1u ? IR_SIRC_ONE_MARK : IR_SIRC_ZERO_MARK);
        /* No trailing space after the last bit: the frame ends on a mark, as
         * the decoder expects. */
        if (b != bits - 1) space(w, IR_SIRC_SPACE);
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
    case IR_PROTO_NEC42:
    case IR_PROTO_NEC42_EXT:
        rc = encode_nec_family(frame, &w);
        break;
    case IR_PROTO_SAMSUNG32:
        rc = encode_samsung(frame, &w);
        break;
    case IR_PROTO_PIONEER:
        rc = encode_pioneer(frame, &w);
        break;
    case IR_PROTO_RCA:
        rc = encode_rca(frame, &w);
        break;
    case IR_PROTO_KASEIKYO:
        rc = encode_kaseikyo(frame, &w);
        break;
    case IR_PROTO_RC6:
        rc = encode_rc6(frame, &w);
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
