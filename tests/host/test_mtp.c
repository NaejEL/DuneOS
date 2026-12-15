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
#include "tassert.h"

#define FAKE_NODES 64
#define FAKE_FDS   4

typedef struct {
    bool     used;
    bool     is_dir;
    char     path[MTP_PATH_MAX];
    uint8_t *data;
    size_t   size;
    uint32_t mtime;
} node_t;

typedef struct {
    node_t nodes[FAKE_NODES];
    int    fds[FAKE_FDS];
    int    open_fds;
    int    calls;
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

static mtp_obj_t g_objs[32];
static mtp_t     g_m;

static void setup(size_t nobjs)
{
    fake_reset();
    memset(g_objs, 0, sizeof g_objs);
    mtp_init(&g_m, &FS, &g_fake, "/sd", g_objs, nobjs);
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
    node_add(&g_fake, "/sd/dir", true);
    node_set(&g_fake, "/sd/dir/inner.txt", "i", 1);
    uint16_t rc;
    send_info(MTP_HANDLE_ROOT_ALL, MTP_FMT_UNDEFINED, 1, "up.bin", &rc);
    CHECK(rc == MTP_RC_OK || rc == MTP_RC_STORE_FULL);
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
    CHECK_INT(cmd(MTP_OP_GET_STORAGE_IDS, 0, 0, 0, 0), MTP_PHASE_RESPONSE);
    CHECK_INT(mtp_resp_code(&g_m), MTP_RC_SESSION_NOT_OPEN);
    open_session();
    CHECK_INT(fetch(MTP_OP_GET_OBJECT_INFO, a, 0, 0, 1, 64), MTP_RC_INVALID_OBJECT_HANDLE);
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

int main(void)
{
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
    test_rx_end_is_a_short_transfer();
    test_interleaved_board_write_and_host_send_object();
    test_board_side_changes_reach_the_next_listing();
    test_aborted_upload_leaves_no_file();
    test_small_table_never_overflows();
    test_close_session_and_reset_forget_handles();
    test_session_accessor_follows_the_session();
    test_open_session_is_busy_while_the_card_is_administered();
    fake_reset();
    return t_report("test_mtp");
}
