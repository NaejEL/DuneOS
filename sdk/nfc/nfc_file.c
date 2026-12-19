/*
 * nfc_file — see <duneos/nfc_file.h>.
 *
 * Format reference: Flipper Zero firmware, documentation/file_formats/
 * NfcFileFormats.md (Version 4), hand-checked against the fixtures under
 * tests/host/fixtures/nfc/.
 */

#include "duneos/nfc_file.h"

#include <errno.h>
#include <string.h>
#include <strings.h>

#define FILETYPE_VALUE "Flipper NFC device"
#define UL_DATA_FORMAT 1
#define CL_DATA_FORMAT 2

/* ----- text helpers ----------------------------------------------------------- */

static int hex_val(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

/* Space separated two-digit tokens; "??" is an unknown byte when `unk` is
 * given. *n is the token count. */
static int parse_bytes(const char *s, uint8_t *out, uint8_t *unk, size_t max,
                       size_t *n)
{
    size_t k = 0;
    while (*s) {
        while (*s == ' ') s++;
        if (!*s) break;
        const char *e = s;
        while (*e && *e != ' ') e++;
        if (e - s != 2 || k >= max) return -EINVAL;
        if (s[0] == '?' && s[1] == '?') {
            if (!unk) return -EINVAL;
            out[k] = 0;
            unk[k] = 1;
        } else {
            int hi = hex_val(s[0]), lo = hex_val(s[1]);
            if (hi < 0 || lo < 0) return -EINVAL;
            out[k] = (uint8_t)(hi << 4 | lo);
            if (unk) unk[k] = 0;
        }
        k++;
        s = e;
    }
    *n = k;
    return 0;
}

static int parse_uint(const char *s, uint32_t *v)
{
    if (!*s) return -EINVAL;
    uint64_t acc = 0;
    for (; *s; s++) {
        if (*s < '0' || *s > '9') return -EINVAL;
        acc = acc * 10 + (uint64_t)(*s - '0');
        if (acc > 0xFFFFFFFFu) return -EINVAL;
    }
    *v = (uint32_t)acc;
    return 0;
}

static bool starts_with(const char *s, const char *prefix, const char **rest)
{
    size_t n = strlen(prefix);
    if (strncmp(s, prefix, n) != 0) return false;
    *rest = s + n;
    return true;
}

/* ----- parser ------------------------------------------------------------------ */

void nfc_file_parser_init(nfc_file_parser_t *p, nfc_dev_t *dev)
{
    memset(p, 0, sizeof(*p));
    p->dev = dev;
    memset(dev, 0, sizeof(*dev));
}

static int need_type(const nfc_file_parser_t *p)
{
    return p->have_type ? 0 : -EINVAL;
}

static int set_counter(nfc_dev_t *d, const char *rest, const char *val, bool tear)
{
    uint32_t idx, v;
    if (parse_uint(rest, &idx) < 0 || idx > 2) return -EINVAL;
    if (tear) {
        uint8_t b[1];
        size_t n;
        if (parse_bytes(val, b, NULL, 1, &n) < 0 || n != 1) return -EINVAL;
        d->u.ul.tearing[idx] = b[0];
        return 0;
    }
    if (parse_uint(val, &v) < 0) return -EINVAL;
    d->u.ul.counter[idx] = v;
    return 0;
}

static int line_ul(nfc_file_parser_t *p, const char *key, const char *val, bool *hit)
{
    nfc_dev_t *d = p->dev;
    const char *rest;
    uint32_t v;
    size_t n;
    *hit = true;
    if (strcmp(key, "Signature") == 0) {
        if (parse_bytes(val, d->u.ul.sig, NULL, sizeof(d->u.ul.sig), &n) < 0
            || n != sizeof(d->u.ul.sig)) return -EINVAL;
        d->has_sig = 1;
        return 0;
    }
    if (strcmp(key, "Mifare version") == 0) {
        if (parse_bytes(val, d->u.ul.version, NULL, sizeof(d->u.ul.version), &n) < 0
            || n != sizeof(d->u.ul.version)) return -EINVAL;
        d->has_version = 1;
        return 0;
    }
    if (starts_with(key, "Counter ", &rest)) return set_counter(d, rest, val, false);
    if (starts_with(key, "Tearing ", &rest)) return set_counter(d, rest, val, true);
    if (strcmp(key, "Pages total") == 0) {
        if (parse_uint(val, &v) < 0 || v == 0 || v > NFC_UL_PAGES_MAX) return -EINVAL;
        d->u.ul.pages_total = (uint16_t)v;
        if (d->u.ul.pages_read > v) d->u.ul.pages_read = (uint16_t)v;
        return 0;
    }
    if (strcmp(key, "Pages read") == 0) {
        if (parse_uint(val, &v) < 0 || v > d->u.ul.pages_total) return -EINVAL;
        d->u.ul.pages_read = (uint16_t)v;
        return 0;
    }
    if (strcmp(key, "Failed authentication attempts") == 0) {
        if (parse_uint(val, &v) < 0 || v > 255) return -EINVAL;
        d->u.ul.failed_auth = (uint8_t)v;
        return 0;
    }
    if (starts_with(key, "Page ", &rest)) {
        uint32_t idx;
        uint8_t b[4];
        if (parse_uint(rest, &idx) < 0 || idx >= d->u.ul.pages_total) return -EINVAL;
        if (parse_bytes(val, b, NULL, 4, &n) < 0 || n != 4) return -EINVAL;
        memcpy(d->u.ul.data + idx * 4, b, 4);
        return 0;
    }
    *hit = false;
    return 0;
}

static int line_classic(nfc_file_parser_t *p, const char *key, const char *val,
                        bool *hit)
{
    nfc_dev_t *d = p->dev;
    const char *rest;
    *hit = true;
    if (strcmp(key, "Mifare Classic type") == 0) {
        nfc_type_t t = nfc_classic_from_size_name(val);
        if (t == NFC_TYPE_NONE) return -EINVAL;
        d->type = t;
        return 0;
    }
    if (starts_with(key, "Block ", &rest)) {
        uint32_t idx;
        uint8_t b[NFC_BLOCK_SIZE], unk[NFC_BLOCK_SIZE];
        size_t n;
        if (parse_uint(rest, &idx) < 0 || idx >= (uint32_t)nfc_classic_blocks(d->type))
            return -EINVAL;
        if (parse_bytes(val, b, unk, NFC_BLOCK_SIZE, &n) < 0 || n != NFC_BLOCK_SIZE)
            return -EINVAL;
        uint16_t mask = 0;
        for (int i = 0; i < NFC_BLOCK_SIZE; i++)
            if (!unk[i]) mask |= (uint16_t)(1u << i);
        memcpy(d->u.cl.data + idx * NFC_BLOCK_SIZE, b, NFC_BLOCK_SIZE);
        d->u.cl.known[idx] = mask;
        return 0;
    }
    *hit = false;
    return 0;
}

static int process_line(nfc_file_parser_t *p, char *line)
{
    nfc_dev_t *d = p->dev;
    size_t len = strlen(line);
    while (len && (line[len - 1] == '\r' || line[len - 1] == ' ' || line[len - 1] == '\t'))
        line[--len] = '\0';
    while (*line == ' ' || *line == '\t') line++;
    if (!*line || *line == '#') return 0;

    char *colon = strchr(line, ':');
    if (!colon) return -EINVAL;
    *colon = '\0';
    char *key = line;
    char *val = colon + 1;
    size_t kl = strlen(key);
    while (kl && key[kl - 1] == ' ') key[--kl] = '\0';
    while (*val == ' ') val++;

    if (!p->have_filetype) {
        if (strcmp(key, "Filetype") != 0 || strcmp(val, FILETYPE_VALUE) != 0) return -EINVAL;
        p->have_filetype = 1;
        return 0;
    }

    uint32_t v;
    size_t n;
    if (strcmp(key, "Version") == 0) {
        if (parse_uint(val, &v) < 0) return -EINVAL;
        p->version = (int)v;
        return (v >= 2 && v <= NFC_FILE_VERSION) ? 0 : -ENOTSUP;
    }
    if (strcmp(key, "Device type") == 0) {
        nfc_type_t t = nfc_type_from_name(val);
        if (t == NFC_TYPE_NONE) return -ENOTSUP;
        nfc_dev_init(d, t);
        p->have_type = 1;
        return 0;
    }
    if (strcmp(key, "UID") == 0) {
        if (need_type(p) < 0) return -EINVAL;
        if (parse_bytes(val, d->uid, NULL, NFC_UID_MAX, &n) < 0 || n == 0) return -EINVAL;
        d->uid_len = (uint8_t)n;
        return 0;
    }
    if (strcmp(key, "ATQA") == 0) {
        uint8_t b[2];
        if (need_type(p) < 0 || parse_bytes(val, b, NULL, 2, &n) < 0 || n != 2) return -EINVAL;
        d->atqa = (uint16_t)(b[0] << 8 | b[1]);
        return 0;
    }
    if (strcmp(key, "SAK") == 0) {
        if (need_type(p) < 0 || parse_bytes(val, &d->sak, NULL, 1, &n) < 0 || n != 1)
            return -EINVAL;
        return 0;
    }
    if (strcmp(key, "ATS") == 0) {
        if (need_type(p) < 0 || parse_bytes(val, d->ats, NULL, NFC_ATS_MAX, &n) < 0 || n == 0)
            return -EINVAL;
        d->ats_len = (uint8_t)n;
        return 0;
    }

    bool hit = false;
    int rc = 0;
    if (nfc_type_is_ul(d->type) && p->have_type) rc = line_ul(p, key, val, &hit);
    else if (nfc_type_is_classic(d->type) && p->have_type) rc = line_classic(p, key, val, &hit);
    if (rc < 0) return rc;
    if (!hit && !p->have_type &&
        (strncmp(key, "Page", 4) == 0 || strncmp(key, "Block", 5) == 0))
        return -EINVAL;
    return 0;
}

static int flush_line(nfc_file_parser_t *p)
{
    p->line[p->len] = '\0';
    int rc = p->len ? process_line(p, p->line) : 0;
    p->len = 0;
    p->skip = 0;
    return rc;
}

int nfc_file_parser_feed(nfc_file_parser_t *p, const char *buf, size_t n)
{
    static const uint8_t BOM[3] = { 0xEF, 0xBB, 0xBF };
    for (size_t i = 0; i < n && !p->err; i++) {
        uint8_t c = (uint8_t)buf[i];
        if (p->bom < 3) {
            if (c == BOM[p->bom]) { p->bom++; continue; }
            p->bom = 3;
        }
        if (c == '\n') {
            p->err = flush_line(p);
            continue;
        }
        if (p->skip) continue;
        if (p->len >= NFC_FILE_LINE_MAX - 1) {
            if (p->line[0] == '#') { p->skip = 1; continue; }
            p->err = -EINVAL;
            break;
        }
        p->line[p->len++] = (char)c;
    }
    return p->err;
}

int nfc_file_parser_end(nfc_file_parser_t *p)
{
    if (p->err) return p->err;
    if (p->len) p->err = flush_line(p);
    if (p->err) return p->err;
    if (!p->have_filetype || p->version == 0 || !p->have_type) return -EINVAL;
    return 0;
}

int nfc_file_parse(const char *buf, size_t n, nfc_dev_t *dev)
{
    nfc_file_parser_t ps;
    nfc_file_parser_init(&ps, dev);
    int rc = nfc_file_parser_feed(&ps, buf, n);
    if (rc < 0) return rc;
    return nfc_file_parser_end(&ps);
}

bool nfc_file_is_name(const char *name)
{
    size_t n = name ? strlen(name) : 0;
    return n > 4 && strcasecmp(name + n - 4, ".nfc") == 0;
}

/* ----- serializer ------------------------------------------------------------- */

typedef struct {
    char   b[NFC_FILE_CHUNK_MAX];
    size_t n;
    int    over;
} lb_t;

static void lb_str(lb_t *l, const char *s)
{
    size_t k = strlen(s);
    if (l->n + k >= sizeof(l->b)) { l->over = 1; return; }
    memcpy(l->b + l->n, s, k);
    l->n += k;
}

static void lb_hex(lb_t *l, const uint8_t *p, size_t n)
{
    static const char H[] = "0123456789ABCDEF";
    for (size_t i = 0; i < n; i++) {
        if (l->n + 3 >= sizeof(l->b)) { l->over = 1; return; }
        if (i) l->b[l->n++] = ' ';
        l->b[l->n++] = H[p[i] >> 4];
        l->b[l->n++] = H[p[i] & 15];
    }
}

static void lb_dec(lb_t *l, uint32_t v)
{
    char t[11];
    int k = 0;
    do { t[k++] = (char)('0' + v % 10); v /= 10; } while (v);
    char o[11];
    for (int i = 0; i < k; i++) o[i] = t[k - 1 - i];
    o[k] = '\0';
    lb_str(l, o);
}

static int lb_emit(lb_t *l, nfc_write_fn wr, void *ctx)
{
    if (l->over) return -EMSGSIZE;
    if (l->n >= sizeof(l->b)) return -EMSGSIZE;
    l->b[l->n++] = '\n';
    int rc = wr(ctx, l->b, l->n);
    l->n = 0;
    return rc < 0 ? rc : 0;
}

static int emit_line(nfc_write_fn wr, void *ctx, const char *s)
{
    lb_t l = { .n = 0, .over = 0 };
    lb_str(&l, s);
    return lb_emit(&l, wr, ctx);
}

static int emit_kv_bytes(nfc_write_fn wr, void *ctx, const char *key, const uint8_t *p, size_t n)
{
    lb_t l = { .n = 0, .over = 0 };
    lb_str(&l, key);
    lb_str(&l, ": ");
    lb_hex(&l, p, n);
    return lb_emit(&l, wr, ctx);
}

static int emit_kv_dec(nfc_write_fn wr, void *ctx, const char *key, uint32_t v)
{
    lb_t l = { .n = 0, .over = 0 };
    lb_str(&l, key);
    lb_str(&l, ": ");
    lb_dec(&l, v);
    return lb_emit(&l, wr, ctx);
}

static int emit_indexed(nfc_write_fn wr, void *ctx, const char *key, uint32_t idx,
                        const uint8_t *p, size_t n)
{
    lb_t l = { .n = 0, .over = 0 };
    lb_str(&l, key);
    lb_str(&l, " ");
    lb_dec(&l, idx);
    lb_str(&l, ": ");
    lb_hex(&l, p, n);
    return lb_emit(&l, wr, ctx);
}

#define TRY(x) do { int _rc = (x); if (_rc < 0) return _rc; } while (0)

static int ser_ul(const nfc_dev_t *d, nfc_write_fn wr, void *ctx)
{
    TRY(emit_line(wr, ctx, "# Mifare Ultralight specific data"));
    TRY(emit_kv_dec(wr, ctx, "Data format version", UL_DATA_FORMAT));
    if (d->has_sig) TRY(emit_kv_bytes(wr, ctx, "Signature", d->u.ul.sig, sizeof(d->u.ul.sig)));
    if (d->has_version)
        TRY(emit_kv_bytes(wr, ctx, "Mifare version", d->u.ul.version, sizeof(d->u.ul.version)));
    for (uint32_t i = 0; i < 3; i++) {
        lb_t l = { .n = 0, .over = 0 };
        lb_str(&l, "Counter ");
        lb_dec(&l, i);
        lb_str(&l, ": ");
        lb_dec(&l, d->u.ul.counter[i]);
        TRY(lb_emit(&l, wr, ctx));
        TRY(emit_indexed(wr, ctx, "Tearing", i, &d->u.ul.tearing[i], 1));
    }
    TRY(emit_kv_dec(wr, ctx, "Pages total", d->u.ul.pages_total));
    TRY(emit_kv_dec(wr, ctx, "Pages read", d->u.ul.pages_read));
    for (uint32_t i = 0; i < d->u.ul.pages_read; i++)
        TRY(emit_indexed(wr, ctx, "Page", i, d->u.ul.data + i * 4, 4));
    return emit_kv_dec(wr, ctx, "Failed authentication attempts", d->u.ul.failed_auth);
}

static int ser_classic(const nfc_dev_t *d, nfc_write_fn wr, void *ctx)
{
    static const char H[] = "0123456789ABCDEF";
    TRY(emit_line(wr, ctx, "# Mifare Classic specific data"));
    lb_t l = { .n = 0, .over = 0 };
    lb_str(&l, "Mifare Classic type: ");
    lb_str(&l, nfc_classic_size_name(d->type));
    TRY(lb_emit(&l, wr, ctx));
    TRY(emit_kv_dec(wr, ctx, "Data format version", CL_DATA_FORMAT));
    TRY(emit_line(wr, ctx, "# Mifare Classic blocks, '?" "?' means unknown data"));
    for (int b = 0; b < nfc_classic_blocks(d->type); b++) {
        lb_t bl = { .n = 0, .over = 0 };
        lb_str(&bl, "Block ");
        lb_dec(&bl, (uint32_t)b);
        lb_str(&bl, ": ");
        for (int i = 0; i < NFC_BLOCK_SIZE; i++) {
            if (i) bl.b[bl.n++] = ' ';
            if (nfc_classic_byte_known(d, b, i)) {
                uint8_t v = d->u.cl.data[b * NFC_BLOCK_SIZE + i];
                bl.b[bl.n++] = H[v >> 4];
                bl.b[bl.n++] = H[v & 15];
            } else {
                bl.b[bl.n++] = '?';
                bl.b[bl.n++] = '?';
            }
        }
        TRY(lb_emit(&bl, wr, ctx));
    }
    return 0;
}

int nfc_file_serialize(const nfc_dev_t *d, nfc_write_fn wr, void *ctx)
{
    if (!d || !wr || d->type == NFC_TYPE_NONE) return -EINVAL;
    TRY(emit_line(wr, ctx, "Filetype: " FILETYPE_VALUE));
    TRY(emit_kv_dec(wr, ctx, "Version", NFC_FILE_VERSION));
    TRY(emit_line(wr, ctx, "# Nfc device type can be UID, Mifare Ultralight, Mifare Classic, Bank card"));
    lb_t l = { .n = 0, .over = 0 };
    lb_str(&l, "Device type: ");
    lb_str(&l, nfc_type_name(d->type));
    TRY(lb_emit(&l, wr, ctx));
    TRY(emit_line(wr, ctx, "# UID, ATQA and SAK are common for all formats"));
    TRY(emit_kv_bytes(wr, ctx, "UID", d->uid, d->uid_len));
    uint8_t atqa[2] = { (uint8_t)(d->atqa >> 8), (uint8_t)d->atqa };
    TRY(emit_kv_bytes(wr, ctx, "ATQA", atqa, 2));
    TRY(emit_kv_bytes(wr, ctx, "SAK", &d->sak, 1));
    if (d->ats_len) TRY(emit_kv_bytes(wr, ctx, "ATS", d->ats, d->ats_len));
    if (nfc_type_is_ul(d->type)) return ser_ul(d, wr, ctx);
    if (nfc_type_is_classic(d->type)) return ser_classic(d, wr, ctx);
    return 0;
}
