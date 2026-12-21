#include "duneos/ir_file.h"

#include <errno.h>
#include <string.h>

static bool is_ws(int c) { return c == ' ' || c == '\t' || c == '\r'; }
static bool is_digit(int c) { return c >= '0' && c <= '9'; }

static int hexval(int c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

/* ===== reader ========================================================== */

int ir_reader_init(ir_reader_t *r, ir_read_fn read, void *ctx,
                   char *buf, size_t cap, uint32_t *raw, size_t raw_cap)
{
    if (!r || !read || !buf || cap < 64) return -EINVAL;
    memset(r, 0, sizeof(*r));
    r->read    = read;
    r->ctx     = ctx;
    r->buf     = buf;
    r->cap     = cap;
    r->raw     = raw;
    r->raw_cap = raw ? raw_cap : 0;
    return 0;
}

ir_file_kind_t ir_reader_kind(const ir_reader_t *r) { return r->kind; }

static int rd_get(ir_reader_t *r)
{
    if (r->pos == r->len) {
        if (r->eof) return -1;
        int n = r->read(r->ctx, r->buf, r->cap);
        if (n <= 0) {
            if (n < 0) r->err = n;
            r->eof = true;
            return -1;
        }
        r->len = (size_t)n;
        r->pos = 0;
    }
    return (unsigned char)r->buf[r->pos++];
}

/* Little-endian bytes, "04 00 00 00" -> 0x00000004. */
static uint32_t le_hex(const char *v)
{
    uint32_t out = 0;
    unsigned shift = 0;
    while (*v && shift < 32) {
        while (is_ws(*v)) v++;
        unsigned byte = 0;
        bool any = false;
        while (hexval((unsigned char)*v) >= 0) {
            byte = (byte << 4) | (unsigned)hexval((unsigned char)*v++);
            any = true;
        }
        if (!any) break;
        out |= (byte & 0xFFu) << shift;
        shift += 8;
    }
    return out;
}

static uint32_t dec_u32(const char *v)
{
    uint64_t out = 0;
    while (is_digit((unsigned char)*v)) {
        out = out * 10u + (uint32_t)(*v++ - '0');
        if (out > 0xFFFFFFFFu) return 0xFFFFFFFFu;
    }
    return (uint32_t)out;
}

/* A Flipper duty_cycle is a fraction, 0.330000, kept in millionths. */
static uint32_t duty_micro_of(const char *v)
{
    uint32_t ip = 0;
    while (is_digit((unsigned char)*v)) ip = ip * 10u + (uint32_t)(*v++ - '0');
    uint32_t frac = 0, scale = 100000;
    if (*v == '.') {
        v++;
        while (is_digit((unsigned char)*v) && scale) {
            frac += (uint32_t)(*v++ - '0') * scale;
            scale /= 10;
        }
    }
    return ip * 1000000u + frac;
}

static void copy_sz(char *dst, size_t cap, const char *src)
{
    size_t n = strlen(src);
    if (n > cap - 1) n = cap - 1;
    memcpy(dst, src, n);
    dst[n] = '\0';
}

enum { LINE_EOF = 0, LINE_BLANK, LINE_SEP, LINE_COMMENT, LINE_FIELD, LINE_NEWREC };

/* The `data:` list, `c` its first byte: durations parsed on the fly into the
 * caller's array, so the line may be any length. Returns the byte that ended it. */
static int read_data(ir_reader_t *r, ir_stage_t *st, int c)
{
    size_t total = 0;
    uint64_t v = 0;
    bool in = false;
    for (;; c = rd_get(r)) {
        if (is_digit(c)) {
            v = v * 10u + (uint64_t)(c - '0');
            if (v > 0xFFFFFFFFu) v = 0xFFFFFFFFu;
            in = true;
            continue;
        }
        if (in) {
            if (total < r->raw_cap) r->raw[total] = (uint32_t)v;
            total++;
            v = 0;
            in = false;
        }
        if (c < 0 || c == '\n') break;
    }
    st->raw_total = total;
    st->raw_n     = total < r->raw_cap ? total : r->raw_cap;
    st->has_data  = true;
    return c;
}

static bool kind_of(const char *val, ir_file_kind_t *kind)
{
    if (strcmp(val, "IR signals file") == 0) { *kind = IR_FILE_KIND_SIGNALS; return true; }
    if (strcmp(val, "IR library file") == 0) { *kind = IR_FILE_KIND_LIBRARY; return true; }
    return false;
}

/* One line of the file, applied to the stage. Returns a LINE_* or -errno. */
static int read_line(ir_reader_t *r)
{
    ir_stage_t *st = &r->st;
    int c = rd_get(r);
    if (c < 0) return r->err ? r->err : LINE_EOF;

    if (!r->bom_done) {
        r->bom_done = true;
        if (c == 0xEF) {
            rd_get(r);
            rd_get(r);
            c = rd_get(r);
            if (c < 0) return r->err ? r->err : LINE_EOF;
        }
    }
    while (is_ws(c)) c = rd_get(r);
    if (c < 0) return r->err ? r->err : LINE_EOF;
    if (c == '\n') return LINE_BLANK;

    if (c == '#') {
        bool text = false;
        while ((c = rd_get(r)) >= 0 && c != '\n')
            if (!is_ws(c)) text = true;
        return text ? LINE_COMMENT : LINE_SEP;
    }

    char key[24];
    size_t kn = 0;
    while (c >= 0 && c != ':' && c != '\n') {
        if (kn < sizeof(key) - 1) key[kn++] = (char)c;
        c = rd_get(r);
    }
    while (kn > 0 && is_ws((unsigned char)key[kn - 1])) kn--;
    key[kn] = '\0';
    if (c != ':') return LINE_BLANK;

    c = rd_get(r);
    while (is_ws(c)) c = rd_get(r);

    if (r->header_done && strcmp(key, "data") == 0) {
        st->started = true;
        read_data(r, st, c);
        return LINE_FIELD;
    }

    char val[64];
    size_t vn = 0;
    while (c >= 0 && c != '\n') {
        if (vn < sizeof(val) - 1) val[vn++] = (char)c;
        c = rd_get(r);
    }
    while (vn > 0 && is_ws((unsigned char)val[vn - 1])) vn--;
    val[vn] = '\0';

    if (!r->header_done) {
        if (strcmp(key, "Filetype") == 0 && kind_of(val, &r->kind)) {
            r->header_done = true;
            return LINE_FIELD;
        }
        return -EINVAL;
    }
    if (strcmp(key, "Filetype") == 0 || strcmp(key, "Version") == 0) return LINE_FIELD;

    if (strcmp(key, "name") == 0) {
        if (st->has_name) {
            copy_sz(r->carry_name, sizeof(r->carry_name), val);
            r->carry = true;
            return LINE_NEWREC;
        }
        copy_sz(st->name, sizeof(st->name), val);
        st->has_name = true;
    } else if (strcmp(key, "type") == 0) {
        if (strcmp(val, "raw") == 0) st->is_raw = true;
        else if (strcmp(val, "parsed") != 0) return -EINVAL;
        st->has_type = true;
    } else if (strcmp(key, "protocol") == 0) {
        copy_sz(st->protocol, sizeof(st->protocol), val);
        st->has_proto = true;
    } else if (strcmp(key, "address") == 0) {
        st->address = le_hex(val);
        st->has_addr = true;
    } else if (strcmp(key, "command") == 0) {
        st->command = le_hex(val);
        st->has_cmd = true;
    } else if (strcmp(key, "frequency") == 0) {
        st->frequency = dec_u32(val);
        st->has_freq = true;
    } else if (strcmp(key, "duty_cycle") == 0) {
        st->duty_micro = duty_micro_of(val);
        st->has_duty = true;
    }
    st->started = true;
    return LINE_FIELD;
}

static int commit(const ir_reader_t *r, ir_file_record_t *rec)
{
    const ir_stage_t *st = &r->st;
    if (!st->has_name || !st->has_type) return -EINVAL;

    memset(rec, 0, sizeof(*rec));
    memcpy(rec->name, st->name, sizeof(rec->name));

    if (st->is_raw) {
        if (!st->has_freq || !st->has_duty || !st->has_data) return -EINVAL;
        rec->type       = IR_FILE_RAW;
        rec->carrier_hz = st->frequency;
        rec->duty_micro = st->duty_micro;
        rec->duty_pct   = (st->duty_micro + 5000u) / 10000u;
        rec->raw        = r->raw;
        rec->raw_n      = st->raw_n;
        rec->raw_total  = st->raw_total;
        rec->sendable   = st->raw_n > 0 && st->raw_n == st->raw_total &&
                          st->frequency >= IR_FILE_CARRIER_MIN &&
                          st->frequency <= IR_FILE_CARRIER_MAX;
        return 0;
    }

    if (!st->has_proto || !st->has_addr || !st->has_cmd) return -EINVAL;
    rec->type = IR_FILE_PARSED;
    memcpy(rec->protocol, st->protocol, sizeof(rec->protocol));
    rec->proto = ir_proto_from_name(st->protocol, strlen(st->protocol));
    rec->frame.proto   = rec->proto;
    rec->frame.address = st->address;
    rec->frame.command = st->command;
    rec->sendable      = rec->proto != IR_PROTO_UNKNOWN;
    rec->carrier_hz    = ir_proto_carrier_hz(rec->proto);
    rec->duty_pct      = ir_proto_duty_pct(rec->proto);
    rec->duty_micro    = rec->duty_pct * 10000u;
    return 0;
}

static int finish(ir_reader_t *r, ir_file_record_t *rec)
{
    int rc = commit(r, rec);
    memset(&r->st, 0, sizeof(r->st));
    if (r->carry) {
        copy_sz(r->st.name, sizeof(r->st.name), r->carry_name);
        r->st.has_name = true;
        r->st.started  = true;
        r->carry = false;
    }
    if (rc < 0) { r->err = rc; return rc; }
    return 1;
}

int ir_reader_next(ir_reader_t *r, ir_file_record_t *rec)
{
    if (!r || !rec) return -EINVAL;
    if (r->err) return r->err;

    for (;;) {
        int k = read_line(r);
        if (k < 0) { r->err = k; return k; }
        switch (k) {
        case LINE_EOF:
            if (!r->header_done) { r->err = -EINVAL; return -EINVAL; }
            if (r->st.started) return finish(r, rec);
            return 0;
        case LINE_SEP:
            if (r->st.started) return finish(r, rec);
            break;
        case LINE_NEWREC:
            return finish(r, rec);
        default:
            break;
        }
    }
}

/* ===== records ========================================================= */

size_t ir_file_sanitize_name(char *dst, size_t cap, const char *src)
{
    if (!dst || cap == 0) return 0;
    size_t n = 0, limit = cap - 1 < IR_FILE_NAME_MAX - 1 ? cap - 1 : IR_FILE_NAME_MAX - 1;
    for (; src && *src && n < limit; src++) {
        char c = *src;
        if (c == ' ') c = '_';
        bool ok = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
                  (c >= '0' && c <= '9') || c == '_' || c == '-';
        if (ok) dst[n++] = c;
    }
    dst[n] = '\0';
    return n;
}

void ir_file_record_parsed(ir_file_record_t *rec, const char *name,
                           const ir_frame_t *frame)
{
    memset(rec, 0, sizeof(*rec));
    copy_sz(rec->name, sizeof(rec->name), name);
    rec->type = IR_FILE_PARSED;
    copy_sz(rec->protocol, sizeof(rec->protocol), ir_proto_name(frame->proto));
    rec->proto         = frame->proto;
    rec->frame         = *frame;
    rec->sendable      = frame->proto != IR_PROTO_UNKNOWN;
    rec->carrier_hz    = ir_proto_carrier_hz(frame->proto);
    rec->duty_pct      = ir_proto_duty_pct(frame->proto);
    rec->duty_micro    = rec->duty_pct * 10000u;
}

void ir_file_record_raw(ir_file_record_t *rec, const char *name,
                        const uint32_t *durations, size_t n,
                        uint32_t frequency_hz, uint32_t duty_micro)
{
    memset(rec, 0, sizeof(*rec));
    copy_sz(rec->name, sizeof(rec->name), name);
    rec->type       = IR_FILE_RAW;
    rec->raw        = durations;
    rec->raw_n      = n;
    rec->raw_total  = n;
    rec->carrier_hz = frequency_hz;
    rec->duty_micro = duty_micro;
    rec->duty_pct   = (duty_micro + 5000u) / 10000u;
    rec->sendable   = n > 0 && frequency_hz >= IR_FILE_CARRIER_MIN &&
                      frequency_hz <= IR_FILE_CARRIER_MAX;
}

/* ===== serializer ====================================================== */

typedef struct {
    ir_write_fn w;
    void       *ctx;
    char        buf[128];
    size_t      n;
    int         err;
} out_t;

static void out_flush(out_t *o)
{
    if (o->n && !o->err) o->err = o->w(o->ctx, o->buf, o->n);
    o->n = 0;
}

static void out_put(out_t *o, const char *s, size_t n)
{
    while (n > 0) {
        if (o->n == sizeof(o->buf)) out_flush(o);
        size_t room = sizeof(o->buf) - o->n;
        size_t k = n < room ? n : room;
        memcpy(o->buf + o->n, s, k);
        o->n += k;
        s += k;
        n -= k;
    }
}

static void out_str(out_t *o, const char *s) { out_put(o, s, strlen(s)); }

static void out_u32(out_t *o, uint32_t v)
{
    char t[11];
    size_t n = 0;
    do { t[n++] = (char)('0' + v % 10); v /= 10; } while (v);
    char rev[11];
    for (size_t i = 0; i < n; i++) rev[i] = t[n - 1 - i];
    out_put(o, rev, n);
}

static void out_bytes_le(out_t *o, uint32_t v)
{
    static const char HEX[] = "0123456789ABCDEF";
    for (int i = 0; i < 4; i++) {
        uint8_t b = (uint8_t)(v >> (8 * i));
        char t[3] = { HEX[b >> 4], HEX[b & 15], i == 3 ? '\n' : ' ' };
        out_put(o, t, 3);
    }
}

int ir_file_write_header(ir_file_kind_t kind, ir_write_fn w, void *ctx)
{
    if (!w) return -EINVAL;
    out_t o = { .w = w, .ctx = ctx };
    out_str(&o, kind == IR_FILE_KIND_LIBRARY ? "Filetype: IR library file\n"
                                             : "Filetype: IR signals file\n");
    out_str(&o, "Version: 1\n");
    out_flush(&o);
    return o.err;
}

int ir_file_write_record(const ir_file_record_t *rec, ir_write_fn w, void *ctx)
{
    if (!rec || !w) return -EINVAL;
    if (rec->type == IR_FILE_RAW && rec->raw_n != rec->raw_total) return -EMSGSIZE;

    out_t o = { .w = w, .ctx = ctx };
    out_str(&o, "#\nname: ");
    out_str(&o, rec->name);
    if (rec->type == IR_FILE_RAW) {
        out_str(&o, "\ntype: raw\nfrequency: ");
        out_u32(&o, rec->carrier_hz);
        out_str(&o, "\nduty_cycle: ");
        out_u32(&o, rec->duty_micro / 1000000u);
        out_str(&o, ".");
        uint32_t frac = rec->duty_micro % 1000000u;
        for (uint32_t d = 100000; d; d /= 10) {
            char c = (char)('0' + frac / d % 10);
            out_put(&o, &c, 1);
        }
        out_str(&o, "\ndata:");
        for (size_t i = 0; i < rec->raw_n; i++) {
            out_str(&o, " ");
            out_u32(&o, rec->raw[i]);
        }
        out_str(&o, "\n");
    } else {
        out_str(&o, "\ntype: parsed\nprotocol: ");
        out_str(&o, rec->protocol[0] ? rec->protocol : ir_proto_name(rec->proto));
        out_str(&o, "\naddress: ");
        out_bytes_le(&o, rec->frame.address);
        out_str(&o, "command: ");
        out_bytes_le(&o, rec->frame.command);
    }
    out_flush(&o);
    return o.err;
}

/* ===== editing ========================================================= */

#define LP_MAX   96     /* a key line longer than this is passed through whole */
#define TRIV_MAX 256

typedef enum { OP_APPEND, OP_RENAME, OP_DELETE } op_t;

typedef struct {
    const ir_fs_t *fs;
    int            hin, hout;
    char          *ibuf;
    size_t         icap, ilen, ipos;
    char           obuf[256];
    size_t         on;
    int            err;
    char           last;       /* last byte written */
    bool           wrote;
} ed_t;

static int ed_get(ed_t *e)
{
    if (e->ipos == e->ilen) {
        if (e->hin < 0) return -1;
        int n = e->fs->read(e->fs->ctx, e->hin, e->ibuf, e->icap);
        if (n < 0) { if (!e->err) e->err = n; return -1; }
        if (n == 0) return -1;
        e->ilen = (size_t)n;
        e->ipos = 0;
    }
    return (unsigned char)e->ibuf[e->ipos++];
}

static void ed_flush(ed_t *e)
{
    if (e->on && !e->err) e->err = e->fs->write(e->fs->ctx, e->hout, e->obuf, e->on);
    e->on = 0;
}

static void ed_put(ed_t *e, const char *s, size_t n)
{
    for (size_t i = 0; i < n; i++) {
        if (e->on == sizeof(e->obuf)) ed_flush(e);
        e->obuf[e->on++] = s[i];
    }
    if (n) { e->last = s[n - 1]; e->wrote = true; }
}

static int ed_sink(void *ctx, const void *buf, size_t n)
{
    ed_t *e = ctx;
    ed_put(e, buf, n);
    return e->err;
}

/* One buffered line, its terminator included. */
typedef struct {
    char   b[LP_MAX];
    size_t n;
    bool   whole;     /* ended in '\n' or at EOF within LP_MAX */
} line_t;

typedef enum { K_BLANK, K_COMMENT, K_NAME, K_KEY } lkind_t;

static lkind_t classify(const line_t *l, char *name, size_t cap, bool *crlf)
{
    size_t i = 0;
    while (i < l->n && (l->b[i] == ' ' || l->b[i] == '\t' || l->b[i] == '\r')) i++;
    *crlf = l->n >= 2 && l->b[l->n - 1] == '\n' && l->b[l->n - 2] == '\r';
    if (!l->whole) return K_KEY;
    if (i >= l->n || l->b[i] == '\n') return K_BLANK;
    if (l->b[i] == '#') return K_COMMENT;
    if (l->n - i >= 5 && memcmp(l->b + i, "name:", 5) == 0 && l->whole) {
        size_t s = i + 5;
        while (s < l->n && (l->b[s] == ' ' || l->b[s] == '\t')) s++;
        size_t e = l->n;
        while (e > s && (l->b[e - 1] == '\n' || l->b[e - 1] == '\r' ||
                         l->b[e - 1] == ' ' || l->b[e - 1] == '\t')) e--;
        size_t len = e - s;
        if (len > cap - 1) len = cap - 1;
        memcpy(name, l->b + s, len);
        name[len] = '\0';
        return K_NAME;
    }
    return K_KEY;
}

static int stream_edit(ed_t *e, op_t op, const char *target, const char *new_name)
{
    char tname[IR_FILE_NAME_MAX];
    copy_sz(tname, sizeof(tname), target ? target : "");

    char triv[TRIV_MAX];
    size_t tn = 0;
    bool dropping = false, done = false;
    bool eof = false;

    while (!eof && !e->err) {
        line_t l = { .n = 0, .whole = false };
        int c;
        for (;;) {
            if (l.n == LP_MAX) break;
            c = ed_get(e);
            if (c < 0) { eof = true; l.whole = true; break; }
            l.b[l.n++] = (char)c;
            if (c == '\n') { l.whole = true; break; }
        }
        if (l.n == 0 && eof) break;

        char nm[IR_FILE_NAME_MAX];
        bool crlf;
        lkind_t k = classify(&l, nm, sizeof(nm), &crlf);

        if (k == K_BLANK || k == K_COMMENT) {
            if (tn + l.n > sizeof(triv)) {
                ed_put(e, triv, tn);
                tn = 0;
            }
            memcpy(triv + tn, l.b, l.n);
            tn += l.n;
            dropping = false;
            continue;
        }

        if (k == K_NAME && !done && op != OP_APPEND && strcmp(nm, tname) == 0) {
            done = true;
            if (op == OP_DELETE) {
                tn = 0;
                dropping = true;
                continue;
            }
            ed_put(e, triv, tn);
            tn = 0;
            ed_put(e, "name: ", 6);
            ed_put(e, new_name, strlen(new_name));
            ed_put(e, crlf ? "\r\n" : "\n", crlf ? 2 : 1);
            continue;
        }

        if (k == K_NAME) dropping = false;
        if (dropping) {
            while (!l.whole) {              /* the rest of a long line */
                c = ed_get(e);
                if (c < 0 || c == '\n') break;
            }
            continue;
        }
        ed_put(e, triv, tn);
        tn = 0;
        ed_put(e, l.b, l.n);
        while (!l.whole) {                  /* stream the rest of a long line */
            c = ed_get(e);
            if (c < 0) break;
            char ch = (char)c;
            ed_put(e, &ch, 1);
            if (c == '\n') break;
        }
    }
    if (!e->err) ed_put(e, triv, tn);
    if (!e->err && op != OP_APPEND && !done) return -ENOENT;
    return e->err;
}

static int tmp_path(const char *path, char *out)
{
    size_t n = strlen(path);
    if (n + 5 > IR_PATH_MAX) return -ENAMETOOLONG;
    memcpy(out, path, n);
    memcpy(out + n, ".tmp", 5);
    return 0;
}

static bool exists(const ir_fs_t *fs, const char *path)
{
    int h = fs->open_read(fs->ctx, path);
    if (h < 0) return false;
    fs->close(fs->ctx, h);
    return true;
}

int ir_edit_recover(const ir_editor_t *ed, const char *path)
{
    if (!ed || !ed->fs || !path) return -EINVAL;
    char tmp[IR_PATH_MAX];
    int rc = tmp_path(path, tmp);
    if (rc < 0) return rc;
    if (!exists(ed->fs, tmp)) return 0;
    if (exists(ed->fs, path)) {
        ed->fs->unlink(ed->fs->ctx, tmp);
        return 0;
    }
    rc = ed->fs->rename(ed->fs->ctx, tmp, path);
    return rc < 0 ? rc : 1;
}

static int apply(const ir_editor_t *ed, const char *path, op_t op,
                 const char *target, const char *new_name,
                 const ir_file_record_t *rec)
{
    if (!ed || !ed->fs || !ed->buf || ed->cap < IR_EDIT_BUF_MIN || !path) return -EINVAL;
    const ir_fs_t *fs = ed->fs;
    char tmp[IR_PATH_MAX];
    int rc = tmp_path(path, tmp);
    if (rc < 0) return rc;

    rc = ir_edit_recover(ed, path);
    if (rc < 0) return rc;

    ed_t e = { .fs = fs, .hin = -1, .hout = -1, .ibuf = ed->buf, .icap = ed->cap };
    bool had = false;
    int hin = fs->open_read(fs->ctx, path);
    if (hin >= 0) { had = true; e.hin = hin; }
    else if (!(op == OP_APPEND && hin == -ENOENT)) return hin;

    int hout = fs->open_write(fs->ctx, tmp);
    if (hout < 0) {
        if (had) fs->close(fs->ctx, hin);
        return hout;
    }
    e.hout = hout;

    rc = stream_edit(&e, op, target, new_name);
    if (rc == 0 && op == OP_APPEND) {
        if (!had) rc = ir_file_write_header(IR_FILE_KIND_SIGNALS, ed_sink, &e);
        else if (e.wrote && e.last != '\n') ed_put(&e, "\n", 1);
        if (rc == 0) rc = ir_file_write_record(rec, ed_sink, &e);
    }
    if (rc == 0) { ed_flush(&e); rc = e.err; }
    if (rc == 0) rc = fs->sync(fs->ctx, hout);

    if (had) fs->close(fs->ctx, hin);
    int crc = fs->close(fs->ctx, hout);
    if (rc == 0) rc = crc;
    if (rc < 0) {
        fs->unlink(fs->ctx, tmp);
        return rc;
    }

    if (had) {
        rc = fs->unlink(fs->ctx, path);
        if (rc < 0) { fs->unlink(fs->ctx, tmp); return rc; }
    }
    return fs->rename(fs->ctx, tmp, path);
}

int ir_edit_append(const ir_editor_t *ed, const char *path,
                   const ir_file_record_t *rec)
{
    if (!rec) return -EINVAL;
    return apply(ed, path, OP_APPEND, NULL, NULL, rec);
}

int ir_edit_rename_button(const ir_editor_t *ed, const char *path,
                          const char *name, const char *new_name)
{
    if (!name || !new_name) return -EINVAL;
    return apply(ed, path, OP_RENAME, name, new_name, NULL);
}

int ir_edit_delete_button(const ir_editor_t *ed, const char *path,
                          const char *name)
{
    if (!name) return -EINVAL;
    return apply(ed, path, OP_DELETE, name, NULL, NULL);
}

int ir_edit_rename_remote(const ir_editor_t *ed, const char *from, const char *to)
{
    if (!ed || !ed->fs || !from || !to) return -EINVAL;
    ir_edit_recover(ed, from);
    if (exists(ed->fs, to)) return -EEXIST;
    return ed->fs->rename(ed->fs->ctx, from, to);
}

int ir_edit_delete_remote(const ir_editor_t *ed, const char *path)
{
    if (!ed || !ed->fs || !path) return -EINVAL;
    char tmp[IR_PATH_MAX];
    int rc = tmp_path(path, tmp);
    if (rc < 0) return rc;
    ed->fs->unlink(ed->fs->ctx, tmp);
    return ed->fs->unlink(ed->fs->ctx, path);
}
