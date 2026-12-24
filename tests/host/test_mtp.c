/*
 * kernel/duneos_kernel/src/drivers/usb/mtp.c — SD-BUSY-01, compiled from the
 * shipped source against an in-memory filesystem. The board stays the owner of
 * the filesystem: everything the PC does goes through these ops.
 */

#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "duneos/mtp.h"
#include "duneos/mtp_identity.h"
#include "tassert.h"

#define FAKE_NODES 1400
#define FAKE_FDS   4

typedef struct {
    bool     used;
    bool     is_dir;
    char     path[MTP_PATH_MAX];
    uint8_t *data;
    size_t   size;
    uint32_t mtime;
} node_t;

#define WLOG_MAX 512

typedef struct {
    node_t nodes[FAKE_NODES];
    int    fds[FAKE_FDS];
    int    open_fds;
    int    calls;
    int    nwrites;
    int    fail_write_at;
    uint64_t woff[WLOG_MAX];
    size_t   wlen[WLOG_MAX];
} fake_t;

static fake_t g_fake;

static node_t *node_find(fake_t *f, const char *path)
{
    for (int i = 0; i < FAKE_NODES; i++)
        if (f->nodes[i].used && strcmp(f->nodes[i].path, path) == 0) return &f->nodes[i];
    return NULL;
}

static node_t *node_add(fake_t *f, const char *path, bool is_dir)
{
    node_t *n = node_find(f, path);
    if (n) return n;
    for (int i = 0; i < FAKE_NODES; i++) {
        if (!f->nodes[i].used) {
            memset(&f->nodes[i], 0, sizeof f->nodes[i]);
            f->nodes[i].used = true;
            f->nodes[i].is_dir = is_dir;
            strcpy(f->nodes[i].path, path);
            return &f->nodes[i];
        }
    }
    return NULL;
}

static void node_set(fake_t *f, const char *path, const void *data, size_t n)
{
    node_t *nd = node_add(f, path, false);
    free(nd->data);
    nd->data = malloc(n ? n : 1);
    memcpy(nd->data, data, n);
    nd->size = n;
}

static bool is_child(const char *dir, const char *path, const char **name)
{
    size_t d = strlen(dir);
    if (strncmp(path, dir, d) != 0 || path[d] != '/') return false;
    if (strchr(path + d + 1, '/')) return false;
    *name = path + d + 1;
    return true;
}

static int f_list(void *ctx, const char *path, mtp_list_cb cb, void *arg)
{
    fake_t *f = ctx;
    f->calls++;
    node_t *dn = node_find(f, path);
    if (strcmp(path, "/sd") != 0 && (!dn || !dn->is_dir)) return -ENOENT;
    for (int i = 0; i < FAKE_NODES; i++) {
        const char *name;
        if (f->nodes[i].used && is_child(path, f->nodes[i].path, &name))
            if (cb(arg, name, f->nodes[i].is_dir, f->nodes[i].size, f->nodes[i].mtime))
                break;
    }
    return 0;
}

static int f_stat(void *ctx, const char *path, bool *is_dir, uint64_t *size, uint32_t *mtime)
{
    ((fake_t *)ctx)->calls++;
    node_t *n = node_find(ctx, path);
    if (!n) return -ENOENT;
    *is_dir = n->is_dir;
    *size = n->size;
    *mtime = n->mtime;
    return 0;
}

static int f_open(void *ctx, const char *path, int mode)
{
    fake_t *f = ctx;
    f->calls++;
    node_t *n = node_find(f, path);
    if (mode == MTP_O_WRITE) {
        if (n && n->is_dir) return -EISDIR;
        if (!n) n = node_add(f, path, false);
        if (!n) return -ENOSPC;
        free(n->data);
        n->data = NULL;
        n->size = 0;
    } else if (!n || n->is_dir) {
        return -ENOENT;
    }
    for (int i = 0; i < FAKE_FDS; i++) {
        if (f->fds[i] == 0) {
            f->fds[i] = (int)(n - f->nodes) + 1;
            f->open_fds++;
            return i;
        }
    }
    return -EMFILE;
}

static int f_pread(void *ctx, int fd, uint64_t off, void *buf, size_t len)
{
    fake_t *f = ctx;
    node_t *n = &f->nodes[f->fds[fd] - 1];
    if (off >= n->size) return 0;
    size_t k = n->size - (size_t)off < len ? n->size - (size_t)off : len;
    memcpy(buf, n->data + off, k);
    return (int)k;
}

static int f_pwrite(void *ctx, int fd, uint64_t off, const void *buf, size_t len)
{
    fake_t *f = ctx;
    node_t *n = &f->nodes[f->fds[fd] - 1];
    if (f->nwrites < WLOG_MAX) {
        f->woff[f->nwrites] = off;
        f->wlen[f->nwrites] = len;
    }
    f->nwrites++;
    if (f->fail_write_at && f->nwrites == f->fail_write_at) return -EIO;
    if (off + len > n->size) {
        n->data = realloc(n->data, (size_t)off + len);
        n->size = (size_t)off + len;
    }
    memcpy(n->data + off, buf, len);
    return (int)len;
}

static int f_close(void *ctx, int fd)
{
    fake_t *f = ctx;
    f->fds[fd] = 0;
    f->open_fds--;
    return 0;
}

static void node_free(node_t *n)
{
    free(n->data);
    memset(n, 0, sizeof *n);
}

static int f_unlink(void *ctx, const char *path)
{
    ((fake_t *)ctx)->calls++;
    node_t *n = node_find(ctx, path);
    if (!n || n->is_dir) return -ENOENT;
    node_free(n);
    return 0;
}

static int f_rmdir(void *ctx, const char *path)
{
    fake_t *f = ctx;
    node_t *n = node_find(f, path);
    if (!n || !n->is_dir) return -ENOENT;
    for (int i = 0; i < FAKE_NODES; i++) {
        const char *name;
        if (f->nodes[i].used && is_child(path, f->nodes[i].path, &name)) return -ENOTEMPTY;
    }
    node_free(n);
    return 0;
}

static int f_mkdir(void *ctx, const char *path)
{
    ((fake_t *)ctx)->calls++;
    return node_add(ctx, path, true) ? 0 : -ENOSPC;
}

static int f_statfs(void *ctx, uint64_t *total, uint64_t *avail)
{
    ((fake_t *)ctx)->calls++;
    *total = 8ull << 30;
    *avail = 5ull << 30;
    return 0;
}

static const mtp_fs_ops_t FS = {
    f_list, f_stat, f_open, f_pread, f_pwrite, f_close,
    f_unlink, f_rmdir, f_mkdir, f_statfs,
};

static void fake_reset(void)
{
    for (int i = 0; i < FAKE_NODES; i++) free(g_fake.nodes[i].data);
    memset(&g_fake, 0, sizeof g_fake);
}

/* The index storage: a flat record file, as the board has on /data. */
typedef struct {
    uint8_t  data[MTP_IDX_MAX_SLOTS * MTP_IDX_REC_SIZE];
    uint32_t cap;
    bool     fail_open;
    bool     is_open;
    int      opens;
    int      closes;
    long     reads;
    long     writes;
} idx_store_t;

static idx_store_t g_idx, g_idx_fb;

static int ix_open(void *ctx)
{
    idx_store_t *x = ctx;
    if (x->fail_open) return -ENODEV;
    memset(x->data, 0, sizeof x->data);
    x->is_open = true;
    x->opens++;
    return (int)x->cap;
}

static int ix_read(void *ctx, uint32_t slot, void *rec, size_t len)
{
    idx_store_t *x = ctx;
    x->reads++;
    memcpy(rec, x->data + (size_t)slot * len, len);
    return 0;
}

static int ix_write(void *ctx, uint32_t slot, const void *rec, size_t len)
{
    idx_store_t *x = ctx;
    x->writes++;
    memcpy(x->data + (size_t)slot * len, rec, len);
    return 0;
}

static void ix_close(void *ctx)
{
    idx_store_t *x = ctx;
    x->is_open = false;
    x->closes++;
}

static const mtp_index_ops_t IX = { ix_open, ix_read, ix_write, ix_close };

static int g_notice_fallback;
static int g_notice_full;

static void on_notice(void *ctx, int what)
{
    (void)ctx;
    if (what == MTP_NOTICE_IDX_FALLBACK) g_notice_fallback++;
    if (what == MTP_NOTICE_IDX_FULL) g_notice_full++;
}

#define WBUF 8192
static uint8_t g_dbuf[MTP_DATASET_MAX];
static mtp_t   g_m;

/* The payload allocator: counts every call and can be told to fail. */
static struct {
    int  allocs;
    int  frees;
    int  attempts;
    bool fail;
    int  live;
} g_pa;

static void *pa_alloc(void *ctx, size_t n)
{
    (void)ctx;
    g_pa.attempts++;
    if (g_pa.fail) return NULL;
    g_pa.allocs++;
    g_pa.live++;
    return malloc(n);
}

static void pa_free(void *ctx, void *p)
{
    (void)ctx;
    g_pa.frees++;
    g_pa.live--;
    free(p);
}

static const mtp_alloc_t PA = { pa_alloc, pa_free, NULL };

static void setup_wbuf(size_t cap, size_t wbuf)
{
    memset(&g_pa, 0, sizeof g_pa);
    fake_reset();
    memset(&g_idx, 0, sizeof g_idx);
    memset(&g_idx_fb, 0, sizeof g_idx_fb);
    g_idx.cap = (uint32_t)cap;
    g_idx_fb.cap = 64;
    g_notice_fallback = 0;
    g_notice_full = 0;
    CHECK_INT(mtp_init(&g_m, &FS, &g_fake, "/sd", &IX, &g_idx, &IX, &g_idx_fb, g_dbuf, &PA, wbuf), 0);
    mtp_set_notice(&g_m, on_notice, NULL);
}

static void setup(size_t cap)
{
    setup_wbuf(cap, WBUF);
}

static uint8_t g_out[4096];
static size_t  g_out_n;

static mtp_phase_t cmd(uint16_t op, uint32_t a, uint32_t b, uint32_t c, unsigned np)
{
    uint32_t p[3] = { a, b, c };
    return mtp_command(&g_m, op, p, np);
}

/* Runs an op that answers with data and drains it in `chunk` pieces. */
static uint16_t fetch(uint16_t op, uint32_t a, uint32_t b, uint32_t c, unsigned np, size_t chunk)
{
    g_out_n = 0;
    mtp_phase_t ph = cmd(op, a, b, c, np);
    if (ph == MTP_PHASE_DATA_OUT) {
        size_t n;
        while ((n = mtp_out_read(&g_m, g_out + g_out_n, chunk)) > 0) g_out_n += n;
        mtp_out_end(&g_m);
    }
    return mtp_resp_code(&g_m);
}

static uint32_t le32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static void open_session(void)
{
    CHECK_INT(cmd(MTP_OP_OPEN_SESSION, 1, 0, 0, 1), MTP_PHASE_RESPONSE);
    CHECK_INT(mtp_resp_code(&g_m), MTP_RC_OK);
}

static uint32_t list_root_handle(const char *want)
{
    CHECK_INT(fetch(MTP_OP_GET_OBJECT_HANDLES, MTP_STORAGE_ID, 0, MTP_HANDLE_ROOT_ALL, 3, 64),
              MTP_RC_OK);
    uint32_t n = le32(g_out);
    uint32_t handles[64];
    for (uint32_t i = 0; i < n && i < 64; i++) handles[i] = le32(g_out + 4 + 4 * i);
    for (uint32_t i = 0; i < n && i < 64; i++) {
        uint32_t h = handles[i];
        CHECK_INT(fetch(MTP_OP_GET_OBJECT_INFO, h, 0, 0, 1, 512), MTP_RC_OK);
        char name[MTP_NAME_MAX + 1];
        CHECK(mtp_str_get(g_out + 52, g_out_n - 52, name, sizeof name) > 0);
        if (strcmp(name, want) == 0) return h;
    }
    return 0;
}

static size_t build_objinfo(uint8_t *dst, uint16_t fmt, uint32_t size, const char *name)
{
    memset(dst, 0, 52);
    dst[4] = (uint8_t)fmt;
    dst[5] = (uint8_t)(fmt >> 8);
    memcpy(dst + 8, &size, 4);
    int n = mtp_str_put(dst + 52, 300, name);
    CHECK(n > 0);
    size_t len = 52 + (size_t)(n > 0 ? n : 0);
    dst[len++] = 0;
    dst[len++] = 0;
    dst[len++] = 0;
    return len;
}

static uint32_t send_info(uint32_t parent, uint16_t fmt, uint32_t size, const char *name,
                          uint16_t *rc)
{
    uint8_t ds[512];
    size_t n = build_objinfo(ds, fmt, size, name);
    if (cmd(MTP_OP_SEND_OBJECT_INFO, MTP_STORAGE_ID, parent, 0, 2) != MTP_PHASE_DATA_IN) {
        *rc = mtp_resp_code(&g_m);
        return 0;
    }
    CHECK_INT(mtp_in_write(&g_m, ds, n), 0);
    mtp_in_end(&g_m, true);
    *rc = mtp_resp_code(&g_m);
    unsigned np;
    const uint32_t *p = mtp_resp_params(&g_m, &np);
    return np == 3 ? p[2] : 0;
}

static void test_strings_roundtrip_non_ascii(void)
{
    const char *names[] = { "plain.txt", "caf\xC3\xA9.txt", "\xE6\x97\xA5\xE6\x9C\xAC\xE8\xAA\x9E.txt",
                            "emoji\xF0\x9F\x98\x80.bin", "" };
    for (size_t i = 0; i < sizeof names / sizeof names[0]; i++) {
        uint8_t wire[600];
        char back[MTP_NAME_MAX + 1];
        int w = mtp_str_put(wire, sizeof wire, names[i]);
        CHECK(w > 0);
        CHECK_INT(mtp_str_get(wire, (size_t)w, back, sizeof back), w);
        CHECK_STR(back, names[i]);
    }
    uint8_t wire[16];
    CHECK_INT(mtp_str_put(wire, sizeof wire, "\xC3\xA9"), 1 + 2 * 2);
    CHECK_INT(wire[0], 2);
    CHECK_INT(wire[1], 0xE9);
    CHECK_INT(wire[2], 0x00);
    CHECK_INT(mtp_str_put(wire, sizeof wire, "\xC3"), -1);
}

static void test_session_is_required(void)
{
    setup(16);
    CHECK_INT(cmd(MTP_OP_GET_STORAGE_IDS, 0, 0, 0, 0), MTP_PHASE_RESPONSE);
    CHECK_INT(mtp_resp_code(&g_m), MTP_RC_SESSION_NOT_OPEN);
    CHECK_INT(fetch(MTP_OP_GET_DEVICE_INFO, 0, 0, 0, 0, 64), MTP_RC_OK);
    CHECK(g_out_n > 40);
    open_session();
    CHECK_INT(cmd(MTP_OP_OPEN_SESSION, 1, 0, 0, 1), MTP_PHASE_RESPONSE);
    CHECK_INT(mtp_resp_code(&g_m), MTP_RC_SESSION_ALREADY_OPEN);
    CHECK_INT(cmd(0x9999, 0, 0, 0, 0), MTP_PHASE_RESPONSE);
    CHECK_INT(mtp_resp_code(&g_m), MTP_RC_OP_NOT_SUPPORTED);
}

static void test_storage_info(void)
{
    setup(16);
    open_session();
    CHECK_INT(fetch(MTP_OP_GET_STORAGE_IDS, 0, 0, 0, 0, 64), MTP_RC_OK);
    CHECK_INT(le32(g_out), 1);
    CHECK_INT(le32(g_out + 4), MTP_STORAGE_ID);
    CHECK_INT(fetch(MTP_OP_GET_STORAGE_INFO, MTP_STORAGE_ID, 0, 0, 1, 64), MTP_RC_OK);
    CHECK_INT(g_out[6], 0x00);
    CHECK_INT(le32(g_out + 14), (uint32_t)(5ull << 30));
    CHECK_INT(fetch(MTP_OP_GET_STORAGE_INFO, 7, 0, 0, 1, 64), MTP_RC_INVALID_STORAGE_ID);
}

static void test_listing_and_object_info(void)
{
    setup(16);
    node_add(&g_fake, "/sd/music", true);
    node_set(&g_fake, "/sd/hello.txt", "hello", 5);
    node_set(&g_fake, "/sd/caf\xC3\xA9.txt", "x", 1);
    node_set(&g_fake, "/sd/\xE6\x97\xA5\xE6\x9C\xAC.txt", "yy", 2);
    node_find(&g_fake, "/sd/hello.txt")->mtime = 1700000000u;
    node_set(&g_fake, "/sd/music/a.mp3", "abc", 3);
    open_session();

    CHECK_INT(fetch(MTP_OP_GET_OBJECT_HANDLES, MTP_STORAGE_ID, 0, MTP_HANDLE_ROOT_ALL, 3, 100),
              MTP_RC_OK);
    CHECK_INT(le32(g_out), 4);
    CHECK_INT(cmd(MTP_OP_GET_NUM_OBJECTS, MTP_STORAGE_ID, 0, MTP_HANDLE_ROOT_ALL, 3),
              MTP_PHASE_RESPONSE);
    unsigned np;
    CHECK_INT(mtp_resp_params(&g_m, &np)[0], 4);

    uint32_t hello = list_root_handle("hello.txt");
    CHECK(hello != 0);
    CHECK(list_root_handle("caf\xC3\xA9.txt") != 0);
    CHECK(list_root_handle("\xE6\x97\xA5\xE6\x9C\xAC.txt") != 0);

    CHECK_INT(fetch(MTP_OP_GET_OBJECT_INFO, hello, 0, 0, 1, 512), MTP_RC_OK);
    CHECK_INT(le32(g_out), MTP_STORAGE_ID);
    CHECK_INT(le32(g_out + 8), 5);
    CHECK_INT(le32(g_out + 42), 0);
    char name[MTP_NAME_MAX + 1];
    int off = 52 + mtp_str_get(g_out + 52, g_out_n - 52, name, sizeof name);
    char date[32];
    CHECK(mtp_str_get(g_out + off, g_out_n - (size_t)off, date, sizeof date) > 0);
    CHECK_STR(date, "20231114T221320");

    uint32_t music = list_root_handle("music");
    CHECK(music != 0);
    CHECK_INT(fetch(MTP_OP_GET_OBJECT_INFO, music, 0, 0, 1, 512), MTP_RC_OK);
    CHECK_INT(g_out[4] | (g_out[5] << 8), MTP_FMT_ASSOCIATION);
    CHECK_INT(fetch(MTP_OP_GET_OBJECT_HANDLES, MTP_STORAGE_ID, 0, music, 3, 100), MTP_RC_OK);
    CHECK_INT(le32(g_out), 1);
    CHECK_INT(fetch(MTP_OP_GET_OBJECT_HANDLES, MTP_STORAGE_ID, 0, hello, 3, 100),
              MTP_RC_INVALID_PARENT);
    CHECK_INT(fetch(MTP_OP_GET_OBJECT_HANDLES, MTP_STORAGE_ID, 0, 999, 3, 100),
              MTP_RC_INVALID_OBJECT_HANDLE);
    CHECK_INT(fetch(MTP_OP_GET_OBJECT_HANDLES, 5, 0, 0, 3, 100), MTP_RC_INVALID_STORAGE_ID);
}

static void test_get_object_and_partial(void)
{
    setup(16);
    uint8_t blob[3000];
    for (size_t i = 0; i < sizeof blob; i++) blob[i] = (uint8_t)(i * 7);
    node_set(&g_fake, "/sd/blob.bin", blob, sizeof blob);
    open_session();
    uint32_t h = list_root_handle("blob.bin");
    CHECK(h != 0);

    CHECK_INT(cmd(MTP_OP_GET_OBJECT, h, 0, 0, 1), MTP_PHASE_DATA_OUT);
    CHECK_INT(mtp_out_length(&g_m), sizeof blob);
    mtp_out_end(&g_m);
    CHECK_INT(fetch(MTP_OP_GET_OBJECT, h, 0, 0, 1, 64), MTP_RC_OK);
    CHECK_INT(g_out_n, sizeof blob);
    CHECK(memcmp(g_out, blob, sizeof blob) == 0);
    CHECK_INT(g_fake.open_fds, 0);

    CHECK_INT(fetch(MTP_OP_GET_PARTIAL_OBJECT, h, 100, 500, 3, 128), MTP_RC_OK);
    CHECK_INT(g_out_n, 500);
    CHECK(memcmp(g_out, blob + 100, 500) == 0);
    unsigned np;
    CHECK_INT(mtp_resp_params(&g_m, &np)[0], 500);
    CHECK_INT(np, 1);

    CHECK_INT(fetch(MTP_OP_GET_PARTIAL_OBJECT, h, 2900, 500, 3, 128), MTP_RC_OK);
    CHECK_INT(g_out_n, 100);
    CHECK(memcmp(g_out, blob + 2900, 100) == 0);
    CHECK_INT(fetch(MTP_OP_GET_PARTIAL_OBJECT, h, 3001, 1, 3, 128), MTP_RC_INVALID_PARAMETER);
    CHECK_INT(fetch(MTP_OP_GET_PARTIAL_OBJECT, h, 3000, 0, 3, 128), MTP_RC_OK);
    CHECK_INT(g_out_n, 0);
    CHECK_INT(g_fake.open_fds, 0);
}

static void test_create_file_with_non_ascii_name(void)
{
    setup(16);
    open_session();
    uint16_t rc;
    uint32_t h = send_info(MTP_HANDLE_ROOT_ALL, MTP_FMT_UNDEFINED, 10, "caf\xC3\xA9 \xE6\x97\xA5.txt", &rc);
    CHECK_INT(rc, MTP_RC_OK);
    CHECK(h != 0);
    CHECK_INT(cmd(MTP_OP_SEND_OBJECT, 0, 0, 0, 0), MTP_PHASE_DATA_IN);
    CHECK_INT(mtp_in_write(&g_m, "01234", 5), 0);
    CHECK_INT(mtp_in_write(&g_m, "56789", 5), 0);
    mtp_in_end(&g_m, true);
    CHECK_INT(mtp_resp_code(&g_m), MTP_RC_OK);

    node_t *n = node_find(&g_fake, "/sd/caf\xC3\xA9 \xE6\x97\xA5.txt");
    CHECK(n != NULL);
    if (n) {
        CHECK_INT(n->size, 10);
        CHECK(memcmp(n->data, "0123456789", 10) == 0);
    }
    CHECK_INT(g_fake.open_fds, 0);
    CHECK(list_root_handle("caf\xC3\xA9 \xE6\x97\xA5.txt") == h);

    CHECK_INT(cmd(MTP_OP_SEND_OBJECT, 0, 0, 0, 0), MTP_PHASE_RESPONSE);
    CHECK_INT(mtp_resp_code(&g_m), MTP_RC_NO_VALID_OBJECT_INFO);
}

static void test_create_in_a_directory_and_empty_file(void)
{
    setup(16);
    open_session();
    uint16_t rc;
    uint32_t dir = send_info(MTP_HANDLE_ROOT_ALL, MTP_FMT_ASSOCIATION, 0, "docs", &rc);
    CHECK_INT(rc, MTP_RC_OK);
    CHECK(node_find(&g_fake, "/sd/docs") && node_find(&g_fake, "/sd/docs")->is_dir);
    uint32_t h = send_info(dir, MTP_FMT_UNDEFINED, 0, "empty.txt", &rc);
    CHECK_INT(rc, MTP_RC_OK);
    CHECK(h != 0);
    CHECK_INT(cmd(MTP_OP_SEND_OBJECT, 0, 0, 0, 0), MTP_PHASE_DATA_IN);
    mtp_in_end(&g_m, true);
    CHECK_INT(mtp_resp_code(&g_m), MTP_RC_OK);
    node_t *n = node_find(&g_fake, "/sd/docs/empty.txt");
    CHECK(n != NULL);
    if (n) CHECK_INT(n->size, 0);

    uint32_t again = send_info(MTP_HANDLE_ROOT_ALL, MTP_FMT_ASSOCIATION, 0, "docs", &rc);
    CHECK_INT(rc, MTP_RC_OK);
    CHECK_INT(again, dir);
}

static void test_hostile_names_are_refused(void)
{
    setup(16);
    open_session();
    const char *bad[] = { "../escape", "a/b", "..", ".", "a\\b", "tab\tname", "" };
    for (size_t i = 0; i < sizeof bad / sizeof bad[0]; i++) {
        uint16_t rc;
        send_info(MTP_HANDLE_ROOT_ALL, MTP_FMT_UNDEFINED, 1, bad[i], &rc);
        CHECK_INT(rc, MTP_RC_NO_VALID_OBJECT_INFO);
    }
    uint16_t rc;
    send_info(777, MTP_FMT_UNDEFINED, 1, "ok.txt", &rc);
    CHECK_INT(rc, MTP_RC_INVALID_PARENT);
    for (int i = 0; i < FAKE_NODES; i++) CHECK(!g_fake.nodes[i].used);
}

static void test_delete_file_and_tree(void)
{
    setup(16);
    node_set(&g_fake, "/sd/a.txt", "a", 1);
    node_add(&g_fake, "/sd/d", true);
    node_add(&g_fake, "/sd/d/sub", true);
    node_set(&g_fake, "/sd/d/sub/deep.txt", "deep", 4);
    node_set(&g_fake, "/sd/d/x.txt", "x", 1);
    open_session();

    uint32_t a = list_root_handle("a.txt");
    uint32_t d = list_root_handle("d");
    CHECK(a && d);
    CHECK_INT(cmd(MTP_OP_DELETE_OBJECT, a, 0, 0, 1), MTP_PHASE_RESPONSE);
    CHECK_INT(mtp_resp_code(&g_m), MTP_RC_OK);
    CHECK(node_find(&g_fake, "/sd/a.txt") == NULL);
    CHECK_INT(fetch(MTP_OP_GET_OBJECT_INFO, a, 0, 0, 1, 64), MTP_RC_INVALID_OBJECT_HANDLE);

    CHECK_INT(cmd(MTP_OP_DELETE_OBJECT, d, 0, 0, 1), MTP_PHASE_RESPONSE);
    CHECK_INT(mtp_resp_code(&g_m), MTP_RC_OK);
    for (int i = 0; i < FAKE_NODES; i++) CHECK(!g_fake.nodes[i].used);
    CHECK_INT(cmd(MTP_OP_DELETE_OBJECT, MTP_HANDLE_ROOT_ALL, 0, 0, 1), MTP_PHASE_RESPONSE);
    CHECK_INT(mtp_resp_code(&g_m), MTP_RC_PARAM_NOT_SUPPORTED);
}

static void test_delete_deepest_tree_without_recursion(void)
{
    setup(16);
    char path[MTP_PATH_MAX] = "/sd/d";
    node_add(&g_fake, path, true);
    node_set(&g_fake, "/sd/d/f.txt", "f", 1);
    for (int i = 1; i < MTP_MAX_DEPTH; i++) {
        size_t n = strlen(path);
        snprintf(path + n, sizeof path - n, "/l%d", i);
        node_add(&g_fake, path, true);
        n = strlen(path);
        snprintf(path + n, sizeof path - n, "/f.txt");
        node_set(&g_fake, path, "f", 1);
        path[n] = '\0';
    }
    open_session();
    uint32_t d = list_root_handle("d");
    CHECK(d != 0);
    CHECK_INT(cmd(MTP_OP_DELETE_OBJECT, d, 0, 0, 1), MTP_PHASE_RESPONSE);
    CHECK_INT(mtp_resp_code(&g_m), MTP_RC_OK);
    for (int i = 0; i < FAKE_NODES; i++) CHECK(!g_fake.nodes[i].used);

    setup(16);
    strcpy(path, "/sd/d");
    node_add(&g_fake, path, true);
    for (int i = 1; i <= MTP_MAX_DEPTH + 1; i++) {
        size_t n = strlen(path);
        snprintf(path + n, sizeof path - n, "/l%d", i);
        node_add(&g_fake, path, true);
    }
    open_session();
    d = list_root_handle("d");
    CHECK(d != 0);
    CHECK_INT(cmd(MTP_OP_DELETE_OBJECT, d, 0, 0, 1), MTP_PHASE_RESPONSE);
    CHECK(mtp_resp_code(&g_m) != MTP_RC_OK);
    CHECK(node_find(&g_fake, "/sd/d") != NULL);
}

static void test_usb_serial_is_per_board(void)
{
    const uint8_t a[6] = { 0xDC, 0xDA, 0x0C, 0x12, 0x34, 0x56 };
    const uint8_t b[6] = { 0xDC, 0xDA, 0x0C, 0x12, 0x34, 0x57 };
    char sa[MTP_USB_SERIAL_SIZE], sb[MTP_USB_SERIAL_SIZE];
    mtp_usb_serial_from_mac(a, sa);
    mtp_usb_serial_from_mac(b, sb);
    CHECK_STR(sa, "DCDA0C123456");
    CHECK(strcmp(sa, sb) != 0);
    CHECK(strcmp(sa, MTP_USB_SERIAL) != 0);
}

static void test_device_info_reports_the_set_serial(void)
{
    setup(16);
    mtp_set_serial(&g_m, "DCDA0C123456");
    CHECK_INT(fetch(MTP_OP_GET_DEVICE_INFO, 0, 0, 0, 0, 64), MTP_RC_OK);
    const uint8_t *p = g_out;
    const uint8_t *end = p + g_out_n;
    const char want[] = "DCDA0C123456";
    int found = 0;
    for (; p + 2 * (sizeof want) <= end; p++) {
        int ok = 1;
        for (size_t i = 0; i < sizeof want; i++)
            if (p[2 * i] != (uint8_t)want[i] || p[2 * i + 1] != 0) { ok = 0; break; }
        if (ok) { found = 1; break; }
    }
    CHECK(found);
}

static void test_rx_abandoned_is_a_command_in_the_first_packet(void)
{
    uint8_t cmdp[12] = { 12, 0, 0, 0, 1, 0, 0x02, 0x10, 1, 0, 0, 0 };
    uint8_t datp[12] = { 12, 0, 0, 0, 2, 0, 0x0C, 0x10, 1, 0, 0, 0 };
    CHECK(mtp_rx_abandoned(true, cmdp, sizeof cmdp));
    CHECK(!mtp_rx_abandoned(false, cmdp, sizeof cmdp));
    CHECK(!mtp_rx_abandoned(true, datp, sizeof datp));
    CHECK(!mtp_rx_abandoned(true, cmdp, 8));
}

static void test_rx_zlp_follows_a_whole_packet_container(void)
{
    CHECK(mtp_rx_expects_zlp(false, 6656, 64));
    CHECK(mtp_rx_expects_zlp(false, 64, 64));
    CHECK(!mtp_rx_expects_zlp(false, 6655, 64));
    CHECK(!mtp_rx_expects_zlp(false, 12, 64));
    CHECK(!mtp_rx_expects_zlp(true, 0xFFFFFFFFu, 64));
    CHECK(!mtp_rx_expects_zlp(false, 0, 64));
}

static void test_rx_end_is_a_short_transfer(void)
{
    CHECK(!mtp_rx_done(true, 0, 512, 512));
    CHECK(mtp_rx_done(true, 0, 0, 512));
    CHECK(mtp_rx_done(true, 0, 100, 512));
    CHECK(mtp_rx_done(true, 0, 64, 512));
    CHECK(mtp_rx_done(true, 0, 511, 512));
    CHECK(!mtp_rx_done(false, 10, 0, 512));
    CHECK(mtp_rx_done(false, 0, 512, 512));
}

static void test_interleaved_board_write_and_host_send_object(void)
{
    setup(16);
    open_session();
    uint16_t rc;
    send_info(MTP_HANDLE_ROOT_ALL, MTP_FMT_UNDEFINED, 8, "from_pc.bin", &rc);
    CHECK_INT(rc, MTP_RC_OK);
    CHECK_INT(cmd(MTP_OP_SEND_OBJECT, 0, 0, 0, 0), MTP_PHASE_DATA_IN);

    CHECK_INT(mtp_in_write(&g_m, "AAAA", 4), 0);

    int fd = f_open(&g_fake, "/sd/from_board.log", MTP_O_WRITE);
    CHECK(fd >= 0);
    CHECK_INT(f_pwrite(&g_fake, fd, 0, "board-", 6), 6);
    CHECK_INT(mtp_in_write(&g_m, "BB", 2), 0);
    CHECK_INT(f_pwrite(&g_fake, fd, 6, "line", 4), 4);
    f_close(&g_fake, fd);
    CHECK_INT(mtp_in_write(&g_m, "CC", 2), 0);
    mtp_in_end(&g_m, true);
    CHECK_INT(mtp_resp_code(&g_m), MTP_RC_OK);

    node_t *pc = node_find(&g_fake, "/sd/from_pc.bin");
    node_t *bd = node_find(&g_fake, "/sd/from_board.log");
    CHECK(pc && bd);
    if (pc && bd) {
        CHECK_INT(pc->size, 8);
        CHECK(memcmp(pc->data, "AAAABBCC", 8) == 0);
        CHECK_INT(bd->size, 10);
        CHECK(memcmp(bd->data, "board-line", 10) == 0);
    }
    CHECK(list_root_handle("from_board.log") != 0);
    CHECK(list_root_handle("from_pc.bin") != 0);
}

static void test_board_side_changes_reach_the_next_listing(void)
{
    setup(16);
    node_set(&g_fake, "/sd/old.txt", "o", 1);
    open_session();
    uint32_t old = list_root_handle("old.txt");
    CHECK(old != 0);

    node_free(node_find(&g_fake, "/sd/old.txt"));
    node_set(&g_fake, "/sd/new.txt", "n", 1);
    CHECK_INT(fetch(MTP_OP_GET_OBJECT_INFO, old, 0, 0, 1, 64), MTP_RC_INVALID_OBJECT_HANDLE);
    CHECK(list_root_handle("new.txt") != 0);
    CHECK(list_root_handle("old.txt") == 0);
    CHECK_INT(fetch(MTP_OP_GET_OBJECT_HANDLES, MTP_STORAGE_ID, 0, MTP_HANDLE_ROOT_ALL, 3, 64),
              MTP_RC_OK);
    CHECK_INT(le32(g_out), 1);
}

static void test_aborted_upload_leaves_no_file(void)
{
    setup(16);
    open_session();
    uint16_t rc;
    send_info(MTP_HANDLE_ROOT_ALL, MTP_FMT_UNDEFINED, 100, "partial.bin", &rc);
    CHECK_INT(cmd(MTP_OP_SEND_OBJECT, 0, 0, 0, 0), MTP_PHASE_DATA_IN);
    CHECK_INT(mtp_in_write(&g_m, "xyz", 3), 0);
    mtp_in_end(&g_m, false);
    CHECK_INT(mtp_resp_code(&g_m), MTP_RC_INCOMPLETE_TRANSFER);
    CHECK(node_find(&g_fake, "/sd/partial.bin") == NULL);
    CHECK_INT(g_fake.open_fds, 0);
}

static void test_small_table_never_overflows(void)
{
    setup(8);
    char path[64];
    for (int i = 0; i < 20; i++) {
        snprintf(path, sizeof path, "/sd/f%02d.txt", i);
        node_set(&g_fake, path, "z", 1);
    }
    open_session();
    CHECK_INT(fetch(MTP_OP_GET_OBJECT_HANDLES, MTP_STORAGE_ID, 0, MTP_HANDLE_ROOT_ALL, 3, 64),
              MTP_RC_OK);
    CHECK_INT(le32(g_out), 8);
    uint32_t first[8];
    for (int i = 0; i < 8; i++) first[i] = le32(g_out + 4 + 4 * i);

    node_add(&g_fake, "/sd/dir", true);
    node_set(&g_fake, "/sd/dir/inner.txt", "i", 1);
    uint16_t rc;
    send_info(MTP_HANDLE_ROOT_ALL, MTP_FMT_UNDEFINED, 1, "up.bin", &rc);
    CHECK_INT(rc, MTP_RC_STORE_FULL);
    CHECK_INT(fetch(MTP_OP_GET_OBJECT_HANDLES, MTP_STORAGE_ID, 0, MTP_HANDLE_ROOT_ALL, 3, 64),
              MTP_RC_OK);
    CHECK_INT(le32(g_out), 8);
    for (int i = 0; i < 8; i++) CHECK_INT(fetch(MTP_OP_GET_OBJECT_INFO, first[i], 0, 0, 1, 512), MTP_RC_OK);
}

static void test_close_session_and_reset_forget_handles(void)
{
    setup(16);
    node_set(&g_fake, "/sd/a.txt", "a", 1);
    open_session();
    uint32_t a = list_root_handle("a.txt");
    CHECK(a != 0);
    CHECK_INT(cmd(MTP_OP_GET_OBJECT, a, 0, 0, 1), MTP_PHASE_DATA_OUT);
    CHECK_INT(g_fake.open_fds, 1);
    mtp_reset(&g_m);
    CHECK_INT(g_fake.open_fds, 0);
    CHECK(!g_idx.is_open);
    CHECK_INT(cmd(MTP_OP_GET_STORAGE_IDS, 0, 0, 0, 0), MTP_PHASE_RESPONSE);
    CHECK_INT(mtp_resp_code(&g_m), MTP_RC_SESSION_NOT_OPEN);
    open_session();
    CHECK_INT(fetch(MTP_OP_GET_OBJECT_INFO, a, 0, 0, 1, 64), MTP_RC_INVALID_OBJECT_HANDLE);
    uint32_t again = list_root_handle("a.txt");
    CHECK(again > a);
    CHECK_INT(fetch(MTP_OP_GET_OBJECT_INFO, a, 0, 0, 1, 64), MTP_RC_INVALID_OBJECT_HANDLE);

    CHECK_INT(cmd(MTP_OP_CLOSE_SESSION, 0, 0, 0, 0), MTP_PHASE_RESPONSE);
    CHECK(!g_idx.is_open);
    open_session();
    CHECK_INT(fetch(MTP_OP_GET_OBJECT_INFO, again, 0, 0, 1, 64), MTP_RC_INVALID_OBJECT_HANDLE);
    CHECK(list_root_handle("a.txt") > again);
}

static bool g_admin_busy;
static int  g_admin_probes;

static bool fake_admin_busy(void *ctx)
{
    (void)ctx;
    g_admin_probes++;
    return g_admin_busy;
}

static void test_session_accessor_follows_the_session(void)
{
    setup(16);
    CHECK(!mtp_session_open(&g_m));
    open_session();
    CHECK(mtp_session_open(&g_m));
    CHECK_INT(cmd(MTP_OP_CLOSE_SESSION, 0, 0, 0, 0), MTP_PHASE_RESPONSE);
    CHECK(!mtp_session_open(&g_m));
    open_session();
    CHECK(mtp_session_open(&g_m));
    mtp_reset(&g_m);
    CHECK(!mtp_session_open(&g_m));
}

static int g_hook_open;
static int g_hook_close;

static void fake_session_hook(void *ctx, bool open)
{
    (void)ctx;
    if (open) g_hook_open++;
    else g_hook_close++;
}

/* ADR 067: the kernel holds a CPU wake lock for exactly the length of a session. */
static void test_session_hook_tells_the_lock_holder_each_edge_once(void)
{
    setup(16);
    mtp_set_session_hook(&g_m, fake_session_hook, NULL);
    g_hook_open = g_hook_close = 0;

    open_session();
    CHECK_INT(g_hook_open, 1);
    CHECK_INT(g_hook_close, 0);
    CHECK_INT(cmd(MTP_OP_OPEN_SESSION, 1, 0, 0, 1), MTP_PHASE_RESPONSE);
    CHECK_INT(mtp_resp_code(&g_m), MTP_RC_SESSION_ALREADY_OPEN);
    CHECK_INT(g_hook_open, 1);

    CHECK_INT(cmd(MTP_OP_CLOSE_SESSION, 0, 0, 0, 0), MTP_PHASE_RESPONSE);
    CHECK_INT(g_hook_close, 1);
    CHECK_INT(cmd(MTP_OP_CLOSE_SESSION, 0, 0, 0, 0), MTP_PHASE_RESPONSE);
    CHECK_INT(g_hook_close, 1);

    open_session();
    CHECK_INT(g_hook_open, 2);
    mtp_reset(&g_m);
    CHECK_INT(g_hook_close, 2);
    mtp_reset(&g_m);
    CHECK_INT(g_hook_close, 2);

    g_admin_busy = true;
    mtp_set_admin_busy(&g_m, fake_admin_busy, NULL);
    CHECK_INT(cmd(MTP_OP_OPEN_SESSION, 1, 0, 0, 1), MTP_PHASE_RESPONSE);
    CHECK_INT(mtp_resp_code(&g_m), MTP_RC_DEVICE_BUSY);
    CHECK_INT(g_hook_open, 2);
    g_admin_busy = false;
}

static void test_open_session_is_busy_while_the_card_is_administered(void)
{
    setup(16);
    node_set(&g_fake, "/sd/a.txt", "a", 1);
    mtp_set_admin_busy(&g_m, fake_admin_busy, NULL);
    g_admin_busy = true;
    g_admin_probes = 0;
    CHECK_INT(cmd(MTP_OP_OPEN_SESSION, 1, 0, 0, 1), MTP_PHASE_RESPONSE);
    CHECK_INT(mtp_resp_code(&g_m), MTP_RC_DEVICE_BUSY);
    CHECK_INT(mtp_resp_code(&g_m), 0x2019);
    CHECK_INT(g_admin_probes, 1);
    CHECK(!mtp_session_open(&g_m));

    CHECK_INT(cmd(MTP_OP_GET_STORAGE_IDS, 0, 0, 0, 0), MTP_PHASE_RESPONSE);
    CHECK_INT(mtp_resp_code(&g_m), MTP_RC_SESSION_NOT_OPEN);
    CHECK_INT(fetch(MTP_OP_GET_OBJECT_HANDLES, MTP_STORAGE_ID, 0, MTP_HANDLE_ROOT_ALL, 3, 64),
              MTP_RC_SESSION_NOT_OPEN);
    CHECK_INT(g_fake.open_fds, 0);
    CHECK_INT(g_fake.calls, 0);

    g_admin_busy = false;
    open_session();
    CHECK(mtp_session_open(&g_m));
    CHECK_INT(g_admin_probes, 2);
}

/* ----- MTP-02 -------------------------------------------------------------- */

typedef struct {
    uint32_t h;
    uint32_t parent;
    bool     dir;
    char     name[MTP_NAME_MAX + 1];
} ent_t;

static ent_t  g_ent[1600];
static size_t g_nent;

static void enumerate_dir(uint32_t dir)
{
    uint32_t hs[260];
    uint32_t dirs[260];
    uint32_t raw = dir ? dir : MTP_HANDLE_ROOT_ALL;

    CHECK_INT(fetch(MTP_OP_GET_OBJECT_HANDLES, MTP_STORAGE_ID, 0, raw, 3, 512), MTP_RC_OK);
    uint32_t n = le32(g_out);
    CHECK(n <= 256);
    for (uint32_t i = 0; i < n && i < 256; i++) hs[i] = le32(g_out + 4 + 4 * i);
    CHECK_INT(fetch(MTP_OP_GET_OBJECT_HANDLES, MTP_STORAGE_ID, MTP_FMT_ASSOCIATION, raw, 3, 512),
              MTP_RC_OK);
    uint32_t nd = le32(g_out);
    CHECK(nd <= 256);
    for (uint32_t i = 0; i < nd && i < 256; i++) dirs[i] = le32(g_out + 4 + 4 * i);

    size_t first = g_nent;
    for (uint32_t i = 0; i < n && i < 256 && g_nent < sizeof g_ent / sizeof g_ent[0]; i++) {
        ent_t *e = &g_ent[g_nent++];
        e->h = hs[i];
        e->parent = dir;
        e->dir = false;
        e->name[0] = '\0';
        for (uint32_t k = 0; k < nd && k < 256; k++)
            if (dirs[k] == hs[i]) e->dir = true;
    }
    size_t last = g_nent;
    for (size_t i = first; i < last; i++)
        if (g_ent[i].dir) enumerate_dir(g_ent[i].h);
}

static void enumerate_all(void)
{
    g_nent = 0;
    enumerate_dir(0);
}

static void info_name_parent(uint32_t h, char *name, uint32_t *parent)
{
    CHECK_INT(fetch(MTP_OP_GET_OBJECT_INFO, h, 0, 0, 1, 512), MTP_RC_OK);
    CHECK(mtp_str_get(g_out + 52, g_out_n - 52, name, MTP_NAME_MAX + 1) > 0);
    *parent = le32(g_out + 38);
}

static bool ent_path(const ent_t *table, size_t n, uint32_t h, char *out, size_t cap)
{
    const ent_t *chain[MTP_MAX_DEPTH + 2];
    int depth = 0;
    while (h) {
        const ent_t *e = NULL;
        for (size_t i = 0; i < n; i++)
            if (table[i].h == h) e = &table[i];
        if (!e || depth >= MTP_MAX_DEPTH) return false;
        chain[depth++] = e;
        h = e->parent;
    }
    size_t len = 0;
    out[0] = '\0';
    for (int i = depth - 1; i >= 0; i--) {
        int w = snprintf(out + len, cap - len, "/%s", chain[i]->name);
        if (w < 0) return false;
        len += (size_t)w;
    }
    return true;
}

#define TREE_THEMES 8
#define TREE_SIZES  4
#define TREE_FILES  40

static size_t build_tree(void)
{
    size_t count = 0;
    char path[MTP_PATH_MAX];
    for (int t = 0; t < TREE_THEMES; t++) {
        snprintf(path, sizeof path, "/sd/t%d", t);
        node_add(&g_fake, path, true);
        count++;
        for (int z = 0; z < TREE_SIZES; z++) {
            snprintf(path, sizeof path, "/sd/t%d/s%d", t, z);
            node_add(&g_fake, path, true);
            count++;
            for (int f = 0; f < TREE_FILES; f++) {
                snprintf(path, sizeof path, "/sd/t%d/s%d/icon%02d.dr", t, z, f);
                node_set(&g_fake, path, path, strlen(path));
                count++;
            }
        }
    }
    node_set(&g_fake, "/sd/board.info", "board-info-bytes", 16);
    return count + 1;
}

static void test_handles_stable_after_full_enumeration(void)
{
    setup(MTP_IDX_MAX_SLOTS);
    size_t total = build_tree();
    CHECK(total >= 1200);
    open_session();

    enumerate_all();
    CHECK_INT(g_nent, total);
    static ent_t first[1600];
    size_t nfirst = g_nent;
    memcpy(first, g_ent, nfirst * sizeof first[0]);

    for (size_t i = 0; i < nfirst; i++) {
        char name[MTP_NAME_MAX + 1];
        uint32_t parent;
        info_name_parent(first[i].h, name, &parent);
        CHECK_INT(parent, first[i].parent);
        strcpy(first[i].name, name);
        CHECK_INT(g_out[4] | (g_out[5] << 8),
                  first[i].dir ? MTP_FMT_ASSOCIATION : MTP_FMT_UNDEFINED);
    }
    size_t found = 0;
    for (size_t i = 0; i < nfirst; i++) {
        char path[MTP_PATH_MAX] = "/sd";
        CHECK(ent_path(first, nfirst, first[i].h, path + 3, sizeof path - 3));
        node_t *n = node_find(&g_fake, path);
        CHECK(n != NULL);
        if (n) found++;
    }
    CHECK_INT(found, total);

    uint32_t board = 0;
    for (size_t i = 0; i < nfirst; i++)
        if (first[i].parent == 0 && strcmp(first[i].name, "board.info") == 0) board = first[i].h;
    CHECK(board != 0);
    CHECK_INT(fetch(MTP_OP_GET_OBJECT, board, 0, 0, 1, 64), MTP_RC_OK);
    CHECK_INT(g_out_n, 16);
    CHECK(memcmp(g_out, "board-info-bytes", 16) == 0);

    enumerate_all();
    CHECK_INT(g_nent, nfirst);
    for (size_t i = 0; i < g_nent; i++) {
        const ent_t *was = NULL;
        for (size_t k = 0; k < nfirst; k++)
            if (first[k].h == g_ent[i].h) was = &first[k];
        CHECK(was != NULL);
        if (was) CHECK_INT(was->parent, g_ent[i].parent);
    }
    fake_reset();
}

static void test_board_delete_create_between_refreshes(void)
{
    setup(256);
    node_set(&g_fake, "/sd/keep.txt", "k", 1);
    node_set(&g_fake, "/sd/file.txt", "f", 1);
    node_add(&g_fake, "/sd/dirA", true);
    node_set(&g_fake, "/sd/dirA/a1.txt", "1", 1);
    node_add(&g_fake, "/sd/dirA/sub", true);
    node_set(&g_fake, "/sd/dirA/sub/s1.txt", "s", 1);
    open_session();
    enumerate_all();
    CHECK_INT(g_nent, 6);

    uint32_t file = 0, dir = 0, a1 = 0, sub = 0, s1 = 0, keep = 0, maxh = 0;
    for (size_t i = 0; i < g_nent; i++) {
        char name[MTP_NAME_MAX + 1];
        uint32_t parent;
        info_name_parent(g_ent[i].h, name, &parent);
        if (g_ent[i].h > maxh) maxh = g_ent[i].h;
        if (!strcmp(name, "file.txt")) file = g_ent[i].h;
        if (!strcmp(name, "dirA")) dir = g_ent[i].h;
        if (!strcmp(name, "a1.txt")) a1 = g_ent[i].h;
        if (!strcmp(name, "sub")) sub = g_ent[i].h;
        if (!strcmp(name, "s1.txt")) s1 = g_ent[i].h;
        if (!strcmp(name, "keep.txt")) keep = g_ent[i].h;
    }
    CHECK(file && dir && a1 && sub && s1 && keep);

    node_free(node_find(&g_fake, "/sd/file.txt"));
    node_free(node_find(&g_fake, "/sd/dirA/sub/s1.txt"));
    node_free(node_find(&g_fake, "/sd/dirA/sub"));
    node_free(node_find(&g_fake, "/sd/dirA/a1.txt"));
    node_free(node_find(&g_fake, "/sd/dirA"));

    for (int pass = 0; pass < 2; pass++) {
        const uint32_t gone[] = { file, dir, a1, sub, s1 };
        for (size_t i = 0; i < sizeof gone / sizeof gone[0]; i++) {
            CHECK_INT(fetch(MTP_OP_GET_OBJECT_INFO, gone[i], 0, 0, 1, 64),
                      MTP_RC_INVALID_OBJECT_HANDLE);
            CHECK_INT(fetch(MTP_OP_GET_OBJECT, gone[i], 0, 0, 1, 64),
                      MTP_RC_INVALID_OBJECT_HANDLE);
        }
        CHECK_INT(fetch(MTP_OP_GET_OBJECT_HANDLES, MTP_STORAGE_ID, 0, MTP_HANDLE_ROOT_ALL, 3, 64),
                  MTP_RC_OK);
        CHECK_INT(le32(g_out), 1);
        CHECK_INT(le32(g_out + 4), keep);
    }

    node_set(&g_fake, "/sd/new.txt", "n", 1);
    node_set(&g_fake, "/sd/file.txt", "again", 5);
    node_add(&g_fake, "/sd/dirA", true);
    node_set(&g_fake, "/sd/dirA/a1.txt", "1", 1);
    CHECK_INT(fetch(MTP_OP_GET_OBJECT_HANDLES, MTP_STORAGE_ID, 0, MTP_HANDLE_ROOT_ALL, 3, 64),
              MTP_RC_OK);
    CHECK_INT(le32(g_out), 4);
    for (int i = 0; i < 4; i++) {
        uint32_t h = le32(g_out + 4 + 4 * i);
        if (h != keep) CHECK(h > maxh);
        CHECK(h != file && h != dir);
    }
    CHECK_INT(fetch(MTP_OP_GET_OBJECT_INFO, file, 0, 0, 1, 64), MTP_RC_INVALID_OBJECT_HANDLE);
    CHECK_INT(fetch(MTP_OP_GET_OBJECT_INFO, a1, 0, 0, 1, 64), MTP_RC_INVALID_OBJECT_HANDLE);
}

#define LEDGER 3000

typedef struct {
    uint32_t parent;
    char     name[MTP_NAME_MAX + 1];
    bool     used;
} ledger_t;

static ledger_t g_ledger[LEDGER];
static uint32_t g_ledger_max;

static void ledger_check_live(uint32_t dirh, uint32_t raw)
{
    CHECK_INT(fetch(MTP_OP_GET_OBJECT_HANDLES, MTP_STORAGE_ID, 0, raw, 3, 512), MTP_RC_OK);
    uint32_t n = le32(g_out);
    uint32_t hs[260];
    for (uint32_t i = 0; i < n && i < 256; i++) hs[i] = le32(g_out + 4 + 4 * i);
    for (uint32_t i = 0; i < n && i < 256; i++) {
        char name[MTP_NAME_MAX + 1];
        uint32_t parent;
        info_name_parent(hs[i], name, &parent);
        CHECK(hs[i] < LEDGER);
        if (hs[i] >= LEDGER) return;
        CHECK_INT(parent, dirh);
        ledger_t *l = &g_ledger[hs[i]];
        if (l->used) {
            CHECK_INT(l->parent, parent);
            CHECK_STR(l->name, name);
        } else {
            l->used = true;
            l->parent = parent;
            strcpy(l->name, name);
        }
        if (hs[i] > g_ledger_max) g_ledger_max = hs[i];
    }
}

static void ledger_audit(void)
{
    for (uint32_t h = 1; h <= g_ledger_max; h++) {
        if (!g_ledger[h].used) continue;
        uint16_t rc = fetch(MTP_OP_GET_OBJECT_INFO, h, 0, 0, 1, 512);
        if (rc == MTP_RC_OK) {
            char name[MTP_NAME_MAX + 1];
            CHECK(mtp_str_get(g_out + 52, g_out_n - 52, name, sizeof name) > 0);
            CHECK_STR(name, g_ledger[h].name);
            CHECK_INT(le32(g_out + 38), g_ledger[h].parent);
        } else {
            CHECK_INT(rc, MTP_RC_INVALID_OBJECT_HANDLE);
        }
    }
}

static uint32_t g_lcg = 12345;

static uint32_t rnd(uint32_t n)
{
    g_lcg = g_lcg * 1103515245u + 12345u;
    return (g_lcg >> 16) % n;
}

static void test_handles_never_reused(void)
{
    setup(MTP_IDX_MAX_SLOTS);
    memset(g_ledger, 0, sizeof g_ledger);
    g_ledger_max = 0;
    node_add(&g_fake, "/sd/d", true);
    open_session();
    ledger_check_live(0, MTP_HANDLE_ROOT_ALL);
    uint32_t dirh = 0;
    for (uint32_t h = 1; h <= g_ledger_max; h++)
        if (g_ledger[h].used && !strcmp(g_ledger[h].name, "d")) dirh = h;
    CHECK(dirh != 0);

    uint32_t host_made[64];
    int nhost = 0;
    for (int step = 0; step < 40000 && g_ledger_max < 2100; step++) {
        char path[64];
        int k = (int)rnd(14);
        const char *where = rnd(2) ? "/sd" : "/sd/d";
        switch (rnd(8)) {
        case 0:
        case 1:
            snprintf(path, sizeof path, "%s/b%d.bin", where, k);
            node_set(&g_fake, path, "x", 1);
            break;
        case 2:
        case 3:
        case 4:
            snprintf(path, sizeof path, "%s/b%d.bin", where, k);
            if (node_find(&g_fake, path)) node_free(node_find(&g_fake, path));
            break;
        case 5: {
            uint16_t rc;
            char name[32];
            snprintf(name, sizeof name, "h%d.bin", k);
            uint32_t parent = rnd(2) ? MTP_HANDLE_ROOT_ALL : dirh;
            uint32_t h = send_info(parent, MTP_FMT_UNDEFINED, 3, name, &rc);
            if (rc == MTP_RC_OK && cmd(MTP_OP_SEND_OBJECT, 0, 0, 0, 0) == MTP_PHASE_DATA_IN) {
                CHECK_INT(mtp_in_write(&g_m, "abc", 3), 0);
                mtp_in_end(&g_m, true);
                CHECK_INT(mtp_resp_code(&g_m), MTP_RC_OK);
                if (nhost < 64) host_made[nhost++] = h;
            }
            break;
        }
        default:
            if (nhost > 0) {
                uint32_t h = host_made[rnd((uint32_t)nhost)];
                cmd(MTP_OP_DELETE_OBJECT, h, 0, 0, 1);
                uint16_t rc = mtp_resp_code(&g_m);
                CHECK(rc == MTP_RC_OK || rc == MTP_RC_INVALID_OBJECT_HANDLE);
            }
            break;
        }
        ledger_check_live(0, MTP_HANDLE_ROOT_ALL);
        ledger_check_live(dirh, dirh);
    }
    CHECK(g_ledger_max >= 2000);
    ledger_audit();

    uint32_t stale = g_ledger_max;
    CHECK_INT(cmd(MTP_OP_CLOSE_SESSION, 0, 0, 0, 0), MTP_PHASE_RESPONSE);
    open_session();
    for (uint32_t h = 1; h <= stale; h++)
        if (g_ledger[h].used) CHECK_INT(fetch(MTP_OP_GET_OBJECT_INFO, h, 0, 0, 1, 64),
                                        MTP_RC_INVALID_OBJECT_HANDLE);
    CHECK_INT(fetch(MTP_OP_GET_OBJECT_HANDLES, MTP_STORAGE_ID, 0, MTP_HANDLE_ROOT_ALL, 3, 512),
              MTP_RC_OK);
    for (uint32_t i = 0; i < le32(g_out); i++) CHECK(le32(g_out + 4 + 4 * i) > stale);

    uint32_t later = le32(g_out) ? le32(g_out + 4) : 0;
    mtp_reset(&g_m);
    open_session();
    if (later) CHECK_INT(fetch(MTP_OP_GET_OBJECT_INFO, later, 0, 0, 1, 64),
                         MTP_RC_INVALID_OBJECT_HANDLE);
    fake_reset();
}

static void test_index_capacity_is_never_reused(void)
{
    setup(10);
    char path[64];
    for (int i = 0; i < 30; i++) {
        snprintf(path, sizeof path, "/sd/c%02d.txt", i);
        node_set(&g_fake, path, "z", 1);
    }
    open_session();
    CHECK_INT(fetch(MTP_OP_GET_OBJECT_HANDLES, MTP_STORAGE_ID, 0, MTP_HANDLE_ROOT_ALL, 3, 128),
              MTP_RC_OK);
    CHECK_INT(le32(g_out), 10);
    uint32_t hs[10];
    for (int i = 0; i < 10; i++) hs[i] = le32(g_out + 4 + 4 * i);

    uint16_t rc;
    send_info(MTP_HANDLE_ROOT_ALL, MTP_FMT_UNDEFINED, 1, "extra.bin", &rc);
    CHECK_INT(rc, MTP_RC_STORE_FULL);
    for (int i = 0; i < 10; i++)
        CHECK_INT(fetch(MTP_OP_GET_OBJECT_INFO, hs[i], 0, 0, 1, 512), MTP_RC_OK);

    CHECK_INT(cmd(MTP_OP_DELETE_OBJECT, hs[0], 0, 0, 1), MTP_PHASE_RESPONSE);
    CHECK_INT(mtp_resp_code(&g_m), MTP_RC_OK);
    send_info(MTP_HANDLE_ROOT_ALL, MTP_FMT_UNDEFINED, 1, "extra.bin", &rc);
    CHECK_INT(rc, MTP_RC_STORE_FULL);
    CHECK_INT(fetch(MTP_OP_GET_OBJECT_HANDLES, MTP_STORAGE_ID, 0, MTP_HANDLE_ROOT_ALL, 3, 128),
              MTP_RC_OK);
    CHECK_INT(le32(g_out), 9);
    CHECK_INT(fetch(MTP_OP_GET_OBJECT_INFO, hs[0], 0, 0, 1, 64), MTP_RC_INVALID_OBJECT_HANDLE);
    for (int i = 1; i < 10; i++)
        CHECK_INT(fetch(MTP_OP_GET_OBJECT_INFO, hs[i], 0, 0, 1, 512), MTP_RC_OK);
    CHECK_INT(g_notice_full, 1);
}

static void test_index_storage_unavailable_falls_back(void)
{
    setup(MTP_IDX_MAX_SLOTS);
    g_idx.fail_open = true;
    char path[64];
    for (int i = 0; i < 100; i++) {
        snprintf(path, sizeof path, "/sd/u%03d.txt", i);
        node_set(&g_fake, path, "z", 1);
    }
    open_session();
    CHECK_INT(g_notice_fallback, 1);
    CHECK(g_idx_fb.is_open);

    CHECK_INT(fetch(MTP_OP_GET_OBJECT_HANDLES, MTP_STORAGE_ID, 0, MTP_HANDLE_ROOT_ALL, 3, 512),
              MTP_RC_OK);
    CHECK_INT(le32(g_out), 64);
    uint32_t hs[64];
    for (int i = 0; i < 64; i++) hs[i] = le32(g_out + 4 + 4 * i);
    uint16_t rc;
    send_info(MTP_HANDLE_ROOT_ALL, MTP_FMT_UNDEFINED, 1, "extra.bin", &rc);
    CHECK_INT(rc, MTP_RC_STORE_FULL);
    CHECK_INT(cmd(MTP_OP_DELETE_OBJECT, hs[3], 0, 0, 1), MTP_PHASE_RESPONSE);
    CHECK_INT(fetch(MTP_OP_GET_OBJECT_HANDLES, MTP_STORAGE_ID, 0, MTP_HANDLE_ROOT_ALL, 3, 512),
              MTP_RC_OK);
    CHECK_INT(le32(g_out), 63);
    for (int i = 0; i < 64; i++) {
        uint16_t want = i == 3 ? MTP_RC_INVALID_OBJECT_HANDLE : MTP_RC_OK;
        CHECK_INT(fetch(MTP_OP_GET_OBJECT_INFO, hs[i], 0, 0, 1, 512), want);
    }
    CHECK_INT(g_notice_full, 1);

    CHECK_INT(cmd(MTP_OP_CLOSE_SESSION, 0, 0, 0, 0), MTP_PHASE_RESPONSE);
    CHECK(!g_idx_fb.is_open);
    open_session();
    CHECK_INT(fetch(MTP_OP_GET_OBJECT_INFO, hs[0], 0, 0, 1, 64), MTP_RC_INVALID_OBJECT_HANDLE);
    CHECK_INT(cmd(MTP_OP_CLOSE_SESSION, 0, 0, 0, 0), MTP_PHASE_RESPONSE);

    g_idx_fb.fail_open = true;
    CHECK_INT(cmd(MTP_OP_OPEN_SESSION, 1, 0, 0, 1), MTP_PHASE_RESPONSE);
    CHECK_INT(mtp_resp_code(&g_m), MTP_RC_STORE_NOT_AVAILABLE);
    CHECK(!mtp_session_open(&g_m));
    fake_reset();
}

static void test_index_reads_are_bounded(void)
{
    setup(MTP_IDX_MAX_SLOTS);
    size_t total = build_tree();
    open_session();

    g_idx.reads = 0;
    enumerate_all();
    CHECK_INT(g_nent, total);
    CHECK(g_idx.reads <= 32L * (long)total);

    for (size_t i = 0; i < g_nent; i++) {
        long before = g_idx.reads;
        CHECK_INT(fetch(MTP_OP_GET_OBJECT_INFO, g_ent[i].h, 0, 0, 1, 512), MTP_RC_OK);
        CHECK(g_idx.reads - before <= MTP_MAX_DEPTH + 1);
    }
    fake_reset();
}

static void test_send_object_writes_are_coalesced(void)
{
    static uint8_t blob[1u << 20];
    for (size_t i = 0; i < sizeof blob; i++) blob[i] = (uint8_t)(i * 31u + (i >> 9));

    for (int variant = 0; variant < 2; variant++) {
        size_t total = variant ? sizeof blob : sizeof blob - 4321;
        setup(16);
        open_session();
        uint16_t rc;
        send_info(MTP_HANDLE_ROOT_ALL, MTP_FMT_UNDEFINED, (uint32_t)total, "big.bin", &rc);
        CHECK_INT(rc, MTP_RC_OK);
        CHECK_INT(cmd(MTP_OP_SEND_OBJECT, 0, 0, 0, 0), MTP_PHASE_DATA_IN);
        size_t off = 0, chunk = 500;
        while (off < total) {
            size_t n = total - off < chunk ? total - off : chunk;
            CHECK_INT(mtp_in_write(&g_m, blob + off, n), 0);
            off += n;
            chunk = 512;
        }
        mtp_in_end(&g_m, true);
        CHECK_INT(mtp_resp_code(&g_m), MTP_RC_OK);

        CHECK(g_fake.nwrites > 1 && g_fake.nwrites <= WLOG_MAX);
        for (int i = 0; i < g_fake.nwrites; i++) {
            CHECK_INT(g_fake.woff[i] % WBUF, 0);
            if (i < g_fake.nwrites - 1) CHECK_INT(g_fake.wlen[i], WBUF);
            else CHECK_INT(g_fake.wlen[i], total - (size_t)g_fake.woff[i]);
        }
        node_t *n = node_find(&g_fake, "/sd/big.bin");
        CHECK(n != NULL);
        if (n) {
            CHECK_INT(n->size, total);
            CHECK(memcmp(n->data, blob, total) == 0);
        }
        CHECK_INT(g_fake.open_fds, 0);
    }

    setup(16);
    open_session();
    uint16_t rc;
    send_info(MTP_HANDLE_ROOT_ALL, MTP_FMT_UNDEFINED, 100000, "gone.bin", &rc);
    CHECK_INT(cmd(MTP_OP_SEND_OBJECT, 0, 0, 0, 0), MTP_PHASE_DATA_IN);
    CHECK_INT(mtp_in_write(&g_m, blob, 30000), 0);
    mtp_in_end(&g_m, false);
    CHECK_INT(mtp_resp_code(&g_m), MTP_RC_INCOMPLETE_TRANSFER);
    CHECK(node_find(&g_fake, "/sd/gone.bin") == NULL);
    CHECK_INT(g_fake.open_fds, 0);

    setup(16);
    open_session();
    send_info(MTP_HANDLE_ROOT_ALL, MTP_FMT_UNDEFINED, 100000, "bad.bin", &rc);
    CHECK_INT(cmd(MTP_OP_SEND_OBJECT, 0, 0, 0, 0), MTP_PHASE_DATA_IN);
    g_fake.fail_write_at = 2;
    int werr = 0;
    for (size_t off = 0; off < 100000 && !werr; off += 512) werr = mtp_in_write(&g_m, blob + off, 512);
    CHECK(werr < 0);
    mtp_in_end(&g_m, true);
    CHECK(mtp_resp_code(&g_m) != MTP_RC_OK);
    CHECK(node_find(&g_fake, "/sd/bad.bin") == NULL);
    CHECK_INT(g_fake.open_fds, 0);
    fake_reset();
}

static void test_device_info_advertises_mtp_extension(void)
{
    setup(16);
    CHECK_INT(fetch(MTP_OP_GET_DEVICE_INFO, 0, 0, 0, 0, 64), MTP_RC_OK);
    const uint8_t *p = g_out;
    CHECK_INT(p[0] | (p[1] << 8), 100);
    CHECK_INT(le32(p + 2), 6);
    CHECK_INT(p[6] | (p[7] << 8), 100);
    size_t o = 8;
    char s[64];
    int n = mtp_str_get(p + o, g_out_n - o, s, sizeof s);
    CHECK(n > 0);
    CHECK_STR(s, "microsoft.com: 1.0;");
    o += (size_t)n + 2;
    uint32_t nops = le32(p + o);
    o += 4 + 2 * nops;
    CHECK_INT(le32(p + o), 0);
    o += 4;
    CHECK_INT(le32(p + o), 0);
    o += 4;
    CHECK_INT(le32(p + o), 0);
    o += 4;
    uint32_t nplay = le32(p + o);
    o += 4 + 2 * nplay;
    const char *want[] = { MTP_USB_MANUFACTURER, MTP_USB_PRODUCT, "1.0", MTP_USB_SERIAL };
    for (int i = 0; i < 4; i++) {
        n = mtp_str_get(p + o, g_out_n - o, s, sizeof s);
        CHECK(n > 0);
        CHECK_STR(s, want[i]);
        o += (size_t)n;
    }
    CHECK_STR(MTP_USB_MANUFACTURER, "DuneOS");
    CHECK_STR(MTP_USB_PRODUCT, "DuneOS Storage");
    CHECK_STR(MTP_USB_SERIAL, "000001");
    CHECK_INT(o, g_out_n);
}

/* RAM-03: a dataset never needs the payload buffer. */
static void test_datasets_need_no_payload_buffer(void)
{
    setup(16);
    node_set(&g_fake, "/sd/hello.txt", "hello", 5);
    g_pa.fail = true;
    CHECK_INT(fetch(MTP_OP_GET_DEVICE_INFO, 0, 0, 0, 0, 64), MTP_RC_OK);
    open_session();
    CHECK_INT(fetch(MTP_OP_GET_OBJECT_HANDLES, MTP_STORAGE_ID, 0, MTP_HANDLE_ROOT_ALL, 3, 64),
              MTP_RC_OK);
    CHECK_INT(le32(g_out), 1);
    uint32_t h = le32(g_out + 4);
    CHECK_INT(fetch(MTP_OP_GET_OBJECT_INFO, h, 0, 0, 1, 512), MTP_RC_OK);
    CHECK_INT(g_pa.attempts, 0);
}

/* RAM-03: no payload buffer, so SendObject is refused and the session lives. */
static void test_send_object_enomem_answers_error(void)
{
    setup(16);
    open_session();
    g_pa.fail = true;
    uint16_t rc;
    send_info(MTP_HANDLE_ROOT_ALL, MTP_FMT_UNDEFINED, 10, "nomem.bin", &rc);
    CHECK_INT(rc, MTP_RC_OK);
    CHECK_INT(cmd(MTP_OP_SEND_OBJECT, 0, 0, 0, 0), MTP_PHASE_RESPONSE);
    CHECK(mtp_resp_code(&g_m) != MTP_RC_OK);
    CHECK_INT(mtp_resp_code(&g_m), MTP_RC_GENERAL_ERROR);
    CHECK(node_find(&g_fake, "/sd/nomem.bin") == NULL);
    CHECK_INT(g_fake.open_fds, 0);
    CHECK_INT(g_pa.attempts, 1);
    CHECK(list_root_handle("nomem.bin") == 0);

    CHECK_INT(cmd(MTP_OP_GET_STORAGE_IDS, 0, 0, 0, 0), MTP_PHASE_DATA_OUT);
    mtp_out_end(&g_m);
    CHECK_INT(mtp_resp_code(&g_m), MTP_RC_OK);

    g_pa.fail = false;
    send_info(MTP_HANDLE_ROOT_ALL, MTP_FMT_UNDEFINED, 3, "later.bin", &rc);
    CHECK_INT(rc, MTP_RC_OK);
    CHECK_INT(cmd(MTP_OP_SEND_OBJECT, 0, 0, 0, 0), MTP_PHASE_DATA_IN);
    CHECK_INT(mtp_in_write(&g_m, "abc", 3), 0);
    mtp_in_end(&g_m, true);
    CHECK_INT(mtp_resp_code(&g_m), MTP_RC_OK);
    CHECK(node_find(&g_fake, "/sd/later.bin") != NULL);
    CHECK_INT(g_pa.allocs, g_pa.frees);
}

static void test_payload_freed_after_send_object(void)
{
    setup(16);
    open_session();
    uint16_t rc;
    send_info(MTP_HANDLE_ROOT_ALL, MTP_FMT_UNDEFINED, 3, "ok.bin", &rc);
    CHECK_INT(cmd(MTP_OP_SEND_OBJECT, 0, 0, 0, 0), MTP_PHASE_DATA_IN);
    CHECK_INT(g_pa.live, 1);
    CHECK_INT(mtp_in_write(&g_m, "abc", 3), 0);
    mtp_in_end(&g_m, true);
    CHECK_INT(mtp_resp_code(&g_m), MTP_RC_OK);
    CHECK_INT(g_pa.allocs, 1);
    CHECK_INT(g_pa.frees, 1);

    send_info(MTP_HANDLE_ROOT_ALL, MTP_FMT_UNDEFINED, 100000, "bad.bin", &rc);
    CHECK_INT(cmd(MTP_OP_SEND_OBJECT, 0, 0, 0, 0), MTP_PHASE_DATA_IN);
    g_fake.fail_write_at = g_fake.nwrites + 1;
    uint8_t chunk[512] = { 0 };
    int werr = 0;
    for (int i = 0; i < 40 && !werr; i++) werr = mtp_in_write(&g_m, chunk, sizeof chunk);
    CHECK(werr < 0);
    mtp_in_end(&g_m, true);
    CHECK(mtp_resp_code(&g_m) != MTP_RC_OK);
    CHECK_INT(g_pa.allocs, 2);
    CHECK_INT(g_pa.allocs, g_pa.frees);
    CHECK_INT(g_pa.live, 0);
}

static void test_payload_freed_on_reset_and_cancel(void)
{
    uint16_t rc;

    setup(16);
    open_session();
    send_info(MTP_HANDLE_ROOT_ALL, MTP_FMT_UNDEFINED, 100, "r.bin", &rc);
    CHECK_INT(cmd(MTP_OP_SEND_OBJECT, 0, 0, 0, 0), MTP_PHASE_DATA_IN);
    CHECK_INT(g_pa.live, 1);
    mtp_reset(&g_m);
    CHECK_INT(g_pa.allocs, g_pa.frees);

    setup(16);
    open_session();
    send_info(MTP_HANDLE_ROOT_ALL, MTP_FMT_UNDEFINED, 100, "c.bin", &rc);
    CHECK_INT(cmd(MTP_OP_SEND_OBJECT, 0, 0, 0, 0), MTP_PHASE_DATA_IN);
    CHECK_INT(mtp_in_write(&g_m, "x", 1), 0);
    mtp_in_end(&g_m, false);
    CHECK_INT(mtp_resp_code(&g_m), MTP_RC_INCOMPLETE_TRANSFER);
    CHECK_INT(g_pa.allocs, g_pa.frees);

    setup(16);
    open_session();
    send_info(MTP_HANDLE_ROOT_ALL, MTP_FMT_UNDEFINED, 100, "n.bin", &rc);
    CHECK_INT(cmd(MTP_OP_SEND_OBJECT, 0, 0, 0, 0), MTP_PHASE_DATA_IN);
    CHECK_INT(cmd(MTP_OP_GET_STORAGE_IDS, 0, 0, 0, 0), MTP_PHASE_DATA_OUT);
    mtp_out_end(&g_m);
    CHECK_INT(g_pa.allocs, 1);
    CHECK_INT(g_pa.allocs, g_pa.frees);
}

int main(void)
{
    test_datasets_need_no_payload_buffer();
    test_send_object_enomem_answers_error();
    test_payload_freed_after_send_object();
    test_payload_freed_on_reset_and_cancel();
    test_usb_serial_is_per_board();
    test_device_info_reports_the_set_serial();
    test_rx_abandoned_is_a_command_in_the_first_packet();
    test_strings_roundtrip_non_ascii();
    test_session_is_required();
    test_storage_info();
    test_listing_and_object_info();
    test_get_object_and_partial();
    test_create_file_with_non_ascii_name();
    test_create_in_a_directory_and_empty_file();
    test_hostile_names_are_refused();
    test_delete_file_and_tree();
    test_delete_deepest_tree_without_recursion();
    test_rx_zlp_follows_a_whole_packet_container();
    test_rx_end_is_a_short_transfer();
    test_interleaved_board_write_and_host_send_object();
    test_board_side_changes_reach_the_next_listing();
    test_aborted_upload_leaves_no_file();
    test_small_table_never_overflows();
    test_close_session_and_reset_forget_handles();
    test_session_accessor_follows_the_session();
    test_session_hook_tells_the_lock_holder_each_edge_once();
    test_open_session_is_busy_while_the_card_is_administered();
    test_handles_stable_after_full_enumeration();
    test_board_delete_create_between_refreshes();
    test_handles_never_reused();
    test_index_capacity_is_never_reused();
    test_index_storage_unavailable_falls_back();
    test_index_reads_are_bounded();
    test_send_object_writes_are_coalesced();
    test_device_info_advertises_mtp_extension();
    fake_reset();
    return t_report("test_mtp");
}
