#include "duneos/ir_decode.h"
#include "duneos/lirc_ioctl.h"

#include <errno.h>
#include <string.h>

/* Room for the longest frame decoded here, NEC at 67 marks and spaces, with
 * margin. A longer capture is kept truncated: only SIRC repeats run that long,
 * and sirc() decodes their leading frame. */
#define MAX_RUNS 96

/* Above NEC's 4500 µs header space at +25 % (5625), below the 6600 µs gap
 * between two back-to-back SIRC20 frames, which the receive timeout cannot
 * split (lirc_ioctl.h): a longer space ends the frame. */
#define FRAME_GAP_US 6000u

/* Marks at even indices, spaces at odd ones, starting with a mark. */
typedef struct {
    uint32_t us[MAX_RUNS];
    size_t   n;
} runs_t;

/* ±25 %: the usual window of IR decoders, with room for the receiver
 * stretching marks at the expense of spaces. */
static bool near(uint32_t us, uint32_t nominal)
{
    return (uint64_t)us * 4 >= (uint64_t)nominal * 3 &&
           (uint64_t)us * 4 <= (uint64_t)nominal * 5;
}

static int collect(const uint32_t *samples, size_t n, runs_t *r)
{
    if (!samples || n == 0) return -EINVAL;
    r->n = 0;
    uint32_t last_type = LIRC_MODE2_SPACE;
    for (size_t i = 0; i < n; i++) {
        uint32_t type = LIRC_MODE2(samples[i]);
        if (type != LIRC_MODE2_PULSE && type != LIRC_MODE2_SPACE) break;
        if (r->n == 0 && type == LIRC_MODE2_SPACE) continue;
        uint32_t us = LIRC_VALUE(samples[i]);
        if (type == LIRC_MODE2_SPACE && us > FRAME_GAP_US) break;
        if (r->n > 0 && type == last_type) {
            r->us[r->n - 1] += us;
            continue;
        }
        if (r->n == MAX_RUNS) break;
        r->us[r->n++] = us;
        last_type = type;
    }
    if (r->n > 0 && (r->n % 2) == 0) r->n--;
    return r->n > 0 ? 0 : -ENOMSG;
}

static void clear(ir_frame_t *out, ir_proto_t proto)
{
    memset(out, 0, sizeof(*out));
    out->proto = proto;
}

/* ----- NEC: 9000/4500 header, 32 bits LSB-first, 562 stop mark ---------- */

enum { NEC_HDR_MARK = 9000, NEC_HDR_SPACE = 4500, NEC_RPT_SPACE = 2250,
       NEC_BIT_MARK = 562, NEC_ZERO_SPACE = 562, NEC_ONE_SPACE = 1687 };

static int nec(const runs_t *r, ir_frame_t *out)
{
    if (r->n < 3 || !near(r->us[0], NEC_HDR_MARK)) return -ENOMSG;

    if (r->n == 3 && near(r->us[1], NEC_RPT_SPACE) && near(r->us[2], NEC_BIT_MARK)) {
        clear(out, IR_PROTO_NEC);
        out->repeat = true;
        return 0;
    }
    if (r->n != 2 + 64 + 1 || !near(r->us[1], NEC_HDR_SPACE)) return -ENOMSG;

    uint32_t v = 0;
    for (int b = 0; b < 32; b++) {
        uint32_t mark = r->us[2 + 2 * b], space = r->us[3 + 2 * b];
        if (!near(mark, NEC_BIT_MARK)) return -ENOMSG;
        if (near(space, NEC_ONE_SPACE))       v |= 1u << b;
        else if (!near(space, NEC_ZERO_SPACE)) return -ENOMSG;
    }
    if (!near(r->us[66], NEC_BIT_MARK)) return -ENOMSG;

    uint8_t a = v & 0xFF, na = (v >> 8) & 0xFF, c = (v >> 16) & 0xFF, nc = v >> 24;
    if ((uint8_t)~c != nc) return -EBADMSG;
    if ((uint8_t)~a == na) {
        clear(out, IR_PROTO_NEC);
        out->address = a;
    } else {
        clear(out, IR_PROTO_NEC_EXT);
        out->address = (uint16_t)(a | (na << 8));
    }
    out->command = c;
    out->bits    = 32;
    return 0;
}

/* ----- RC5: 14 Manchester bits of 2 x 889 µs, MSB-first, 1 = space-mark --- */

enum { RC5_HALF = 889, RC5_BITS = 14 };

static int rc5(const runs_t *r, ir_frame_t *out)
{
    /* The first half of S1 is a space the receiver cannot see: it is the idle
     * line. A frame ending in a 0 bit loses its last half to the idle too. */
    uint8_t half[2 * RC5_BITS];
    size_t  nh = 0;
    half[nh++] = 0;
    for (size_t i = 0; i < r->n; i++) {
        uint8_t level = (i % 2) == 0;
        int count = near(r->us[i], RC5_HALF) ? 1 : near(r->us[i], 2 * RC5_HALF) ? 2 : 0;
        if (count == 0 || nh + (size_t)count > sizeof(half)) return -ENOMSG;
        for (int k = 0; k < count; k++) half[nh++] = level;
    }
    if (nh == sizeof(half) - 1) half[nh++] = 0;
    if (nh != sizeof(half)) return -ENOMSG;

    uint16_t v = 0;
    for (int b = 0; b < RC5_BITS; b++) {
        uint8_t first = half[2 * b], second = half[2 * b + 1];
        if (first == second) return -ENOMSG;
        v = (uint16_t)((v << 1) | second);
    }
    if (!(v & (1u << 13))) return -ENOMSG;

    bool s2 = v & (1u << 12);
    clear(out, s2 ? IR_PROTO_RC5 : IR_PROTO_RC5X);
    out->toggle  = (v >> 11) & 1;
    out->address = (v >> 6) & 0x1F;
    out->command = (uint16_t)((v & 0x3F) | (s2 ? 0 : 0x40));
    out->bits    = RC5_BITS;
    return 0;
}

/* ----- Sony SIRC: 2400/600 header, 1200 = 1 / 600 = 0 marks, LSB-first --- */

enum { SIRC_HDR_MARK = 2400, SIRC_SPACE = 600, SIRC_ONE_MARK = 1200,
       SIRC_ZERO_MARK = 600 };

/* Above every in-frame SIRC run at +25 % (the 3000 µs header mark): a longer
 * space ends the leading frame. Back-to-back SIRC20 repeats sent at 0.9x
 * timing or faster leave a gap under FRAME_GAP_US, so collect() hands over
 * several frames and only the first is decoded. */
#define SIRC_END_GAP_US 3000u

static int sirc(const runs_t *r, ir_frame_t *out)
{
    if (r->n < 3 || !near(r->us[0], SIRC_HDR_MARK) || !near(r->us[1], SIRC_SPACE))
        return -ENOMSG;

    uint32_t v = 0;
    size_t bits = 0;
    for (size_t i = 2; i < r->n; i += 2) {
        if (bits == 20) return -ENOMSG;
        uint32_t mark = r->us[i];
        if (near(mark, SIRC_ONE_MARK))        v |= 1u << bits;
        else if (!near(mark, SIRC_ZERO_MARK)) return -ENOMSG;
        bits++;
        if (i + 1 == r->n || r->us[i + 1] > SIRC_END_GAP_US) break;
        if (!near(r->us[i + 1], SIRC_SPACE)) return -ENOMSG;
    }
    if (bits != 12 && bits != 15 && bits != 20) return -ENOMSG;

    clear(out, bits == 12 ? IR_PROTO_SIRC12 : bits == 15 ? IR_PROTO_SIRC15
                                                         : IR_PROTO_SIRC20);
    out->command = v & 0x7F;
    if (bits == 15) {
        out->address = (v >> 7) & 0xFF;
    } else {
        out->address = (v >> 7) & 0x1F;
        if (bits == 20) out->extended = (v >> 12) & 0xFF;
    }
    out->bits = (uint8_t)bits;
    return 0;
}

/* ----- entry points ------------------------------------------------------- */

typedef int (*decoder_t)(const runs_t *, ir_frame_t *);

static int run_one(decoder_t fn, const uint32_t *samples, size_t n, ir_frame_t *out)
{
    if (!out) return -EINVAL;
    runs_t r;
    int rc = collect(samples, n, &r);
    if (rc < 0) return rc;
    return fn(&r, out);
}

int ir_decode_nec(const uint32_t *samples, size_t n, ir_frame_t *out)
{
    return run_one(nec, samples, n, out);
}

int ir_decode_rc5(const uint32_t *samples, size_t n, ir_frame_t *out)
{
    return run_one(rc5, samples, n, out);
}

int ir_decode_sirc(const uint32_t *samples, size_t n, ir_frame_t *out)
{
    return run_one(sirc, samples, n, out);
}

int ir_decode(const uint32_t *samples, size_t n, ir_frame_t *out)
{
    if (!samples || n == 0 || !out) return -EINVAL;
    static const decoder_t decoders[] = { nec, rc5, sirc };
    runs_t r;
    if (collect(samples, n, &r) == 0) {
        for (size_t i = 0; i < sizeof(decoders) / sizeof(decoders[0]); i++)
            if (decoders[i](&r, out) == 0) return 0;
    }
    clear(out, IR_PROTO_UNKNOWN);
    return IR_DECODE_UNKNOWN;
}

const char *ir_proto_name(ir_proto_t proto)
{
    switch (proto) {
    case IR_PROTO_NEC:     return "NEC";
    case IR_PROTO_NEC_EXT: return "NEC-ext";
    case IR_PROTO_RC5:     return "RC5";
    case IR_PROTO_RC5X:    return "RC5X";
    case IR_PROTO_SIRC12:  return "SIRC12";
    case IR_PROTO_SIRC15:  return "SIRC15";
    case IR_PROTO_SIRC20:  return "SIRC20";
    default:               return "unknown";
    }
}
