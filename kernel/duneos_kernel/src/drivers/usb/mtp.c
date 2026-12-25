#include "duneos/mtp.h"

#include <errno.h>
#include <stdio.h>
#include <string.h>

#include "duneos/mtp_identity.h"

#define PARENT_ROOT_ALL  MTP_HANDLE_ROOT_ALL
#define OBJINFO_FIXED    52u
#define HANDLES_MAX      ((MTP_DATASET_MAX - 4u) / 4u)
#define MTP_VENDOR_EXT_ID    6u
#define MTP_VENDOR_EXT_DESC  "microsoft.com: 1.0;"

static const uint16_t s_ops[] = {
    MTP_OP_GET_DEVICE_INFO,    MTP_OP_OPEN_SESSION,       MTP_OP_CLOSE_SESSION,
    MTP_OP_GET_STORAGE_IDS,    MTP_OP_GET_STORAGE_INFO,   MTP_OP_GET_NUM_OBJECTS,
    MTP_OP_GET_OBJECT_HANDLES, MTP_OP_GET_OBJECT_INFO,    MTP_OP_GET_OBJECT,
    MTP_OP_DELETE_OBJECT,      MTP_OP_SEND_OBJECT_INFO,   MTP_OP_SEND_OBJECT,
    MTP_OP_GET_PARTIAL_OBJECT,
};

/* ----- UTF-8 <-> UTF-16 strings ------------------------------------------ */

static int utf8_decode(const uint8_t *s, uint32_t *cp)
{
    if (s[0] < 0x80) { *cp = s[0]; return 1; }
    if ((s[0] & 0xE0) == 0xC0) {
        if ((s[1] & 0xC0) != 0x80) return 0;
        *cp = ((uint32_t)(s[0] & 0x1F) << 6) | (s[1] & 0x3F);
        return *cp >= 0x80 ? 2 : 0;
    }
    if ((s[0] & 0xF0) == 0xE0) {
        if ((s[1] & 0xC0) != 0x80 || (s[2] & 0xC0) != 0x80) return 0;
        *cp = ((uint32_t)(s[0] & 0x0F) << 12) | ((uint32_t)(s[1] & 0x3F) << 6) |
              (s[2] & 0x3F);
        return (*cp >= 0x800 && (*cp < 0xD800 || *cp > 0xDFFF)) ? 3 : 0;
    }
    if ((s[0] & 0xF8) == 0xF0) {
        if ((s[1] & 0xC0) != 0x80 || (s[2] & 0xC0) != 0x80 || (s[3] & 0xC0) != 0x80)
            return 0;
        *cp = ((uint32_t)(s[0] & 0x07) << 18) | ((uint32_t)(s[1] & 0x3F) << 12) |
              ((uint32_t)(s[2] & 0x3F) << 6) | (s[3] & 0x3F);
        return (*cp >= 0x10000 && *cp <= 0x10FFFF) ? 4 : 0;
    }
    return 0;
}

static size_t utf8_encode(uint32_t cp, char *out)
{
    if (cp < 0x80)    { out[0] = (char)cp; return 1; }
    if (cp < 0x800)   { out[0] = (char)(0xC0 | (cp >> 6));
                        out[1] = (char)(0x80 | (cp & 0x3F)); return 2; }
    if (cp < 0x10000) { out[0] = (char)(0xE0 | (cp >> 12));
                        out[1] = (char)(0x80 | ((cp >> 6) & 0x3F));
                        out[2] = (char)(0x80 | (cp & 0x3F)); return 3; }
    out[0] = (char)(0xF0 | (cp >> 18));
    out[1] = (char)(0x80 | ((cp >> 12) & 0x3F));
    out[2] = (char)(0x80 | ((cp >> 6) & 0x3F));
    out[3] = (char)(0x80 | (cp & 0x3F));
    return 4;
}

int mtp_str_put(uint8_t *dst, size_t cap, const char *utf8)
{
    if (cap < 1) return -1;
    if (utf8[0] == '\0') { dst[0] = 0; return 1; }

    size_t units = 0;
    for (const uint8_t *p = (const uint8_t *)utf8; *p;) {
        uint32_t cp;
        int n = utf8_decode(p, &cp);
        if (n == 0) return -1;
        units += cp >= 0x10000 ? 2 : 1;
        p += n;
    }
    if (units + 1 > 255 || 1 + 2 * (units + 1) > cap) return -1;

    size_t o = 0;
    dst[o++] = (uint8_t)(units + 1);
    for (const uint8_t *p = (const uint8_t *)utf8; *p;) {
        uint32_t cp;
        int n = utf8_decode(p, &cp);
        p += n;
        if (cp >= 0x10000) {
            uint32_t v = cp - 0x10000;
            uint16_t hi = (uint16_t)(0xD800 + (v >> 10));
            uint16_t lo = (uint16_t)(0xDC00 + (v & 0x3FF));
            dst[o++] = (uint8_t)hi; dst[o++] = (uint8_t)(hi >> 8);
            dst[o++] = (uint8_t)lo; dst[o++] = (uint8_t)(lo >> 8);
        } else {
            dst[o++] = (uint8_t)cp; dst[o++] = (uint8_t)(cp >> 8);
        }
    }
    dst[o++] = 0;
    dst[o++] = 0;
    return (int)o;
}

int mtp_str_get(const uint8_t *src, size_t len, char *utf8, size_t cap)
{
    if (len < 1 || cap < 1) return -1;
    size_t n = src[0];
    if (n == 0) { utf8[0] = '\0'; return 1; }
    if (1 + 2 * n > len) return -1;

    size_t o = 0;
    for (size_t i = 0; i < n; i++) {
        uint32_t u = (uint32_t)src[1 + 2 * i] | ((uint32_t)src[2 + 2 * i] << 8);
        if (u == 0) break;
        if (u >= 0xDC00 && u <= 0xDFFF) return -1;
        if (u >= 0xD800 && u <= 0xDBFF) {
            if (i + 1 >= n) return -1;
            uint32_t lo = (uint32_t)src[3 + 2 * i] | ((uint32_t)src[4 + 2 * i] << 8);
            if (lo < 0xDC00 || lo > 0xDFFF) return -1;
            u = 0x10000 + ((u - 0xD800) << 10) + (lo - 0xDC00);
            i++;
        }
        size_t need = u < 0x80 ? 1 : u < 0x800 ? 2 : u < 0x10000 ? 3 : 4;
        if (o + need >= cap) return -1;
        o += utf8_encode(u, utf8 + o);
    }
    utf8[o] = '\0';
    return (int)(1 + 2 * n);
}

/* ----- dataset writer ---------------------------------------------------- */

static void put_raw(mtp_t *m, const void *p, size_t n)
{
    if (m->buf_len + n > MTP_DATASET_MAX) { m->buf_overflow = true; return; }
    memcpy(m->buf + m->buf_len, p, n);
    m->buf_len += n;
}

static void put16(mtp_t *m, uint16_t v)
{
    uint8_t b[2] = { (uint8_t)v, (uint8_t)(v >> 8) };
    put_raw(m, b, 2);
}

static void put32(mtp_t *m, uint32_t v)
{
    uint8_t b[4] = { (uint8_t)v, (uint8_t)(v >> 8), (uint8_t)(v >> 16), (uint8_t)(v >> 24) };
    put_raw(m, b, 4);
}

static void put64(mtp_t *m, uint64_t v)
{
    put32(m, (uint32_t)v);
    put32(m, (uint32_t)(v >> 32));
}

static void put_str(mtp_t *m, const char *utf8)
{
    uint8_t tmp[1 + 2 * 256];
    int n = mtp_str_put(tmp, sizeof tmp, utf8);
    if (n < 0) n = mtp_str_put(tmp, sizeof tmp, "");
    put_raw(m, tmp, (size_t)n);
}

static uint32_t get32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) |
           ((uint32_t)p[3] << 24);
}

static uint16_t get16(const uint8_t *p)
{
    return (uint16_t)(p[0] | (p[1] << 8));
}

static void fmt_date(uint32_t t, char out[32])
{
    if (t == 0) { out[0] = '\0'; return; }
    uint32_t days = t / 86400u, rem = t % 86400u;
    uint32_t z = days + 719468u;
    uint32_t era = z / 146097u;
    uint32_t doe = z - era * 146097u;
    uint32_t yoe = (doe - doe / 1460u + doe / 36524u - doe / 146096u) / 365u;
    uint32_t doy = doe - (365u * yoe + yoe / 4u - yoe / 100u);
    uint32_t mp = (5u * doy + 2u) / 153u;
    uint32_t d = doy - (153u * mp + 2u) / 5u + 1u;
    uint32_t mo = mp < 10u ? mp + 3u : mp - 9u;
    uint32_t y = yoe + era * 400u + (mo <= 2u ? 1u : 0u);
    snprintf(out, 32, "%04u%02u%02uT%02u%02u%02u", (unsigned)y, (unsigned)mo,
             (unsigned)d, (unsigned)(rem / 3600u), (unsigned)(rem % 3600u / 60u),
             (unsigned)(rem % 60u));
}

/* ----- object index ------------------------------------------------------- */

static bool name_ok(const char *name)
{
    size_t n = strlen(name);
    if (n == 0 || n > MTP_NAME_MAX) return false;
    if (strcmp(name, ".") == 0 || strcmp(name, "..") == 0) return false;
    for (size_t i = 0; i < n; i++) {
        unsigned char c = (unsigned char)name[i];
        if (c == '/' || c == '\\' || c < 0x20) return false;
    }
    uint32_t cp;
    for (const uint8_t *p = (const uint8_t *)name; *p;) {
        int k = utf8_decode(p, &cp);
        if (k == 0) return false;
        p += k;
    }
    return true;
}

static void notice(mtp_t *m, int what)
{
    if (m->notice) m->notice(m->notice_ctx, what);
}

static void note_full(mtp_t *m)
{
    if (m->full_noted) return;
    m->full_noted = true;
    notice(m, MTP_NOTICE_IDX_FULL);
}

static void retire(mtp_t *m, uint32_t h)
{
    if (h == m->pend_handle) m->pend_handle = 0;
    mtp_idx_retire(&m->idx, h);
}

static void forget_session(mtp_t *m)
{
    mtp_idx_end(&m->idx);
    m->pend_handle = 0;
    m->wfill = 0;
}

static int begin_session_index(mtp_t *m)
{
    m->pend_handle = 0;
    m->full_noted = false;
    int rc = mtp_idx_begin(&m->idx);
    if (rc == 0 && mtp_idx_degraded(&m->idx)) notice(m, MTP_NOTICE_IDX_FALLBACK);
    return rc;
}

static bool is_dir_rec(const mtp_rec_t *r)
{
    return (r->flags & MTP_IDX_F_DIR) != 0;
}

static uint16_t errno_to_rc(int err)
{
    switch (err < 0 ? -err : err) {
    case ENOSPC: case EFBIG:                return MTP_RC_STORE_FULL;
    case EACCES: case EROFS: case EPERM:    return MTP_RC_ACCESS_DENIED;
    case ENOENT:                            return MTP_RC_INVALID_OBJECT_HANDLE;
    case ENODEV: case ENXIO: case EBUSY:    return MTP_RC_STORE_NOT_AVAILABLE;
    default:                                return MTP_RC_GENERAL_ERROR;
    }
}

static bool real_handle(uint32_t h)
{
    return h != 0 && h != PARENT_ROOT_ALL;
}

static int obj_path(mtp_t *m, uint32_t h, char *path, size_t cap, mtp_rec_t *rec)
{
    if (!real_handle(h)) return -ENOENT;
    return mtp_idx_path(&m->idx, h, m->root, path, cap, rec);
}

/* ----- directory refresh -------------------------------------------------- */

typedef struct {
    mtp_t   *m;
    uint32_t parent;
} list_ctx_t;

static int refresh_cb(void *arg, const char *name, bool is_dir, uint64_t size,
                      uint32_t mtime)
{
    (void)size;
    (void)mtime;
    list_ctx_t *c = arg;
    if (!name_ok(name)) return 0;
    mtp_rec_t r;
    int rc = mtp_idx_lookup(&c->m->idx, c->parent, name, &r);
    if (rc == -EIO) return 0;
    if (rc == 0 && is_dir_rec(&r) != is_dir) {
        retire(c->m, r.handle);
        rc = -ENOENT;
    }
    if (rc < 0) {
        rc = mtp_idx_alloc(&c->m->idx, c->parent, name, is_dir, &r);
        if (rc == -ENOSPC) note_full(c->m);
        if (rc < 0) return 0;
    }
    mtp_idx_mark_seen(&c->m->idx, r.handle);
    return 0;
}

static bool format_matches(const mtp_rec_t *r, uint32_t fmt)
{
    if (fmt == 0) return true;
    return fmt == (is_dir_rec(r) ? MTP_FMT_ASSOCIATION : MTP_FMT_UNDEFINED);
}

typedef struct {
    mtp_t   *m;
    uint32_t fmt;
    uint32_t n;
    bool     listed;
} sweep_t;

/* A child the listing did not see is gone: its handle is retired for good, so a
 * file of the same name created later is a new object. The handles that stay
 * are written into the dataset buffer, newest first. */
static int sweep_cb(void *arg, const mtp_rec_t *r, bool seen)
{
    sweep_t *s = arg;
    if (!s->listed) return 0;
    if (!seen && r->handle != s->m->pend_handle) return 1;
    if (format_matches(r, s->fmt)) {
        if (s->n < HANDLES_MAX) {
            uint8_t *d = s->m->buf + 4 + 4 * s->n;
            d[0] = (uint8_t)r->handle;
            d[1] = (uint8_t)(r->handle >> 8);
            d[2] = (uint8_t)(r->handle >> 16);
            d[3] = (uint8_t)(r->handle >> 24);
        }
        s->n++;
    }
    return 0;
}

static int refresh_dir(mtp_t *m, uint32_t dir, uint32_t fmt, uint32_t *count)
{
    char path[MTP_PATH_MAX];
    mtp_rec_t leaf;
    int rc = mtp_idx_path(&m->idx, dir, m->root, path, sizeof path, &leaf);
    if (rc < 0) return rc;

    list_ctx_t c = { m, dir };
    rc = m->fs->list(m->fs_ctx, path, refresh_cb, &c);
    sweep_t s = { m, fmt, 0, rc >= 0 };
    int wr = mtp_idx_children(&m->idx, dir, sweep_cb, &s);
    if (rc < 0) {
        if (rc == -ENOENT && dir) retire(m, dir);
        return rc;
    }
    if (wr < 0) return wr;
    *count = s.n;
    return 0;
}

static int obj_stat(mtp_t *m, const mtp_rec_t *r, const char *path, bool *is_dir,
                    uint32_t *size, uint32_t *mtime)
{
    if (r->handle == m->pend_handle) {
        *is_dir = false;
        *size = m->pend_size;
        *mtime = 0;
        return 0;
    }
    uint64_t sz;
    int rc = m->fs->stat(m->fs_ctx, path, is_dir, &sz, mtime);
    if (rc < 0) {
        if (rc == -ENOENT) retire(m, r->handle);
        return rc;
    }
    if (*is_dir != is_dir_rec(r)) {
        retire(m, r->handle);
        return -ENOENT;
    }
    *size = sz > 0xFFFFFFFFu ? 0xFFFFFFFFu : (uint32_t)sz;
    return 0;
}

/* ----- transaction plumbing ----------------------------------------------- */

static void release_xfer(mtp_t *m)
{
    if (m->fd >= 0) {
        m->fs->close(m->fs_ctx, m->fd);
        m->fd = -1;
    }
    if (m->pbuf) {
        m->palloc.release(m->palloc.ctx, m->pbuf);
        m->pbuf = NULL;
    }
}

static mtp_phase_t done(mtp_t *m, uint16_t code)
{
    m->resp = code;
    m->resp_np = 0;
    m->xfer = MTP_NONE;
    return MTP_PHASE_RESPONSE;
}

static mtp_phase_t done_p1(mtp_t *m, uint32_t p0)
{
    done(m, MTP_RC_OK);
    m->resp_p[0] = p0;
    m->resp_np = 1;
    return MTP_PHASE_RESPONSE;
}

static mtp_phase_t data_out_buf(mtp_t *m)
{
    if (m->buf_overflow) return done(m, MTP_RC_GENERAL_ERROR);
    m->resp = MTP_RC_OK;
    m->resp_np = 0;
    m->xfer = MTP_BUF;
    m->out_pos = 0;
    m->out_total = m->buf_len;
    m->out_left = m->buf_len;
    return MTP_PHASE_DATA_OUT;
}

int mtp_init(mtp_t *m, const mtp_fs_ops_t *fs, void *fs_ctx, const char *root,
             const mtp_index_ops_t *primary, void *primary_ctx,
             const mtp_index_ops_t *fallback, void *fallback_ctx,
             uint8_t *buf, const mtp_alloc_t *palloc, size_t payload_cap)
{
    if (!buf || !palloc || !palloc->alloc || !palloc->release ||
        payload_cap < 512 || payload_cap % 512 != 0)
        return -EINVAL;
    memset(m, 0, sizeof *m);
    m->fs = fs;
    m->fs_ctx = fs_ctx;
    m->root = root;
    m->buf = buf;
    m->palloc = *palloc;
    m->pcap = payload_cap;
    m->fd = -1;
    mtp_idx_init(&m->idx, primary, primary_ctx, fallback, fallback_ctx);
    return 0;
}

void mtp_set_serial(mtp_t *m, const char *serial)
{
    m->serial = serial;
}

void mtp_set_notice(mtp_t *m, void (*cb)(void *ctx, int what), void *ctx)
{
    m->notice = cb;
    m->notice_ctx = ctx;
}

void mtp_set_admin_busy(mtp_t *m, bool (*busy)(void *ctx), void *ctx)
{
    m->admin_busy = busy;
    m->admin_ctx = ctx;
}

void mtp_set_session_hook(mtp_t *m, void (*cb)(void *ctx, bool open), void *ctx)
{
    m->session_cb = cb;
    m->session_ctx = ctx;
}

static void session_ended(mtp_t *m)
{
    if (m->session_cb) m->session_cb(m->session_ctx, false);
}

bool mtp_session_open(const mtp_t *m)
{
    return *(const volatile bool *)&m->session;
}

void mtp_reset(mtp_t *m)
{
    release_xfer(m);
    const bool was_open = m->session;
    m->session = false;
    m->xfer = MTP_NONE;
    forget_session(m);
    if (was_open) session_ended(m);
}

/* ----- operations --------------------------------------------------------- */

static mtp_phase_t op_device_info(mtp_t *m)
{
    put16(m, 100);
    put32(m, MTP_VENDOR_EXT_ID);
    put16(m, 100);
    put_str(m, MTP_VENDOR_EXT_DESC);
    put16(m, 0);
    put32(m, sizeof s_ops / sizeof s_ops[0]);
    for (size_t i = 0; i < sizeof s_ops / sizeof s_ops[0]; i++) put16(m, s_ops[i]);
    put32(m, 0);
    put32(m, 0);
    put32(m, 0);
    put32(m, 2);
    put16(m, MTP_FMT_UNDEFINED);
    put16(m, MTP_FMT_ASSOCIATION);
    put_str(m, MTP_USB_MANUFACTURER);
    put_str(m, MTP_USB_PRODUCT);
    put_str(m, "1.0");
    put_str(m, m->serial ? m->serial : MTP_USB_SERIAL);
    return data_out_buf(m);
}

static mtp_phase_t op_open_session(mtp_t *m, const uint32_t *p, unsigned np)
{
    if (np < 1 || p[0] == 0) return done(m, MTP_RC_INVALID_PARAMETER);
    if (m->session) {
        done(m, MTP_RC_SESSION_ALREADY_OPEN);
        m->resp_p[0] = p[0];
        m->resp_np = 1;
        return MTP_PHASE_RESPONSE;
    }
    /* The flag goes up before the probe: the administrator raises its own flag
     * and then reads this one under the same lock, so one of the two sees the
     * other (sd_admin.h). */
    *(volatile bool *)&m->session = true;
    if (m->admin_busy && m->admin_busy(m->admin_ctx)) {
        *(volatile bool *)&m->session = false;
        return done(m, MTP_RC_DEVICE_BUSY);
    }
    int rc = begin_session_index(m);
    if (rc < 0) {
        *(volatile bool *)&m->session = false;
        return done(m, MTP_RC_STORE_NOT_AVAILABLE);
    }
    if (m->session_cb) m->session_cb(m->session_ctx, true);
    return done(m, MTP_RC_OK);
}

static mtp_phase_t op_storage_info(mtp_t *m, const uint32_t *p, unsigned np)
{
    if (np < 1 || p[0] != MTP_STORAGE_ID) return done(m, MTP_RC_INVALID_STORAGE_ID);
    uint64_t total, avail;
    if (m->fs->statfs(m->fs_ctx, &total, &avail) < 0)
        return done(m, MTP_RC_STORE_NOT_AVAILABLE);
    put16(m, 0x0004);
    put16(m, 0x0002);
    put16(m, 0x0000);
    put64(m, total);
    put64(m, avail);
    put32(m, 0xFFFFFFFFu);
    put_str(m, "SD card");
    put_str(m, "");
    return data_out_buf(m);
}

static int resolve_parent(mtp_t *m, uint32_t raw, uint32_t *dir)
{
    if (raw == 0 || raw == PARENT_ROOT_ALL) { *dir = 0; return 0; }
    mtp_rec_t r;
    if (mtp_idx_get(&m->idx, raw, &r) < 0) return MTP_RC_INVALID_OBJECT_HANDLE;
    if (!is_dir_rec(&r)) return MTP_RC_INVALID_PARENT;
    *dir = raw;
    return 0;
}

static mtp_phase_t op_object_handles(mtp_t *m, const uint32_t *p, unsigned np, bool count_only)
{
    uint32_t storage = np > 0 ? p[0] : PARENT_ROOT_ALL;
    if (storage != PARENT_ROOT_ALL && storage != MTP_STORAGE_ID)
        return done(m, MTP_RC_INVALID_STORAGE_ID);
    uint32_t fmt = np > 1 ? p[1] : 0;
    uint32_t dir;
    int bad = resolve_parent(m, np > 2 ? p[2] : PARENT_ROOT_ALL, &dir);
    if (bad) return done(m, (uint16_t)bad);

    uint32_t n = 0;
    int rc = refresh_dir(m, dir, fmt, &n);
    if (rc < 0) return done(m, dir == 0 ? MTP_RC_STORE_NOT_AVAILABLE : errno_to_rc(rc));
    if (count_only) return done_p1(m, n);

    if (n > HANDLES_MAX) return done(m, MTP_RC_GENERAL_ERROR);
    uint8_t *d = m->buf + 4;
    for (uint32_t i = 0; i < n / 2; i++) {
        uint8_t t[4];
        memcpy(t, d + 4 * i, 4);
        memcpy(d + 4 * i, d + 4 * (n - 1 - i), 4);
        memcpy(d + 4 * (n - 1 - i), t, 4);
    }
    m->buf_len = 0;
    put32(m, n);
    m->buf_len = 4 + 4 * (size_t)n;
    return data_out_buf(m);
}

static mtp_phase_t op_object_info(mtp_t *m, const uint32_t *p, unsigned np)
{
    char path[MTP_PATH_MAX];
    mtp_rec_t r;
    int rc = obj_path(m, np > 0 ? p[0] : 0, path, sizeof path, &r);
    if (rc < 0) return done(m, errno_to_rc(rc));
    bool is_dir;
    uint32_t size, mtime;
    rc = obj_stat(m, &r, path, &is_dir, &size, &mtime);
    if (rc < 0) return done(m, errno_to_rc(rc));

    char date[32];
    put32(m, MTP_STORAGE_ID);
    put16(m, is_dir ? MTP_FMT_ASSOCIATION : MTP_FMT_UNDEFINED);
    put16(m, 0);
    put32(m, is_dir ? 0 : size);
    put16(m, 0);
    for (int i = 0; i < 6; i++) put32(m, 0);
    put32(m, r.parent);
    put16(m, is_dir ? 0x0001 : 0);
    put32(m, 0);
    put32(m, 0);
    put_str(m, r.name);
    fmt_date(mtime, date);
    put_str(m, date);
    put_str(m, date);
    put_str(m, "");
    return data_out_buf(m);
}

static mtp_phase_t start_read(mtp_t *m, const char *path, uint64_t off, uint64_t len)
{
    m->xfer = MTP_FILE;
    m->out_total = len;
    m->out_left = len;
    m->file_off = off;
    m->io_error = false;
    m->resp = MTP_RC_OK;
    m->resp_np = 0;
    if (len == 0) {
        m->xfer = MTP_BUF;
        m->buf_len = 0;
        m->out_pos = 0;
        return MTP_PHASE_DATA_OUT;
    }
    int rc = m->fs->open(m->fs_ctx, path, MTP_O_READ);
    if (rc < 0) return done(m, errno_to_rc(rc));
    m->fd = rc;
    return MTP_PHASE_DATA_OUT;
}

static mtp_phase_t op_get_object(mtp_t *m, const uint32_t *p, unsigned np, bool partial)
{
    char path[MTP_PATH_MAX];
    mtp_rec_t r;
    int rc = obj_path(m, np > 0 ? p[0] : 0, path, sizeof path, &r);
    if (rc < 0) return done(m, errno_to_rc(rc));
    bool is_dir;
    uint32_t size, mtime;
    rc = obj_stat(m, &r, path, &is_dir, &size, &mtime);
    if (rc < 0) return done(m, errno_to_rc(rc));
    if (is_dir) return done(m, MTP_RC_INVALID_OBJECT_HANDLE);

    uint64_t off = 0, len = size;
    if (partial) {
        if (np < 3) return done(m, MTP_RC_INVALID_PARAMETER);
        off = p[1];
        if (off > size || (off == size && p[2] != 0)) return done(m, MTP_RC_INVALID_PARAMETER);
        len = size - off;
        if (p[2] < len) len = p[2];
    }
    mtp_phase_t ph = start_read(m, path, off, len);
    if (ph == MTP_PHASE_DATA_OUT && partial) {
        m->resp_p[0] = (uint32_t)len;
        m->resp_np = 1;
    }
    return ph;
}

typedef struct {
    bool is_dir;
    bool found;
    char name[260];
} first_t;

static int first_cb(void *arg, const char *name, bool is_dir, uint64_t size, uint32_t mtime)
{
    first_t *f = arg;
    (void)size; (void)mtime;
    if (strlen(name) >= sizeof f->name) return 0;
    strcpy(f->name, name);
    f->is_dir = is_dir;
    f->found = true;
    return 1;
}

/* Iterative on purpose: this runs on the TinyUSB task, so the whole tree is
 * walked with one path buffer edited in place and one listing frame, whatever
 * the depth. */
static int del_tree(mtp_t *m, char *path, bool is_dir)
{
    if (!is_dir) return m->fs->unlink(m->fs_ctx, path);
    size_t base = strlen(path);
    size_t len = base;
    int depth = 0;
    for (;;) {
        first_t f = { false, false, "" };
        int rc = m->fs->list(m->fs_ctx, path, first_cb, &f);
        if (rc < 0) return rc;
        if (f.found) {
            int w = snprintf(path + len, MTP_PATH_MAX - len, "/%s", f.name);
            if (w < 0 || (size_t)w >= MTP_PATH_MAX - len) {
                path[len] = '\0';
                return -ENAMETOOLONG;
            }
            if (!f.is_dir) {
                rc = m->fs->unlink(m->fs_ctx, path);
                path[len] = '\0';
                if (rc < 0) return rc;
                continue;
            }
            if (depth + 1 >= MTP_MAX_DEPTH) {
                path[len] = '\0';
                return -ENAMETOOLONG;
            }
            len += (size_t)w;
            depth++;
            continue;
        }
        rc = m->fs->rmdir(m->fs_ctx, path);
        if (rc < 0) return rc;
        if (depth == 0) return 0;
        while (path[len - 1] != '/') len--;
        len--;
        path[len] = '\0';
        depth--;
    }
}

static mtp_phase_t op_delete(mtp_t *m, const uint32_t *p, unsigned np)
{
    if (np > 0 && p[0] == PARENT_ROOT_ALL) return done(m, MTP_RC_PARAM_NOT_SUPPORTED);
    char path[MTP_PATH_MAX];
    mtp_rec_t r;
    int rc = obj_path(m, np > 0 ? p[0] : 0, path, sizeof path, &r);
    if (rc < 0) return done(m, errno_to_rc(rc));
    if (r.handle != m->pend_handle) {
        rc = del_tree(m, path, is_dir_rec(&r));
        if (rc < 0) return done(m, errno_to_rc(rc));
    }
    retire(m, r.handle);
    return done(m, MTP_RC_OK);
}

static mtp_phase_t op_send_object_info(mtp_t *m, const uint32_t *p, unsigned np)
{
    uint32_t storage = np > 0 ? p[0] : 0;
    if (storage != 0 && storage != MTP_STORAGE_ID) return done(m, MTP_RC_INVALID_STORAGE_ID);
    uint32_t raw = np > 1 ? p[1] : 0;
    uint32_t dir;
    int bad = resolve_parent(m, raw, &dir);
    if (bad) return done(m, bad == MTP_RC_INVALID_OBJECT_HANDLE ? MTP_RC_INVALID_PARENT : (uint16_t)bad);
    m->pend_parent = raw;
    m->xfer = MTP_OBJINFO;
    m->buf_len = 0;
    m->buf_overflow = false;
    m->resp_np = 0;
    return MTP_PHASE_DATA_IN;
}

static mtp_phase_t op_send_object(mtp_t *m)
{
    if (m->pend_handle == 0) return done(m, MTP_RC_NO_VALID_OBJECT_INFO);
    char path[MTP_PATH_MAX];
    mtp_rec_t r;
    int rc = obj_path(m, m->pend_handle, path, sizeof path, &r);
    if (rc < 0) return done(m, errno_to_rc(rc));
    /* Before the open: a refused SendObject must not truncate an existing file. */
    m->pbuf = m->palloc.alloc(m->palloc.ctx, m->pcap);
    if (!m->pbuf) {
        retire(m, r.handle);
        notice(m, MTP_NOTICE_PAYLOAD_NOMEM);
        return done(m, errno_to_rc(-ENOMEM));
    }
    rc = m->fs->open(m->fs_ctx, path, MTP_O_WRITE);
    if (rc < 0) {
        release_xfer(m);
        return done(m, rc == -ENOENT ? MTP_RC_GENERAL_ERROR : errno_to_rc(rc));
    }
    m->fd = rc;
    m->xfer = MTP_FILE;
    m->file_off = 0;
    m->wfill = 0;
    m->werr = 0;
    m->resp_np = 0;
    return MTP_PHASE_DATA_IN;
}

mtp_phase_t mtp_command(mtp_t *m, uint16_t op, const uint32_t *p, unsigned np)
{
    release_xfer(m);
    m->xfer = MTP_NONE;
    m->buf_len = 0;
    m->buf_overflow = false;
    m->io_error = false;
    m->resp_np = 0;

    if (op == MTP_OP_GET_DEVICE_INFO) return op_device_info(m);
    if (op == MTP_OP_OPEN_SESSION) return op_open_session(m, p, np);
    if (!m->session) return done(m, MTP_RC_SESSION_NOT_OPEN);

    switch (op) {
    case MTP_OP_CLOSE_SESSION:
        m->session = false;
        forget_session(m);
        session_ended(m);
        return done(m, MTP_RC_OK);
    case MTP_OP_GET_STORAGE_IDS:
        put32(m, 1);
        put32(m, MTP_STORAGE_ID);
        return data_out_buf(m);
    case MTP_OP_GET_STORAGE_INFO:   return op_storage_info(m, p, np);
    case MTP_OP_GET_NUM_OBJECTS:    return op_object_handles(m, p, np, true);
    case MTP_OP_GET_OBJECT_HANDLES: return op_object_handles(m, p, np, false);
    case MTP_OP_GET_OBJECT_INFO:    return op_object_info(m, p, np);
    case MTP_OP_GET_OBJECT:         return op_get_object(m, p, np, false);
    case MTP_OP_GET_PARTIAL_OBJECT: return op_get_object(m, p, np, true);
    case MTP_OP_DELETE_OBJECT:      return op_delete(m, p, np);
    case MTP_OP_SEND_OBJECT_INFO:   return op_send_object_info(m, p, np);
    case MTP_OP_SEND_OBJECT:        return op_send_object(m);
    default:                        return done(m, MTP_RC_OP_NOT_SUPPORTED);
    }
}

uint16_t mtp_resp_code(const mtp_t *m)
{
    return m->resp;
}

const uint32_t *mtp_resp_params(const mtp_t *m, unsigned *np)
{
    *np = m->resp_np;
    return m->resp_p;
}

uint64_t mtp_out_length(const mtp_t *m)
{
    return m->out_total;
}

size_t mtp_out_read(mtp_t *m, void *dst, size_t cap)
{
    if (m->xfer == MTP_BUF) {
        size_t n = m->buf_len - m->out_pos;
        if (n > cap) n = cap;
        memcpy(dst, m->buf + m->out_pos, n);
        m->out_pos += n;
        return n;
    }
    if (m->xfer != MTP_FILE || m->out_left == 0) return 0;
    size_t want = m->out_left < cap ? (size_t)m->out_left : cap;
    int r = m->fs->pread(m->fs_ctx, m->fd, m->file_off, dst, want);
    if (r <= 0) {
        m->io_error = true;
        return 0;
    }
    m->file_off += (uint64_t)r;
    m->out_left -= (uint64_t)r;
    return (size_t)r;
}

void mtp_out_end(mtp_t *m)
{
    if (m->xfer == MTP_FILE) {
        if (m->io_error) m->resp = MTP_RC_GENERAL_ERROR;
        else if (m->out_left > 0) m->resp = MTP_RC_INCOMPLETE_TRANSFER;
    }
    release_xfer(m);
    m->xfer = MTP_NONE;
}

/* One write per buffer, from an offset that is a multiple of it: FatFS turns that
 * into whole-sector multi-block commands, each one liveness section in vfs.c. */
static int flush_payload(mtp_t *m)
{
    int r = m->fs->pwrite(m->fs_ctx, m->fd, m->file_off, m->pbuf, m->wfill);
    if (r >= 0 && (size_t)r != m->wfill) r = -EIO;
    if (r < 0) {
        m->werr = -r;
        return r;
    }
    m->file_off += m->wfill;
    m->wfill = 0;
    return 0;
}

int mtp_in_write(mtp_t *m, const void *src, size_t len)
{
    if (m->xfer == MTP_OBJINFO) {
        if (m->buf_len + len > MTP_DATASET_MAX) {
            m->buf_overflow = true;
            return -EFBIG;
        }
        memcpy(m->buf + m->buf_len, src, len);
        m->buf_len += len;
        return 0;
    }
    if (m->xfer != MTP_FILE) return -EINVAL;
    if (m->werr) return -m->werr;
    const uint8_t *in = src;
    while (len > 0) {
        size_t n = m->pcap - m->wfill;
        if (n > len) n = len;
        memcpy(m->pbuf + m->wfill, in, n);
        m->wfill += n;
        in += n;
        len -= n;
        if (m->wfill == m->pcap) {
            int r = flush_payload(m);
            if (r < 0) return r;
        }
    }
    return 0;
}

static void finish_object_info(mtp_t *m)
{
    if (m->buf_overflow || m->buf_len < OBJINFO_FIXED + 1) {
        done(m, MTP_RC_NO_VALID_OBJECT_INFO);
        return;
    }
    uint16_t fmt = get16(m->buf + 4);
    uint32_t size = get32(m->buf + 8);
    char name[MTP_NAME_MAX + 1];
    if (mtp_str_get(m->buf + OBJINFO_FIXED, m->buf_len - OBJINFO_FIXED, name, sizeof name) < 0 ||
        !name_ok(name)) {
        done(m, MTP_RC_NO_VALID_OBJECT_INFO);
        return;
    }

    uint32_t dir;
    if (resolve_parent(m, m->pend_parent, &dir) != 0) {
        done(m, MTP_RC_INVALID_PARENT);
        return;
    }

    bool want_dir = fmt == MTP_FMT_ASSOCIATION;
    mtp_rec_t o;
    int rc = mtp_idx_lookup(&m->idx, dir, name, &o);
    if (rc == 0 && is_dir_rec(&o) != want_dir) {
        done(m, MTP_RC_GENERAL_ERROR);
        return;
    }
    if (rc < 0) {
        rc = mtp_idx_alloc(&m->idx, dir, name, want_dir, &o);
        if (rc == -ENOSPC) note_full(m);
        if (rc < 0) {
            done(m, rc == -ENOSPC ? MTP_RC_STORE_FULL : MTP_RC_GENERAL_ERROR);
            return;
        }
        if (want_dir) {
            char path[MTP_PATH_MAX];
            mtp_rec_t leaf;
            rc = mtp_idx_path(&m->idx, o.handle, m->root, path, sizeof path, &leaf);
            if (rc == 0) rc = m->fs->mkdir(m->fs_ctx, path);
            if (rc < 0) {
                retire(m, o.handle);
                done(m, errno_to_rc(rc));
                return;
            }
        }
    }
    if (!want_dir) {
        m->pend_handle = o.handle;
        m->pend_size = size;
    } else {
        m->pend_handle = 0;
    }

    done(m, MTP_RC_OK);
    m->resp_p[0] = MTP_STORAGE_ID;
    m->resp_p[1] = m->pend_parent;
    m->resp_p[2] = o.handle;
    m->resp_np = 3;
}

void mtp_in_end(mtp_t *m, bool complete)
{
    mtp_xfer_kind_t kind = m->xfer;
    if (kind == MTP_FILE && complete && m->werr == 0 && m->wfill > 0) flush_payload(m);
    release_xfer(m);
    m->xfer = MTP_NONE;

    if (kind == MTP_OBJINFO) {
        if (!complete) done(m, MTP_RC_INCOMPLETE_TRANSFER);
        else finish_object_info(m);
        return;
    }
    if (kind != MTP_FILE) {
        done(m, MTP_RC_GENERAL_ERROR);
        return;
    }

    uint32_t h = m->pend_handle;
    m->pend_handle = 0;
    m->wfill = 0;
    if (h == 0) {
        done(m, MTP_RC_GENERAL_ERROR);
        return;
    }
    if (!complete || m->werr) {
        char path[MTP_PATH_MAX];
        mtp_rec_t r;
        if (obj_path(m, h, path, sizeof path, &r) == 0) m->fs->unlink(m->fs_ctx, path);
        retire(m, h);
        done(m, complete ? errno_to_rc(m->werr) : MTP_RC_INCOMPLETE_TRANSFER);
        return;
    }
    done(m, MTP_RC_OK);
}

bool mtp_rx_done(bool unknown_len, uint32_t left, size_t got, size_t requested)
{
    return unknown_len ? got < requested : left == 0;
}

bool mtp_rx_expects_zlp(bool unknown_len, uint32_t container_len, size_t packet)
{
    return !unknown_len && packet > 0 && container_len > 0 && container_len % packet == 0;
}

/* A host that gave up on a data phase (timeout, another client on the same
 * interface, a reset it did not announce) sends its next command where the
 * first packet of the data was expected; without this the responder reads that
 * command as data and every later command times out until the bus is reset. */
bool mtp_rx_abandoned(bool first, const uint8_t *pkt, size_t got)
{
    return first && got >= MTP_HDR_LEN && get16(pkt + 4) == MTP_CT_COMMAND;
}
