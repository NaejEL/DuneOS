#include "iconcache_pack.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "duneos/icon_pack.h"

#define PATH_MAX_LEN 288
#define SRC_FILE     0xFFFFFFFFu
#define COPY_CHUNK   256

typedef struct {
    char     name[ICON_PACK_NAME_LEN];
    uint32_t src;    /* offset in the old pack, or SRC_FILE: the .dr of that name */
} ent_t;

static void pack_path(char *out, const char *dir, const char *suffix)
{
    snprintf(out, PATH_MAX_LEN, "%s/" ICON_PACK_FILE "%s", dir, suffix);
}

static bool whole_pack(const char *path, int size)
{
    icon_pack_hdr_t h;
    int fd = open(path, O_RDONLY);
    bool ok;

    if (fd < 0) return false;
    ok = icon_pack_validate(fd, size, &h) == 0;
    close(fd);
    return ok;
}

void icp_recover(const char *dir, int size)
{
    char pack[PATH_MAX_LEN], tmp[PATH_MAX_LEN];

    pack_path(pack, dir, "");
    pack_path(tmp, dir, ".tmp");
    icon_pack_end();
    int probe = open(tmp, O_RDONLY);
    if (probe < 0) return;
    close(probe);
    if (whole_pack(tmp, size) && !whole_pack(pack, size)) {
        unlink(pack);
        if (rename(tmp, pack) == 0) return;
    }
    unlink(tmp);
}

/* Sorted insertion; a name already there keeps its first source. */
static void add_ent(ent_t *t, int *n, const char *name, uint32_t src)
{
    int i = 0;
    while (i < *n && strcmp(t[i].name, name) < 0) i++;
    if (i < *n && strcmp(t[i].name, name) == 0) return;
    if (*n >= ICON_PACK_MAX_ENTRIES) return;
    memmove(&t[i + 1], &t[i], (size_t)(*n - i) * sizeof(*t));
    memset(&t[i], 0, sizeof(*t));
    memcpy(t[i].name, name, strlen(name));
    t[i].src = src;
    (*n)++;
}

static void load_pack(ent_t *t, int *n, const char *path, int size)
{
    icon_pack_hdr_t h;
    uint8_t e[ICON_PACK_ENTRY_SIZE];
    int fd = open(path, O_RDONLY);

    if (fd < 0) return;
    if (icon_pack_validate(fd, size, &h) == 0) {
        for (unsigned i = 0; i < h.count; i++) {
            if (lseek(fd, ICON_PACK_HEADER_SIZE + (off_t)i * ICON_PACK_ENTRY_SIZE,
                      SEEK_SET) < 0 || read(fd, e, sizeof e) != (ssize_t)sizeof e)
                break;
            add_ent(t, n, (const char *)e, icon_pack_get32(e + ICON_PACK_NAME_LEN));
        }
    }
    close(fd);
}

/* A .dr of this size, format 1, whole: the bytes the pack would carry. */
static bool good_dr(const char *dir, const char *name, int size)
{
    char path[PATH_MAX_LEN];
    uint8_t b[8];
    struct stat st;
    bool ok = false;

    snprintf(path, sizeof path, "%s/%s.dr", dir, name);
    int fd = open(path, O_RDONLY);
    if (fd < 0) return false;
    if (fstat(fd, &st) == 0 && (uint32_t)st.st_size == icon_pack_dr_len((unsigned)size) &&
        read(fd, b, sizeof b) == (ssize_t)sizeof b)
        ok = icon_pack_get16(b) == 0xD12Eu && icon_pack_get16(b + 2) == size &&
             icon_pack_get16(b + 4) == size && icon_pack_get16(b + 6) == 1;
    close(fd);
    return ok;
}

static void load_files(ent_t *t, int *n, const char *dir, int size)
{
    DIR *d = opendir(dir);
    struct dirent *de;

    if (!d) return;
    while ((de = readdir(d)) != NULL) {
        size_t len = strlen(de->d_name);
        if (len <= 3 || len - 3 >= ICON_PACK_NAME_LEN ||
            strcmp(de->d_name + len - 3, ".dr") != 0)
            continue;
        char name[ICON_PACK_NAME_LEN];
        memcpy(name, de->d_name, len - 3);
        name[len - 3] = '\0';
        if (good_dr(dir, name, size)) add_ent(t, n, name, SRC_FILE);
    }
    closedir(d);
}

static int put(icp_write_fn wr, int fd, const void *buf, size_t len)
{
    const uint8_t *p = buf;
    while (len > 0) {
        ssize_t w = wr(fd, p, len);
        if (w <= 0) return errno ? -errno : -EIO;
        p   += w;
        len -= (size_t)w;
    }
    return 0;
}

static int copy_image(icp_write_fn wr, int out, int in, uint32_t off, uint32_t len)
{
    uint8_t buf[COPY_CHUNK];
    int rc = 0;

    if (lseek(in, (off_t)off, SEEK_SET) != (off_t)off) return -EIO;
    while (rc == 0 && len > 0) {
        size_t n = len < sizeof buf ? len : sizeof buf;
        if (read(in, buf, n) != (ssize_t)n) return -EIO;
        rc = put(wr, out, buf, n);
        len -= (uint32_t)n;
    }
    return rc;
}

static int write_pack(const ent_t *t, int n, const char *dir, const char *old,
                      const char *tmp, int size, icp_write_fn wr)
{
    uint8_t hb[ICON_PACK_HEADER_SIZE], eb[ICON_PACK_ENTRY_SIZE];
    icon_pack_hdr_t h = { ICON_PACK_VERSION, ICON_PACK_ENTRY_SIZE, (uint16_t)n,
                          (uint16_t)size, 0, 0 };
    uint32_t len = icon_pack_dr_len((unsigned)size);
    uint32_t first = ICON_PACK_HEADER_SIZE + (uint32_t)n * ICON_PACK_ENTRY_SIZE;
    int out, oldfd, rc = 0;

    h.total_len = first + (uint32_t)n * len;
    icon_pack_hdr_put(hb, &h);
    h.check = icon_pack_check_add(ICON_PACK_CHECK_INIT, hb, 16);
    for (int i = 0; i < n; i++) {
        memcpy(eb, t[i].name, ICON_PACK_NAME_LEN);
        icon_pack_put32(eb + ICON_PACK_NAME_LEN, first + (uint32_t)i * len);
        h.check = icon_pack_check_add(h.check, eb, sizeof eb);
    }
    icon_pack_hdr_put(hb, &h);

    out = open(tmp, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (out < 0) return -errno;
    oldfd = open(old, O_RDONLY);
    rc = put(wr, out, hb, sizeof hb);
    for (int i = 0; rc == 0 && i < n; i++) {
        memcpy(eb, t[i].name, ICON_PACK_NAME_LEN);
        icon_pack_put32(eb + ICON_PACK_NAME_LEN, first + (uint32_t)i * len);
        rc = put(wr, out, eb, sizeof eb);
    }
    for (int i = 0; rc == 0 && i < n; i++) {
        if (t[i].src == SRC_FILE) {
            char path[PATH_MAX_LEN];
            snprintf(path, sizeof path, "%s/%s.dr", dir, t[i].name);
            int in = open(path, O_RDONLY);
            rc = in < 0 ? -errno : copy_image(wr, out, in, 0, len);
            if (in >= 0) close(in);
        } else {
            rc = oldfd < 0 ? -EIO : copy_image(wr, out, oldfd, t[i].src, len);
        }
    }
    if (oldfd >= 0) close(oldfd);
    if (close(out) != 0 && rc == 0) rc = -EIO;
    return rc;
}

int icp_rebuild(const char *dir, int size, icp_write_fn wr)
{
    char pack[PATH_MAX_LEN], tmp[PATH_MAX_LEN];
    ent_t *t = calloc(ICON_PACK_MAX_ENTRIES, sizeof(*t));
    int n = 0, rc;

    if (!t) return -ENOMEM;
    if (!wr) wr = write;
    pack_path(pack, dir, "");
    pack_path(tmp, dir, ".tmp");
    icon_pack_end();
    load_pack(t, &n, pack, size);
    load_files(t, &n, dir, size);

    if (n == 0) {
        free(t);
        return 0;
    }
    rc = write_pack(t, n, dir, pack, tmp, size, wr);
    if (rc == 0 && !whole_pack(tmp, size)) rc = -EIO;
    if (rc != 0) {
        unlink(tmp);
    } else {
        unlink(pack);
        if (rename(tmp, pack) != 0) rc = -errno;
    }
    free(t);
    return rc;
}
