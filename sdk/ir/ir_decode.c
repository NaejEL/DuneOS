#include "duneos/ir_decode.h"
#include "duneos/lirc_ioctl.h"
#include "ir_timing.h"

#include <errno.h>
#include <string.h>

/* Room for the longest frame decoded here, Kaseikyo at 99 marks and spaces,
 * with margin. A longer capture is kept truncated: only SIRC repeats run that
 * long, and sirc() decodes their leading frame. */
#define MAX_RUNS 128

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

/* ----- pulse-distance protocols: header, N bits LSB-first, a stop mark --- */

/* The runs of a frame of `nbits` bits: header mark and space, a mark and a
 * space per bit, the stop mark. */
static size_t pdm_runs(unsigned nbits) { return 3u + 2u * nbits; }

static bool pdm_read(const runs_t *r, const ir_pdm_t *s, unsigned nbits,
                     uint64_t *value)
{
    if (r->n != pdm_runs(nbits)) return false;
    if (!near(r->us[0], s->hdr_mark) || !near(r->us[1], s->hdr_space)) return false;
    uint64_t v = 0;
    for (unsigned b = 0; b < nbits; b++) {
        uint32_t mark = r->us[2 + 2 * b], space = r->us[3 + 2 * b];
        if (!near(mark, s->bit_mark)) return false;
        if (near(space, s->one_space))        v |= (uint64_t)1 << b;
        else if (!near(space, s->zero_space)) return false;
    }
    if (!near(r->us[pdm_runs(nbits) - 1], s->bit_mark)) return false;
    *value = v;
    return true;
}

/* ----- NEC family: NEC, NECext, NEC42, NEC42ext -------------------------- */

/* Pioneer shares NEC's 32-bit frame at a 8.5 ms header instead of 9 ms and a
 * different carrier, which a demodulating receiver cannot see; Flipper tells
 * them apart by the header alone, within ±200 µs, and so does this. */
static bool pioneer_header(const runs_t *r)
{
    return r->n >= 2 && r->us[0] >= 8300 && r->us[0] <= 8700;
}

static int nec(const runs_t *r, ir_frame_t *out)
{
    if (r->n < 3 || !near(r->us[0], IR_PDM_NEC.hdr_mark)) return -ENOMSG;

    if (r->n == 3 && near(r->us[1], IR_NEC_RPT_SPACE) &&
        near(r->us[2], IR_PDM_NEC.bit_mark)) {
        clear(out, IR_PROTO_NEC);
        out->repeat = true;
        return 0;
    }

    uint64_t v;
    if (pdm_read(r, &IR_PDM_NEC, 32, &v)) {
        if (pioneer_header(r)) return -ENOMSG;
        uint8_t a = v & 0xFF, na = (v >> 8) & 0xFF, c = (v >> 16) & 0xFF,
                nc = (v >> 24) & 0xFF;
        if ((uint8_t)~a == na && (uint8_t)~c == nc) {
            clear(out, IR_PROTO_NEC);
            out->address = a;
            out->command = c;
        } else {
            clear(out, IR_PROTO_NEC_EXT);
            out->address = (uint32_t)(a | (na << 8));
            out->command = (uint32_t)(c | (nc << 8));
        }
        out->bits = 32;
        return 0;
    }
    if (pdm_read(r, &IR_PDM_NEC, 42, &v)) {
        uint32_t a   = (uint32_t)(v & 0x1FFF);
        uint32_t na  = (uint32_t)((v >> 13) & 0x1FFF);
        uint32_t c   = (uint32_t)((v >> 26) & 0xFF);
        uint32_t nc  = (uint32_t)((v >> 34) & 0xFF);
        if (a == (~na & 0x1FFF) && c == (~nc & 0xFF)) {
            clear(out, IR_PROTO_NEC42);
            out->address = a;
            out->command = c;
        } else {
            clear(out, IR_PROTO_NEC42_EXT);
            out->address = a | (na << 13);
            out->command = c | (nc << 8);
        }
        out->bits = 42;
        return 0;
    }
    return -ENOMSG;
}

/* ----- Samsung32: 4500/4500 header, address twice, command and its inverse - */

static int samsung(const runs_t *r, ir_frame_t *out)
{
    uint64_t v;
    if (!pdm_read(r, &IR_PDM_SAMSUNG, 32, &v)) return -ENOMSG;
    uint8_t a = v & 0xFF, a2 = (v >> 8) & 0xFF, c = (v >> 16) & 0xFF,
            nc = (v >> 24) & 0xFF;
    if (a != a2 || (uint8_t)~c != nc) return -ENOMSG;
    clear(out, IR_PROTO_SAMSUNG32);
    out->address = a;
    out->command = c;
    out->bits    = 32;
    return 0;
}

/* ----- Pioneer: NEC's layout at 8500/4225, one more (zero) bit ------------ */

static int pioneer(const runs_t *r, ir_frame_t *out)
{
    uint64_t v;
    unsigned nbits = 33;
    if (!pdm_read(r, &IR_PDM_PIONEER, 33, &v)) {
        nbits = 32;
        if (!pioneer_header(r) || !pdm_read(r, &IR_PDM_PIONEER, 32, &v))
            return -ENOMSG;
    }
    uint8_t a = v & 0xFF, na = (v >> 8) & 0xFF, c = (v >> 16) & 0xFF,
            nc = (v >> 24) & 0xFF;
    if ((uint8_t)~a != na || (uint8_t)~c != nc) return -ENOMSG;
    clear(out, IR_PROTO_PIONEER);
    out->address = a;
    out->command = c;
    out->bits    = (uint8_t)nbits;
    return 0;
}

/* ----- RCA: 4000/4000 header, 4-bit address, 8-bit command, both inverted -- */

static int rca(const runs_t *r, ir_frame_t *out)
{
    uint64_t v;
    if (!pdm_read(r, &IR_PDM_RCA, 24, &v)) return -ENOMSG;
    uint8_t a = v & 0xF, c = (v >> 4) & 0xFF, na = (v >> 12) & 0xF,
            nc = (v >> 16) & 0xFF;
    if (a != (uint8_t)(~na & 0xF) || c != (uint8_t)~nc) return -ENOMSG;
    clear(out, IR_PROTO_RCA);
    out->address = a;
    out->command = c;
    out->bits    = 24;
    return 0;
}

/* ----- Kaseikyo (Panasonic): 48 bits on a 432 us unit --------------------- */

static int kaseikyo(const runs_t *r, ir_frame_t *out)
{
    uint64_t v;
    if (!pdm_read(r, &IR_PDM_KASEIKYO, 48, &v)) return -ENOMSG;
    uint8_t d[6];
    for (int i = 0; i < 6; i++) d[i] = (uint8_t)(v >> (8 * i));

    uint32_t vendor = (uint32_t)d[0] | ((uint32_t)d[1] << 8);
    uint8_t vendor_parity = d[0] ^ d[1];
    vendor_parity = (uint8_t)((vendor_parity & 0xF) ^ (vendor_parity >> 4));
    uint8_t genre1 = d[2] >> 4, genre2 = d[3] & 0xF;
    uint32_t data = (uint32_t)(d[3] >> 4) | ((uint32_t)(d[4] & 0x3F) << 4);
    uint8_t id = d[4] >> 6;
    if ((d[2] & 0xF) != vendor_parity || d[5] != (uint8_t)(d[2] ^ d[3] ^ d[4]))
        return -ENOMSG;

    clear(out, IR_PROTO_KASEIKYO);
    out->address = ((uint32_t)id << 24) | (vendor << 8) |
                   ((uint32_t)genre1 << 4) | genre2;
    out->command = data;
    out->bits    = 48;
    return 0;
}

/* ----- RC5: 14 Manchester bits of 2 x 889 µs, MSB-first, 1 = space-mark --- */

enum { RC5_BITS = 14 };

static int rc5(const runs_t *r, ir_frame_t *out)
{
    /* The first half of S1 is a space the receiver cannot see: it is the idle
     * line. A frame ending in a 0 bit loses its last half to the idle too. */
    uint8_t half[2 * RC5_BITS];
    size_t  nh = 0;
    half[nh++] = 0;
    for (size_t i = 0; i < r->n; i++) {
        uint8_t level = (i % 2) == 0;
        int count = near(r->us[i], IR_RC5_HALF)     ? 1
                  : near(r->us[i], 2 * IR_RC5_HALF) ? 2 : 0;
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
    out->command = v & 0x3F;
    out->bits    = RC5_BITS;
    return 0;
}

/* ----- RC6 mode 0: leader, start, 3 mode bits, a double-width toggle bit, -
 * 8 address bits and 8 command bits on a 444 us unit, MSB-first, 1 = mark-space */

enum { RC6_DATA_UNITS = 44 };

static int rc6(const runs_t *r, ir_frame_t *out)
{
    if (r->n < 4 || !near(r->us[0], IR_RC6_LEAD_MARK) ||
        !near(r->us[1], IR_RC6_LEAD_SPACE))
        return -ENOMSG;

    /* The leader is 8 units: read the unit off it, so a remote running fast or
     * slow still lands every later run on a whole number of units. */
    uint32_t unit = (r->us[0] + r->us[1]) / 8;
    if (unit == 0) return -ENOMSG;

    uint8_t level[RC6_DATA_UNITS];
    size_t  nu = 0;
    for (size_t i = 2; i < r->n; i++) {
        uint32_t k = (r->us[i] + unit / 2) / unit;
        uint32_t diff = r->us[i] > k * unit ? r->us[i] - k * unit
                                            : k * unit - r->us[i];
        if (k == 0 || k > 4 || diff * 10 > unit * 3) return -ENOMSG;
        if (nu + k > sizeof(level)) return -ENOMSG;
        for (uint32_t j = 0; j < k; j++) level[nu++] = (i % 2) == 0;
    }
    if (nu == sizeof(level) - 1) level[nu++] = 0;
    if (nu != sizeof(level)) return -ENOMSG;

    uint8_t bit[2 + 3 + 16];
    size_t  nb = 0;
    for (size_t u = 0; u < nu;) {
        size_t w = (nb == 4) ? 2 : 1;   /* the toggle bit is twice as wide */
        for (size_t j = 1; j < w; j++)
            if (level[u + j] != level[u] || level[u + w + j] != level[u + w])
                return -ENOMSG;
        if (level[u] == level[u + w]) return -ENOMSG;
        bit[nb++] = level[u];
        u += 2 * w;
    }
    if (nb != sizeof(bit)) return -ENOMSG;

    if (bit[0] != 1 || bit[1] || bit[2] || bit[3]) return -ENOMSG;
    uint32_t addr = 0, cmd = 0;
    for (int i = 0; i < 8; i++) addr = (addr << 1) | bit[5 + i];
    for (int i = 0; i < 8; i++) cmd  = (cmd << 1) | bit[13 + i];
    clear(out, IR_PROTO_RC6);
    out->toggle  = bit[4];
    out->address = addr;
    out->command = cmd;
    out->bits    = 21;
    return 0;
}

/* ----- Sony SIRC: 2400/600 header, 1200 = 1 / 600 = 0 marks, LSB-first --- */

/* Above every in-frame SIRC run at +25 % (the 3000 µs header mark): a longer
 * space ends the leading frame. Back-to-back SIRC20 repeats sent at 0.9x
 * timing or faster leave a gap under FRAME_GAP_US, so collect() hands over
 * several frames and only the first is decoded. */
#define SIRC_END_GAP_US 3000u

static int sirc(const runs_t *r, ir_frame_t *out)
{
    if (r->n < 3 || !near(r->us[0], IR_SIRC_HDR_MARK) ||
        !near(r->us[1], IR_SIRC_SPACE))
        return -ENOMSG;

    uint32_t v = 0;
    size_t bits = 0;
    for (size_t i = 2; i < r->n; i += 2) {
        if (bits == 20) return -ENOMSG;
        uint32_t mark = r->us[i];
        if (near(mark, IR_SIRC_ONE_MARK))        v |= 1u << bits;
        else if (!near(mark, IR_SIRC_ZERO_MARK)) return -ENOMSG;
        bits++;
        if (i + 1 == r->n || r->us[i + 1] > SIRC_END_GAP_US) break;
        if (!near(r->us[i + 1], IR_SIRC_SPACE)) return -ENOMSG;
    }
    if (bits != 12 && bits != 15 && bits != 20) return -ENOMSG;

    clear(out, bits == 12 ? IR_PROTO_SIRC12 : bits == 15 ? IR_PROTO_SIRC15
                                                         : IR_PROTO_SIRC20);
    out->command = v & 0x7F;
    out->address = bits == 12 ? (v >> 7) & 0x1F
                 : bits == 15 ? (v >> 7) & 0xFF
                              : (v >> 7) & 0x1FFF;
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

/* Pioneer before NEC: its 32-bit form is told apart by header alone. */
static const decoder_t DECODERS[] = {
    pioneer, nec, samsung, kaseikyo, rca, rc6, rc5, sirc,
};

int ir_decode(const uint32_t *samples, size_t n, ir_frame_t *out)
{
    if (!samples || n == 0 || !out) return -EINVAL;
    runs_t r;
    if (collect(samples, n, &r) == 0) {
        for (size_t i = 0; i < sizeof(DECODERS) / sizeof(DECODERS[0]); i++)
            if (DECODERS[i](&r, out) == 0) return 0;
    }
    clear(out, IR_PROTO_UNKNOWN);
    return IR_DECODE_UNKNOWN;
}

int ir_decode_proto(ir_proto_t proto, const uint32_t *samples, size_t n,
                    ir_frame_t *out)
{
    if (!samples || n == 0 || !out || proto <= IR_PROTO_UNKNOWN ||
        proto >= IR_PROTO_COUNT)
        return -EINVAL;
    runs_t r;
    int rc = collect(samples, n, &r);
    if (rc < 0) return rc;

    decoder_t fn;
    switch (proto) {
    case IR_PROTO_NEC: case IR_PROTO_NEC_EXT:
    case IR_PROTO_NEC42: case IR_PROTO_NEC42_EXT: fn = nec; break;
    case IR_PROTO_SAMSUNG32: fn = samsung; break;
    case IR_PROTO_RC5: case IR_PROTO_RC5X:        fn = rc5; break;
    case IR_PROTO_RC6: fn = rc6; break;
    case IR_PROTO_SIRC12: case IR_PROTO_SIRC15:
    case IR_PROTO_SIRC20: fn = sirc; break;
    case IR_PROTO_KASEIKYO: fn = kaseikyo; break;
    case IR_PROTO_RCA: fn = rca; break;
    default: fn = pioneer; break;
    }
    ir_frame_t f;
    rc = fn(&r, &f);
    if (rc < 0) return rc;
    if (f.proto != proto) return -ENOMSG;
    *out = f;
    return 0;
}

/* ----- names and per-protocol constants ----------------------------------- */

typedef struct {
    const char *name;
    uint8_t     addr_bits, cmd_bits;
    uint8_t     repeats;
    uint32_t    carrier_hz;
} proto_info_t;

/* Indexed by ir_proto_t; Flipper's names and field widths, carriers and the
 * Q7 repeat count (SIRC wants three frames to be heard). */
static const proto_info_t INFO[IR_PROTO_COUNT] = {
    [IR_PROTO_UNKNOWN]     = { "unknown",   0,  0, 1, 38000 },
    [IR_PROTO_NEC]         = { "NEC",       8,  8, 1, 38000 },
    [IR_PROTO_NEC_EXT]     = { "NECext",   16, 16, 1, 38000 },
    [IR_PROTO_NEC42]       = { "NEC42",    13,  8, 1, 38000 },
    [IR_PROTO_NEC42_EXT]   = { "NEC42ext", 26, 16, 1, 38000 },
    [IR_PROTO_SAMSUNG32]   = { "Samsung32", 8,  8, 1, 38000 },
    [IR_PROTO_RC5]         = { "RC5",       5,  6, 1, 36000 },
    [IR_PROTO_RC5X]        = { "RC5X",      5,  6, 1, 36000 },
    [IR_PROTO_RC6]         = { "RC6",       8,  8, 1, 36000 },
    [IR_PROTO_SIRC12]      = { "SIRC",      5,  7, 3, 40000 },
    [IR_PROTO_SIRC15]      = { "SIRC15",    8,  7, 3, 40000 },
    [IR_PROTO_SIRC20]      = { "SIRC20",   13,  7, 3, 40000 },
    [IR_PROTO_KASEIKYO]    = { "Kaseikyo", 26, 10, 1, 38000 },
    [IR_PROTO_RCA]         = { "RCA",       4,  8, 1, 38000 },
    [IR_PROTO_PIONEER]     = { "Pioneer",   8,  8, 1, 40000 },
};

static const proto_info_t *info(ir_proto_t p)
{
    return (unsigned)p < IR_PROTO_COUNT ? &INFO[p] : &INFO[IR_PROTO_UNKNOWN];
}

unsigned ir_proto_address_bits(ir_proto_t p) { return info(p)->addr_bits; }
unsigned ir_proto_command_bits(ir_proto_t p) { return info(p)->cmd_bits; }
const char *ir_proto_name(ir_proto_t p)      { return info(p)->name; }
uint32_t ir_proto_carrier_hz(ir_proto_t p)   { return info(p)->carrier_hz; }
uint32_t ir_proto_duty_pct(ir_proto_t p)     { (void)p; return 33; }
unsigned ir_proto_repeats(ir_proto_t p)      { return info(p)->repeats; }

static char lower(char c) { return c >= 'A' && c <= 'Z' ? (char)(c + 32) : c; }

static bool name_is(const char *name, size_t len, const char *lit, bool any_case)
{
    if (strlen(lit) != len) return false;
    for (size_t i = 0; i < len; i++) {
        char a = name[i], b = lit[i];
        if (any_case ? lower(a) != lower(b) : a != b) return false;
    }
    return true;
}

ir_proto_t ir_proto_from_name(const char *name, size_t len)
{
    if (!name) return IR_PROTO_UNKNOWN;
    for (int p = IR_PROTO_NEC; p < IR_PROTO_COUNT; p++)
        if (name_is(name, len, INFO[p].name, false)) return (ir_proto_t)p;
    for (int p = IR_PROTO_NEC; p < IR_PROTO_COUNT; p++)
        if (name_is(name, len, INFO[p].name, true)) return (ir_proto_t)p;

    static const struct { const char *alias; ir_proto_t proto; } ALIASES[] = {
        { "NEC-ext", IR_PROTO_NEC_EXT },
        { "RC5-X",   IR_PROTO_RC5X },
        { "Sony",    IR_PROTO_SIRC12 },
    };
    for (size_t i = 0; i < sizeof(ALIASES) / sizeof(ALIASES[0]); i++)
        if (name_is(name, len, ALIASES[i].alias, true)) return ALIASES[i].proto;
    return IR_PROTO_UNKNOWN;
}
