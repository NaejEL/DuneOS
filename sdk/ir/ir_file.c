#include "duneos/ir_file.h"

#include <ctype.h>
#include <errno.h>
#include <string.h>

/* A trimmed slice of the source buffer: no copy, no NUL terminator. */
typedef struct {
    const char *p;
    size_t      n;
} slice_t;

static bool is_ws(char c) { return c == ' ' || c == '\t' || c == '\r'; }

static slice_t trim(const char *p, size_t n)
{
    while (n > 0 && is_ws(p[0]))     { p++; n--; }
    while (n > 0 && is_ws(p[n - 1])) { n--; }
    return (slice_t){ p, n };
}

static bool slice_eq(slice_t s, const char *lit)
{
    size_t m = strlen(lit);
    return s.n == m && memcmp(s.p, lit, m) == 0;
}

static bool slice_ieq(slice_t s, const char *lit)
{
    size_t m = strlen(lit);
    if (s.n != m) return false;
    for (size_t i = 0; i < m; i++)
        if (tolower((unsigned char)s.p[i]) != tolower((unsigned char)lit[i]))
            return false;
    return true;
}

/* Splits "key: value" on the first colon; false when there is none. */
static bool split_kv(slice_t line, slice_t *key, slice_t *val)
{
    for (size_t i = 0; i < line.n; i++) {
        if (line.p[i] == ':') {
            *key = trim(line.p, i);
            *val = trim(line.p + i + 1, line.n - i - 1);
            return true;
        }
    }
    return false;
}

/* Space-separated little-endian hex bytes: "04 00 00 00" -> 0x00000004. */
static uint32_t parse_le_hex(slice_t v)
{
    uint32_t out = 0;
    unsigned shift = 0;
    size_t i = 0;
    while (i < v.n && shift < 32) {
        while (i < v.n && is_ws(v.p[i])) i++;
        if (i >= v.n) break;
        unsigned byte = 0;
        bool any = false;
        while (i < v.n && isxdigit((unsigned char)v.p[i])) {
            char c = v.p[i++];
            unsigned d = c <= '9' ? (unsigned)(c - '0')
                       : (unsigned)(tolower((unsigned char)c) - 'a' + 10);
            byte = (byte << 4) | d;
            any = true;
        }
        if (!any) break;
        out |= (byte & 0xFFu) << shift;
        shift += 8;
    }
    return out;
}

/* Decimal unsigned, bounded by the slice (no overread past an unterminated
 * buffer, unlike strtoul). */
static uint32_t parse_uint(slice_t v)
{
    uint32_t out = 0;
    for (size_t i = 0; i < v.n && isdigit((unsigned char)v.p[i]); i++)
        out = out * 10u + (uint32_t)(v.p[i] - '0');
    return out;
}

/* A Flipper duty_cycle is a fraction, e.g. 0.330000; returns a percentage. */
static uint32_t parse_duty_pct(slice_t v)
{
    size_t i = 0;
    uint32_t ip = 0;
    while (i < v.n && isdigit((unsigned char)v.p[i]))
        ip = ip * 10u + (uint32_t)(v.p[i++] - '0');
    uint32_t frac = 0, scale = 1;
    if (i < v.n && v.p[i] == '.') {
        i++;
        for (int k = 0; i < v.n && isdigit((unsigned char)v.p[i]) && k < 4; k++)
            { frac = frac * 10u + (uint32_t)(v.p[i++] - '0'); scale *= 10u; }
    }
    return ip * 100u + (frac * 100u + scale / 2u) / scale;
}

/* Case-insensitive Flipper protocol name -> SDK encoder (Q7). */
static ir_proto_t map_proto(slice_t v)
{
    if (slice_ieq(v, "NEC"))                           return IR_PROTO_NEC;
    /* Only the 32-bit NEC-ext waveform the encoder actually produces. NEC42 is
     * a different 42-bit frame; mapping it here would transmit the wrong code
     * while the UI reported "sent". It (and other variants) fall through to
     * UNKNOWN, which marks the record unsendable. */
    if (slice_ieq(v, "NECext") || slice_ieq(v, "NEC-ext"))
        return IR_PROTO_NEC_EXT;
    if (slice_ieq(v, "RC5"))                           return IR_PROTO_RC5;
    if (slice_ieq(v, "RC5X") || slice_ieq(v, "RC5-X")) return IR_PROTO_RC5X;
    if (slice_ieq(v, "SIRC") || slice_ieq(v, "Sony"))  return IR_PROTO_SIRC12;
    if (slice_ieq(v, "SIRC15"))                        return IR_PROTO_SIRC15;
    if (slice_ieq(v, "SIRC20"))                        return IR_PROTO_SIRC20;
    return IR_PROTO_UNKNOWN;
}

/* Carrier a parsed protocol is sent at: RC5 is 36 kHz, the rest 38 kHz. */
static uint32_t proto_carrier(ir_proto_t p)
{
    return (p == IR_PROTO_RC5 || p == IR_PROTO_RC5X) ? 36000u : 38000u;
}

/* Staging state for the record being accumulated between two `#` delimiters. */
typedef struct {
    bool     started;
    bool     has_name, has_type;
    bool     has_proto, has_addr, has_cmd;
    bool     has_freq, has_duty, has_data;
    char     name[IR_FILE_NAME_MAX];
    char     protocol[IR_FILE_PROTO_MAX];
    ir_proto_t proto;
    uint32_t address, command;
    uint32_t frequency, duty_pct;
    slice_t  data;
    bool     is_raw;
} stage_t;

static void copy_sz(char *dst, size_t cap, slice_t v)
{
    size_t n = v.n < cap - 1 ? v.n : cap - 1;
    memcpy(dst, v.p, n);
    dst[n] = '\0';
}

/* Turns a finished stage into a record; -EINVAL if structurally broken. */
static int commit(const stage_t *st, ir_file_record_t *rec)
{
    if (!st->has_name) return -EINVAL;
    if (!st->has_type) return -EINVAL;

    memset(rec, 0, sizeof(*rec));
    memcpy(rec->name, st->name, sizeof(rec->name));

    if (st->is_raw) {
        if (!st->has_freq || !st->has_duty || !st->has_data) return -EINVAL;
        rec->type       = IR_FILE_RAW;
        rec->carrier_hz = st->frequency;
        rec->duty_pct   = st->duty_pct;
        rec->data       = st->data.p;
        rec->data_len   = st->data.n;
        rec->sendable   = st->data.n > 0;
        return 0;
    }

    if (!st->has_proto || !st->has_addr || !st->has_cmd) return -EINVAL;
    rec->type = IR_FILE_PARSED;
    memcpy(rec->protocol, st->protocol, sizeof(rec->protocol));
    rec->proto      = st->proto;
    rec->carrier_hz = proto_carrier(st->proto);
    rec->duty_pct   = 33;
    rec->sendable   = st->proto != IR_PROTO_UNKNOWN;
    if (rec->sendable) {
        rec->frame.proto   = st->proto;
        rec->frame.address = (uint16_t)st->address;
        rec->frame.command = (uint16_t)st->command;
    }
    return 0;
}

static void stage_field(stage_t *st, slice_t key, slice_t val)
{
    if (slice_eq(key, "name")) {
        copy_sz(st->name, sizeof(st->name), val);
        st->has_name = true;
    } else if (slice_eq(key, "type")) {
        st->is_raw = slice_eq(val, "raw");
        st->has_type = true;
    } else if (slice_eq(key, "protocol")) {
        copy_sz(st->protocol, sizeof(st->protocol), val);
        st->proto = map_proto(val);
        st->has_proto = true;
    } else if (slice_eq(key, "address")) {
        st->address = parse_le_hex(val);
        st->has_addr = true;
    } else if (slice_eq(key, "command")) {
        st->command = parse_le_hex(val);
        st->has_cmd = true;
    } else if (slice_eq(key, "frequency")) {
        st->frequency = parse_uint(val);
        st->has_freq = true;
    } else if (slice_eq(key, "duty_cycle")) {
        st->duty_pct = parse_duty_pct(val);
        st->has_duty = true;
    } else if (slice_eq(key, "data")) {
        st->data = val;
        st->has_data = true;
    }
    /* Any other key (Version, a field a later Flipper added) is ignored. */
}

int ir_file_parse(const char *text, size_t len,
                  ir_file_record_t *recs, size_t max)
{
    if (!text || !recs) return -EINVAL;

    /* Skip a UTF-8 BOM. */
    if (len >= 3 && (unsigned char)text[0] == 0xEF &&
        (unsigned char)text[1] == 0xBB && (unsigned char)text[2] == 0xBF) {
        text += 3;
        len -= 3;
    }

    bool    header_seen = false;
    size_t  count = 0;
    stage_t st = {0};

    size_t i = 0;
    while (i <= len) {
        size_t start = i;
        while (i < len && text[i] != '\n') i++;
        slice_t line = trim(text + start, i - start);
        i++; /* past the newline (or past len on the last, unterminated line) */

        if (line.n == 0) continue;

        if (line.n == 1 && line.p[0] == '#') {
            if (st.started) {
                if (count >= max) return -E2BIG;
                int rc = commit(&st, &recs[count]);
                if (rc < 0) return rc;
                count++;
            }
            memset(&st, 0, sizeof(st));
            continue;
        }

        slice_t key, val;
        if (!split_kv(line, &key, &val)) continue;

        if (!header_seen) {
            if (slice_eq(key, "Filetype") && slice_eq(val, "IR signals file")) {
                header_seen = true;
                continue;
            }
            return -EINVAL;
        }
        if (slice_eq(key, "Filetype") || slice_eq(key, "Version")) continue;

        st.started = true;
        stage_field(&st, key, val);
    }

    if (!header_seen) return -EINVAL;
    if (st.started) {
        if (count >= max) return -E2BIG;
        int rc = commit(&st, &recs[count]);
        if (rc < 0) return rc;
        count++;
    }
    return (int)count;
}

int ir_file_raw_decode(const ir_file_record_t *rec, uint32_t *out, size_t cap)
{
    if (!rec || !out || rec->type != IR_FILE_RAW || !rec->data) return -EINVAL;

    size_t n = 0;
    size_t i = 0;
    while (i < rec->data_len) {
        while (i < rec->data_len && is_ws(rec->data[i])) i++;
        if (i >= rec->data_len) break;
        if (!isdigit((unsigned char)rec->data[i])) return -EINVAL;
        uint32_t v = 0;
        while (i < rec->data_len && isdigit((unsigned char)rec->data[i]))
            v = v * 10u + (uint32_t)(rec->data[i++] - '0');
        if (n >= cap) return -E2BIG;
        out[n++] = v;
    }
    return (int)n;
}
