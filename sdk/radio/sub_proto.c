/*
 * sub_proto — see <duneos/sub_proto.h>.
 */

#include "duneos/sub_proto.h"

#include <errno.h>
#include <stdio.h>
#include <string.h>

#include "duneos/sub_rolling.h"

#define TE_MIN_US       100
#define TE_MAX_US       2000
#define BIT_MIN         8u
#define LEAD_GAP_MIN_US 3000
#define TRAILER_GAP_TE  12
#define TE_FIT_LOW_PCT  65
#define TE_FIT_HIGH_PCT 150
#define KEELOQ_BITS     66u
/* A bit's long:short ratio spans 2 or 3, and a 20 % edge jitter moves it from
 * 1.33 to 4.5. */
#define RATIO_MIN_PCT   125
#define RATIO_MAX_PCT   500
#define PERIOD_TOL_PCT  40

typedef struct {
    const char *name;
    uint8_t     mult;       /* long / short */
    uint16_t    te;         /* nominal, microseconds */
    uint8_t     gap_te;     /* trailer gap in TE */
    uint8_t     bits[3];    /* the lengths it has, 0 terminated */
} proto_t;

/* PT2262/PT2240: 24 bits, sync one TE high and 31 low. The rest are nominal. */
static const proto_t PROTOS[] = {
    { "Princeton", 3, 390, 31, { 24, 0, 0 } },
    { "CAME",      2, 320, 36, { 12, 24, 0 } },
    { "Nice FLO",  2, 700, 36, { 12, 24, 0 } },
    { "Linear",    3, 500, 36, { 10, 0, 0 } },
    { "GateTX",    2, 350, 36, { 24, 0, 0 } },
    { "Holtek",    2, 430, 36, { 12, 0, 0 } },
};
#define PROTO_COUNT (sizeof(PROTOS) / sizeof(PROTOS[0]))

static int lower(int c)
{
    return (c >= 'A' && c <= 'Z') ? c + ('a' - 'A') : c;
}

static bool same_name(const char *a, const char *b)
{
    while (*a && *b) {
        if (lower((unsigned char)*a) != lower((unsigned char)*b)) return false;
        a++;
        b++;
    }
    return *a == *b;
}

static const proto_t *find_proto(const char *name)
{
    if (!name) return NULL;
    for (size_t i = 0; i < PROTO_COUNT; i++)
        if (same_name(name, PROTOS[i].name)) return &PROTOS[i];
    return NULL;
}

static bool has_bits(const proto_t *p, uint32_t bit)
{
    for (size_t i = 0; i < sizeof(p->bits) && p->bits[i]; i++)
        if (p->bits[i] == bit) return true;
    return false;
}

bool sub_proto_is_rolling(const char *name)
{
    return name && same_name(name, SUB_PROTO_KEELOQ);
}

size_t sub_proto_count(void)
{
    return PROTO_COUNT;
}

const char *sub_proto_name(size_t i)
{
    return i < PROTO_COUNT ? PROTOS[i].name : NULL;
}

int sub_proto_bits(const char *name, uint8_t *bits, size_t max)
{
    if (sub_proto_is_rolling(name)) return -EPERM;
    const proto_t *p = find_proto(name);
    if (!p) return -ENOTSUP;
    size_t k = 0;
    for (size_t i = 0; i < sizeof(p->bits) && p->bits[i] && k < max; i++) bits[k++] = p->bits[i];
    return (int)k;
}

uint32_t sub_proto_nominal_te(const char *name, uint32_t bit)
{
    const proto_t *p = find_proto(name);
    return (p && has_bits(p, bit)) ? p->te : 0;
}

/* ----- decode ------------------------------------------------------------- */

typedef struct {
    size_t   next;     /* first sample after the trailer's gap */
    unsigned bits;
    uint64_t key;
    unsigned mult;
    uint32_t te;
} frame_t;

static int32_t mag(int32_t v)
{
    return v < 0 ? -v : v;
}

static bool within(int32_t v, int32_t ref, int pct)
{
    return (int64_t)v * 100 >= (int64_t)ref * (100 - pct) &&
           (int64_t)v * 100 <= (int64_t)ref * (100 + pct);
}

/* A frame of pulse-width pairs starting at samples[i], closed by a one-TE pulse
 * and a long gap. The pairs share one period (their sum) and each splits it
 * 1:m or m:1. */
static bool frame_at(const int32_t *s, size_t n, size_t i, frame_t *f)
{
    if (s[i] <= 0) return false;
    if (i > 0 && (s[i - 1] >= 0 || mag(s[i - 1]) < LEAD_GAP_MIN_US)) return false;

    size_t j = i;
    unsigned nb = 0;
    uint64_t key = 0, sum_short = 0, sum_long = 0, sum_all = 0;

    while (j + 1 < n && s[j] > 0 && s[j + 1] < 0 && nb < SUB_PROTO_MAX_BITS + 1u) {
        int32_t p = s[j], q = -s[j + 1];
        int32_t lo = p < q ? p : q, hi = p < q ? q : p;
        if (lo < TE_MIN_US || hi > 4 * TE_MAX_US) break;
        if ((int64_t)hi * 100 < (int64_t)lo * RATIO_MIN_PCT ||
            (int64_t)hi * 100 > (int64_t)lo * RATIO_MAX_PCT)
            break;
        if (nb > 0 && !within(p + q, (int32_t)(sum_all / nb), PERIOD_TOL_PCT)) break;
        key = (key << 1) | (p > q ? 1u : 0u);
        sum_short += (uint64_t)lo;
        sum_long += (uint64_t)hi;
        sum_all += (uint64_t)(p + q);
        nb++;
        j += 2;
    }
    if (nb < BIT_MIN || nb > SUB_PROTO_MAX_BITS) return false;

    uint32_t short_mean = (uint32_t)(sum_short / nb);
    if (j + 1 >= n || s[j] <= 0 || s[j + 1] >= 0) return false;
    if (!within(s[j], (int32_t)short_mean, 50)) return false;
    if (mag(s[j + 1]) < TRAILER_GAP_TE * (int32_t)short_mean) return false;

    unsigned mult = (sum_long * 10 > sum_short * 25) ? 3u : 2u;
    f->bits = nb;
    f->key = key;
    f->mult = mult;
    f->te = (uint32_t)(sum_all / ((uint64_t)nb * (1u + mult)));
    f->next = j + 2;
    return true;
}

static const proto_t *match_proto(const frame_t *f)
{
    const proto_t *best = NULL;
    int64_t best_err = 0;
    for (size_t k = 0; k < PROTO_COUNT; k++) {
        const proto_t *p = &PROTOS[k];
        if (p->mult != f->mult || !has_bits(p, f->bits)) continue;
        if ((int64_t)f->te * 100 < (int64_t)p->te * TE_FIT_LOW_PCT ||
            (int64_t)f->te * 100 > (int64_t)p->te * TE_FIT_HIGH_PCT)
            continue;
        int64_t err = (int64_t)f->te - (int64_t)p->te;
        if (err < 0) err = -err;
        err = err * 1000 / p->te;
        if (!best || err < best_err) { best = p; best_err = err; }
    }
    return best;
}

int sub_proto_decode(const int32_t *samples, size_t n, sub_decoded_t *out)
{
    if (!samples || !out) return 0;
    if (sub_is_rolling_code(samples, n)) {
        memset(out, 0, sizeof(*out));
        snprintf(out->name, sizeof(out->name), "%s", SUB_PROTO_KEELOQ);
        out->bit = KEELOQ_BITS;
        out->rolling = true;
        return 1;
    }
    for (size_t i = 0; i + 1 < n; i++) {
        frame_t a, b;
        if (!frame_at(samples, n, i, &a)) continue;
        if (a.next >= n || !frame_at(samples, n, a.next, &b)) continue;
        if (b.bits != a.bits || b.key != a.key) continue;
        const proto_t *p = match_proto(&a);
        if (!p) continue;
        memset(out, 0, sizeof(*out));
        snprintf(out->name, sizeof(out->name), "%s", p->name);
        out->bit = a.bits;
        out->key = a.key;
        out->te = a.te;
        return 1;
    }
    return 0;
}

/* ----- encode ------------------------------------------------------------- */

int sub_proto_encode(const char *name, uint32_t bit, uint64_t key, uint32_t te,
                     unsigned repeats, int32_t *out, size_t cap, size_t *n)
{
    if (!out || !n || repeats == 0) return -EINVAL;
    if (sub_proto_is_rolling(name)) return -EPERM;
    const proto_t *p = find_proto(name);
    if (!p) return -ENOTSUP;
    if (!has_bits(p, bit)) return -EINVAL;
    if (bit < 64 && (key >> bit) != 0) return -EINVAL;
    if (te == 0) te = p->te;
    if (te < TE_MIN_US || te > TE_MAX_US) return -EINVAL;

    size_t need = (size_t)repeats * (2u * bit + 2u);
    if (need > cap) return -ENOSPC;

    size_t k = 0;
    int32_t shortw = (int32_t)te, longw = (int32_t)(te * p->mult);
    for (unsigned r = 0; r < repeats; r++) {
        for (uint32_t b = bit; b > 0; b--) {
            bool one = (key >> (b - 1)) & 1u;
            out[k++] = one ? longw : shortw;
            out[k++] = -(one ? shortw : longw);
        }
        out[k++] = shortw;
        out[k++] = -(int32_t)(te * p->gap_te);
    }
    *n = k;
    return 0;
}

/* ----- Key file glue ------------------------------------------------------- */

void sub_proto_fill_meta(const sub_decoded_t *d, sub_meta_t *m)
{
    m->is_raw = false;
    m->replayable = false;
    snprintf(m->protocol, sizeof(m->protocol), "%s", d->name);
    m->bit = d->bit;
    m->te = d->te;
    m->key_len = SUB_KEY_BYTES;
    for (unsigned i = 0; i < SUB_KEY_BYTES; i++)
        m->key_bytes[i] = (uint8_t)(d->key >> (8u * (SUB_KEY_BYTES - 1u - i)));
    size_t len = 0;
    for (unsigned i = 0; i < SUB_KEY_BYTES; i++)
        len += (size_t)snprintf(m->key + len, sizeof(m->key) - len, i ? " %02X" : "%02X",
                                m->key_bytes[i]);
}

int sub_proto_meta_key(const sub_meta_t *m, uint64_t *key)
{
    if (!m || !key || m->key_len == 0 || m->key_len > SUB_KEY_BYTES) return -EINVAL;
    uint64_t v = 0;
    for (unsigned i = 0; i < m->key_len; i++) v = (v << 8) | m->key_bytes[i];
    *key = v;
    return 0;
}
