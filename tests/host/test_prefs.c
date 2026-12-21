/*
 * libdune/src/libdune_prefs.c — duneos_pref_get() and duneos_pref_set(),
 * compiled from the shipped source. The file system is a four-slot in-memory
 * model behind open/read/write/close/rename/unlink/mkdir/stat/duneos_fs_info,
 * so each case sees the paths the library asks for and can make any step fail.
 */

#define _XOPEN_SOURCE 700

#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdint.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "duneos/libdune.h"
#include "tassert.h"

int duneos_fs_info(const char *path, uint64_t *total, uint64_t *freeb);

#define SLOTS 4
#define FILE_CAP 4096

typedef struct {
    char   path[64];
    char   data[FILE_CAP];
    size_t len;
    bool   used;
} mfile_t;

static mfile_t s_files[SLOTS];
static struct { int slot; size_t pos; bool wr; bool used; } s_fd[8];

static int  s_fs_info_rc, s_dir_exists;
static int  s_mkdir_calls, s_rename_calls, s_unlink_calls, s_open_calls;
static int  s_open_wr_calls;
static char s_open_wr_path[4][64];
static char s_rename_from[64], s_rename_to[64], s_unlink_path[64];
static int  s_write_errno, s_close_errno, s_rename_errno, s_open_wr_errno;
static int  s_short_writes;

static mfile_t *find(const char *path)
{
    for (int i = 0; i < SLOTS; i++)
        if (s_files[i].used && strcmp(s_files[i].path, path) == 0) return &s_files[i];
    return NULL;
}

static mfile_t *create(const char *path)
{
    for (int i = 0; i < SLOTS; i++)
        if (!s_files[i].used) {
            memset(&s_files[i], 0, sizeof s_files[i]);
            s_files[i].used = true;
            snprintf(s_files[i].path, sizeof s_files[i].path, "%s", path);
            return &s_files[i];
        }
    return NULL;
}

static void put(const char *path, const char *text)
{
    mfile_t *f = find(path);
    if (!f) f = create(path);
    f->len = strlen(text);
    memcpy(f->data, text, f->len);
}

static void put_n(const char *path, size_t n)
{
    mfile_t *f = find(path);
    if (!f) f = create(path);
    memset(f->data, 'a', n);
    f->len = n;
}

static const char *PREFS = "/data/settings/prefs";
static const char *TMP = "/data/settings/prefs.tmp";

int duneos_fs_info(const char *path, uint64_t *total, uint64_t *freeb)
{
    (void)path;
    if (s_fs_info_rc) return s_fs_info_rc;
    *total = 65536;
    *freeb = 32768;
    return 0;
}

int mkdir(const char *path, mode_t mode)
{
    (void)path; (void)mode;
    s_mkdir_calls++;
    s_dir_exists = 1;
    return 0;
}

int stat(const char *path, struct stat *st)
{
    memset(st, 0, sizeof *st);
    if (strcmp(path, "/data/settings") == 0 && s_dir_exists) {
        st->st_mode = S_IFDIR | 0755;
        return 0;
    }
    errno = ENOENT;
    return -1;
}

int open(const char *path, int flags, ...)
{
    s_open_calls++;
    int fd = -1;
    for (int i = 0; i < 8; i++)
        if (!s_fd[i].used) { fd = i; break; }
    bool wr = (flags & (O_WRONLY | O_RDWR)) != 0;
    mfile_t *f = find(path);
    if (wr) {
        if (s_open_wr_calls < 4)
            snprintf(s_open_wr_path[s_open_wr_calls], 64, "%s", path);
        s_open_wr_calls++;
        if (s_open_wr_errno) { errno = s_open_wr_errno; return -1; }
        if (!f) f = create(path);
        if (!f) { errno = ENOSPC; return -1; }
        if (flags & O_TRUNC) f->len = 0;
    } else if (!f) {
        errno = ENOENT;
        return -1;
    }
    s_fd[fd].used = true;
    s_fd[fd].slot = (int)(f - s_files);
    s_fd[fd].pos = 0;
    s_fd[fd].wr = wr;
    return fd;
}

static size_t s_read_cap;   /* a read() above it is refused, as for a heap buffer */

ssize_t read(int fd, void *buf, size_t n)
{
    if (s_read_cap && n > s_read_cap) { errno = EFAULT; return -1; }
    mfile_t *f = &s_files[s_fd[fd].slot];
    size_t left = f->len - s_fd[fd].pos;
    if (n > left) n = left;
    if (n > 100) n = 100;
    memcpy(buf, f->data + s_fd[fd].pos, n);
    s_fd[fd].pos += n;
    return (ssize_t)n;
}

ssize_t write(int fd, const void *buf, size_t n)
{
    if (s_write_errno) { errno = s_write_errno; return -1; }
    mfile_t *f = &s_files[s_fd[fd].slot];
    if (s_short_writes && n > 7) n = 7;
    memcpy(f->data + f->len, buf, n);
    f->len += n;
    return (ssize_t)n;
}

int close(int fd)
{
    s_fd[fd].used = false;
    if (s_close_errno) { errno = s_close_errno; return -1; }
    return 0;
}

int rename(const char *from, const char *to)
{
    s_rename_calls++;
    snprintf(s_rename_from, sizeof s_rename_from, "%s", from);
    snprintf(s_rename_to, sizeof s_rename_to, "%s", to);
    if (s_rename_errno) { errno = s_rename_errno; return -1; }
    mfile_t *src = find(from);
    mfile_t *dst = find(to);
    if (!src) { errno = ENOENT; return -1; }
    if (dst) dst->used = false;
    snprintf(src->path, sizeof src->path, "%s", to);
    return 0;
}

int unlink(const char *path)
{
    s_unlink_calls++;
    snprintf(s_unlink_path, sizeof s_unlink_path, "%s", path);
    mfile_t *f = find(path);
    if (f) f->used = false;
    return 0;
}

static void reset(void)
{
    memset(s_files, 0, sizeof s_files);
    memset(s_fd, 0, sizeof s_fd);
    s_fs_info_rc = 0;
    s_dir_exists = 1;
    s_mkdir_calls = s_rename_calls = s_unlink_calls = s_open_calls = 0;
    s_open_wr_calls = 0;
    s_write_errno = s_close_errno = s_rename_errno = s_open_wr_errno = 0;
    s_short_writes = 0;
    s_rename_from[0] = s_rename_to[0] = s_unlink_path[0] = '\0';
}

static const char *content(const char *path)
{
    static char buf[FILE_CAP + 1];
    mfile_t *f = find(path);
    if (!f) return NULL;
    memcpy(buf, f->data, f->len);
    buf[f->len] = '\0';
    return buf;
}

/* ----------------------------------------------------------------- get */

static void test_get_basic(void)
{
    char out[64];

    reset();
    put(PREFS, "theme: nord-dark\n");
    memset(out, 'x', sizeof out);
    CHECK_INT(duneos_pref_get("theme", out, sizeof out), 0);
    CHECK_STR(out, "nord-dark");
    CHECK_INT(s_mkdir_calls, 0);

    reset();
    put(PREFS, "a: 1\ntheme:   rose-pine  \r\nb: 2\n");
    CHECK_INT(duneos_pref_get("theme", out, sizeof out), 0);
    CHECK_STR(out, "rose-pine");

    reset();
    put(PREFS, "a: 1\ntheme: dune");
    CHECK_INT(duneos_pref_get("theme", out, sizeof out), 0);
    CHECK_STR(out, "dune");

    reset();
    put(PREFS, "theme:\n");
    CHECK_INT(duneos_pref_get("theme", out, sizeof out), 0);
    CHECK_STR(out, "");
}

static void test_get_matching_is_exact(void)
{
    char out[64];

    reset();
    put(PREFS, "theme_x: a\nxtheme: b\n");
    CHECK_INT(duneos_pref_get("theme", out, sizeof out), -ENOENT);
    CHECK_STR(out, "");

    reset();
    put(PREFS, "not a pref line\nTHEME: up\nthe me: x\n#theme: c\ntheme: ok\n");
    CHECK_INT(duneos_pref_get("theme", out, sizeof out), 0);
    CHECK_STR(out, "ok");

    reset();
    put(PREFS, "theme nodots\n");
    CHECK_INT(duneos_pref_get("theme", out, sizeof out), -ENOENT);
}

static void test_get_errors(void)
{
    char out[64];
    char small[4];

    reset();
    memset(out, 'x', sizeof out);
    CHECK_INT(duneos_pref_get("theme", out, sizeof out), -ENOENT);
    CHECK_STR(out, "");

    reset();
    s_dir_exists = 0;
    CHECK_INT(duneos_pref_get("theme", out, sizeof out), -ENOENT);
    CHECK_INT(s_mkdir_calls, 0);

    reset();
    put(PREFS, "theme: nord-dark\n");
    memset(small, 'x', sizeof small);
    CHECK_INT(duneos_pref_get("theme", small, sizeof small), -ENAMETOOLONG);
    CHECK_STR(small, "");

    reset();
    put(PREFS, "theme: abc\n");
    CHECK_INT(duneos_pref_get("theme", small, sizeof small), 0);
    CHECK_STR(small, "abc");

    reset();
    put(PREFS, "theme: x\n");
    CHECK_INT(duneos_pref_get("Theme", out, sizeof out), -EINVAL);
    CHECK_INT(duneos_pref_get("", out, sizeof out), -EINVAL);
    CHECK_INT(duneos_pref_get(NULL, out, sizeof out), -EINVAL);
    CHECK_INT(duneos_pref_get("a b", out, sizeof out), -EINVAL);
    CHECK_INT(duneos_pref_get("theme", NULL, 8), -EINVAL);
    CHECK_INT(duneos_pref_get("theme", out, 0), -EINVAL);
    CHECK_INT(duneos_pref_get("abcdefghijklmnopqrstuvwxyz012345", out, sizeof out), -EINVAL);
    CHECK_INT(duneos_pref_get("abcdefghijklmnopqrstuvwxyz01234", out, sizeof out), -ENOENT);

    reset();
    put_n(PREFS, 1025);
    CHECK_INT(duneos_pref_get("theme", out, sizeof out), -EFBIG);
}

static void test_value_bounds(void)
{
    char out[128];
    char line[128];
    char v63[64], v64[65];

    memset(v63, 'v', 63); v63[63] = '\0';
    memset(v64, 'v', 64); v64[64] = '\0';

    reset();
    snprintf(line, sizeof line, "k: %s\n", v63);
    put(PREFS, line);
    CHECK_INT(duneos_pref_get("k", out, sizeof out), 0);
    CHECK_STR(out, v63);

    reset();
    snprintf(line, sizeof line, "k: %s\n", v64);
    put(PREFS, line);
    CHECK_INT(duneos_pref_get("k", out, sizeof out), -ENOENT);
}

/* SDK-SLIM-01: pins find_key before it is rewritten without parse_line. */
static void test_find_key_edges(void)
{
    char out[64], line[128], v64[65];

    memset(v64, 'v', 64); v64[64] = '\0';

    reset();
    snprintf(line, sizeof line, "theme: %s\ntheme: second\ntheme: third\n", v64);
    put(PREFS, line);
    CHECK_INT(duneos_pref_get("theme", out, sizeof out), 0);
    CHECK_STR(out, "second");

    reset();
    put(PREFS, "theme");
    CHECK_INT(duneos_pref_get("theme", out, sizeof out), -ENOENT);

    reset();
    put(PREFS, "theme:");
    CHECK_INT(duneos_pref_get("theme", out, sizeof out), 0);
    CHECK_STR(out, "");

    reset();
    put(PREFS, "theme:   \r\n");
    CHECK_INT(duneos_pref_get("theme", out, sizeof out), 0);
    CHECK_STR(out, "");

    reset();
    put(PREFS, "theme.x: 1\ntheme :2\n theme: 3\ntheme\t: 4\ntheme:5\n");
    CHECK_INT(duneos_pref_get("theme", out, sizeof out), 0);
    CHECK_STR(out, "5");

    reset();
    put(PREFS, "a.b_c9: x y  z \n");
    CHECK_INT(duneos_pref_get("a.b_c9", out, sizeof out), 0);
    CHECK_STR(out, "x y  z");

    reset();
    put(PREFS, "theme: a\ntheme: b\n");
    CHECK_INT(duneos_pref_set("theme", "c"), 0);
    CHECK_STR(content(PREFS), "theme: c\ntheme: b\n");

    reset();
    snprintf(line, sizeof line, "theme: %s\nx: 1\n", v64);
    put(PREFS, line);
    CHECK_INT(duneos_pref_set("theme", "c"), 0);
    CHECK(strstr(content(PREFS), "x: 1\ntheme: c\n") != NULL);
}

/* ----------------------------------------------------------------- set */

static void test_set_new_file(void)
{
    reset();
    s_dir_exists = 0;
    CHECK_INT(duneos_pref_set("theme", "nord-dark"), 0);
    CHECK_INT(s_mkdir_calls, 1);
    CHECK_STR(content(PREFS), "theme: nord-dark\n");
    CHECK(find(TMP) == NULL);
    CHECK_INT(s_open_wr_calls, 1);
    CHECK_STR(s_open_wr_path[0], TMP);
    CHECK_INT(s_rename_calls, 1);
    CHECK_STR(s_rename_from, TMP);
    CHECK_STR(s_rename_to, PREFS);
}

static void test_set_replaces_in_place_and_appends(void)
{
    reset();
    put(PREFS, "a: 1\njunk line\ntheme: dune\nz: 9\n");
    CHECK_INT(duneos_pref_set("theme", "nord-light"), 0);
    CHECK_STR(content(PREFS), "a: 1\njunk line\ntheme: nord-light\nz: 9\n");
    CHECK_INT(s_open_wr_calls, 1);
    CHECK_STR(s_open_wr_path[0], TMP);

    reset();
    put(PREFS, "a: 1\njunk\n");
    CHECK_INT(duneos_pref_set("theme", "dune"), 0);
    CHECK_STR(content(PREFS), "a: 1\njunk\ntheme: dune\n");

    reset();
    put(PREFS, "a: 1\nunterminated");
    CHECK_INT(duneos_pref_set("theme", "dune"), 0);
    CHECK_STR(content(PREFS), "a: 1\nunterminated\ntheme: dune\n");

    reset();
    put(PREFS, "a: 1\ntheme: dune");
    CHECK_INT(duneos_pref_set("theme", "nord-dark"), 0);
    CHECK_STR(content(PREFS), "a: 1\ntheme: nord-dark\n");

    reset();
    put(PREFS, "theme_x: 1\n");
    CHECK_INT(duneos_pref_set("theme", "dune"), 0);
    CHECK_STR(content(PREFS), "theme_x: 1\ntheme: dune\n");

    reset();
    s_short_writes = 1;
    put(PREFS, "a: 1\n");
    CHECK_INT(duneos_pref_set("theme", "catppuccin-dark"), 0);
    CHECK_STR(content(PREFS), "a: 1\ntheme: catppuccin-dark\n");

    reset();
    put(PREFS, "theme: dune\n");
    CHECK_INT(duneos_pref_set("theme", "nord-dark"), 0);
    char out[64];
    CHECK_INT(duneos_pref_get("theme", out, sizeof out), 0);
    CHECK_STR(out, "nord-dark");
}

static void test_set_failures_keep_the_original(void)
{
    reset();
    put(PREFS, "theme: dune\n");
    s_write_errno = ENOSPC;
    CHECK_INT(duneos_pref_set("theme", "nord-dark"), -ENOSPC);
    CHECK_INT(s_unlink_calls, 1);
    CHECK_STR(s_unlink_path, TMP);
    CHECK_STR(content(PREFS), "theme: dune\n");
    CHECK_INT(s_open_wr_calls, 1);
    CHECK_STR(s_open_wr_path[0], TMP);

    reset();
    put(PREFS, "theme: dune\n");
    s_close_errno = EIO;
    CHECK_INT(duneos_pref_set("theme", "nord-dark"), -EIO);
    CHECK_INT(s_unlink_calls, 1);
    CHECK_INT(s_rename_calls, 0);
    CHECK_STR(content(PREFS), "theme: dune\n");

    reset();
    put(PREFS, "theme: dune\n");
    s_rename_errno = EBUSY;
    CHECK_INT(duneos_pref_set("theme", "nord-dark"), -EBUSY);
    CHECK_INT(s_unlink_calls, 1);
    CHECK_STR(s_unlink_path, TMP);
    CHECK_STR(content(PREFS), "theme: dune\n");
    CHECK_INT(s_open_wr_calls, 1);

    reset();
    put(PREFS, "theme: dune\n");
    s_open_wr_errno = EROFS;
    CHECK_INT(duneos_pref_set("theme", "nord-dark"), -EROFS);
    CHECK_STR(content(PREFS), "theme: dune\n");
}

static void test_set_validation(void)
{
    char v64[65];
    char v63[64];
    memset(v64, 'v', 64); v64[64] = '\0';
    memset(v63, 'v', 63); v63[63] = '\0';

    reset();
    CHECK_INT(duneos_pref_set("Theme", "x"), -EINVAL);
    CHECK_INT(duneos_pref_set("", "x"), -EINVAL);
    CHECK_INT(duneos_pref_set(NULL, "x"), -EINVAL);
    CHECK_INT(duneos_pref_set("theme", NULL), -EINVAL);
    CHECK_INT(duneos_pref_set("theme", "a\nb: c"), -EINVAL);
    CHECK_INT(duneos_pref_set("theme", v64), -EINVAL);
    CHECK_INT(s_open_calls, 0);
    CHECK_INT(s_mkdir_calls, 0);
    CHECK_INT(s_rename_calls, 0);

    reset();
    CHECK_INT(duneos_pref_set("theme", v63), 0);
    char out[128];
    CHECK_INT(duneos_pref_get("theme", out, sizeof out), 0);
    CHECK_STR(out, v63);
}

static void test_set_size_limit(void)
{
    reset();
    put_n(PREFS, 1020);
    s_files[0].data[1019] = '\n';
    CHECK_INT(duneos_pref_set("theme", "nord-dark"), -EFBIG);
    CHECK_INT(s_open_wr_calls, 0);
    CHECK_INT(s_rename_calls, 0);
    CHECK_INT(s_unlink_calls, 0);
    CHECK_INT((int)find(PREFS)->len, 1020);

    reset();
    put_n(PREFS, 1025);
    CHECK_INT(duneos_pref_set("theme", "dune"), -EFBIG);
    CHECK_INT(s_open_wr_calls, 0);

    /* "theme: dune\n" is 12 bytes: a 1012-byte file leaves exactly 1024. */
    reset();
    put_n(PREFS, 1012);
    s_files[0].data[1011] = '\n';
    CHECK_INT(duneos_pref_set("theme", "dune"), 0);
    CHECK_INT((int)find(PREFS)->len, 1024);
}

/* ----------------------------------------------------------- fallback */

static void test_without_data_nothing_happens(void)
{
    char out[32];

    reset();
    s_fs_info_rc = -ENODEV;
    memset(out, 'x', sizeof out);
    CHECK_INT(duneos_pref_get("theme", out, sizeof out), -ENODEV);
    CHECK_STR(out, "");
    CHECK_INT(duneos_pref_set("theme", "nord-dark"), -ENODEV);
    CHECK_INT(s_open_calls, 0);
    CHECK_INT(s_mkdir_calls, 0);
    CHECK_INT(s_rename_calls, 0);
    CHECK_INT(s_unlink_calls, 0);
}

static void test_reads_through_a_small_chunk(void)
{
    char out[64];
    reset();
    put(PREFS, "theme: dune\nother: y\n");
    s_read_cap = 128;
    CHECK_INT(duneos_pref_get("theme", out, sizeof out), 0);
    CHECK_STR(out, "dune");
    CHECK_INT(duneos_pref_set("theme", "nord"), 0);
    CHECK_INT(duneos_pref_get("theme", out, sizeof out), 0);
    CHECK_STR(out, "nord");
    reset();
    put_n(PREFS, 1025);
    CHECK_INT(duneos_pref_get("theme", out, sizeof out), -EFBIG);
    s_read_cap = 0;
}

int main(void)
{
    test_get_basic();
    test_reads_through_a_small_chunk();
    test_get_matching_is_exact();
    test_get_errors();
    test_value_bounds();
    test_find_key_edges();
    test_set_new_file();
    test_set_replaces_in_place_and_appends();
    test_set_failures_keep_the_original();
    test_set_validation();
    test_set_size_limit();
    test_without_data_nothing_happens();
    return t_report("test_prefs");
}
