/*
 * libicon_pack — reads an icon pack (<duneos/icon_pack.h>).
 *
 * Link it, with libimage.c, into an app that resolves and draws icons from the
 * SD cache (the launcher, iconcache); an app that does not carries none of it.
 *
 *   sources:
 *     - $SDK/image/libicon_pack.c
 */

#include "duneos/icon_pack.h"

#include <errno.h>
#include <stdbool.h>
#include <fcntl.h>
#include <string.h>
#include <stdlib.h>
#include <unistd.h>

#define PACK_PATH_MAX 96
#define MARK          "/" ICON_PACK_FILE "#"
#define CHUNK_ENTRIES 4

static int read_at(int fd, uint32_t off, void *buf, size_t n)
{
    uint8_t *p = buf;
    if (lseek(fd, (off_t)off, SEEK_SET) != (off_t)off) return -EIO;
    while (n) {
        ssize_t r = read(fd, p, n);
        if (r <= 0) return -EIO;
        p += r;
        n -= (size_t)r;
    }
    return 0;
}

int icon_pack_head(int fd, icon_pack_hdr_t *h)
{
    uint8_t b[ICON_PACK_HEADER_SIZE];
    int rc = read_at(fd, 0, b, sizeof b);
    if (rc != 0) return rc;
    if (icon_pack_hdr_get(b, h) != 0) return -EINVAL;
    if (h->total_len < ICON_PACK_HEADER_SIZE + (uint32_t)h->count * ICON_PACK_ENTRY_SIZE)
        return -EINVAL;
    off_t end = lseek(fd, 0, SEEK_END);
    return end >= 0 && (uint32_t)end == h->total_len ? 0 : -EINVAL;
}

int icon_pack_validate(int fd, int size, icon_pack_hdr_t *h)
{
    uint8_t b[ICON_PACK_HEADER_SIZE], tab[CHUNK_ENTRIES * ICON_PACK_ENTRY_SIZE];
    char prev[ICON_PACK_NAME_LEN];
    int rc = icon_pack_head(fd, h);
    if (rc != 0) return rc;
    if (h->icon_size != size) return -EINVAL;
    if (read_at(fd, 0, b, sizeof b) != 0) return -EIO;

    uint32_t sum = icon_pack_check_add(ICON_PACK_CHECK_INIT, b, 16);
    uint32_t first = ICON_PACK_HEADER_SIZE + (uint32_t)h->count * ICON_PACK_ENTRY_SIZE;
    uint32_t len = icon_pack_dr_len((unsigned)size);
    prev[0] = '\0';
    for (unsigned i = 0; i < h->count; i += CHUNK_ENTRIES) {
        unsigned n = h->count - i < CHUNK_ENTRIES ? h->count - i : CHUNK_ENTRIES;
        if (read_at(fd, ICON_PACK_HEADER_SIZE + i * ICON_PACK_ENTRY_SIZE, tab,
                    n * ICON_PACK_ENTRY_SIZE) != 0)
            return -EIO;
        sum = icon_pack_check_add(sum, tab, n * ICON_PACK_ENTRY_SIZE);
        for (unsigned k = 0; k < n; k++) {
            const uint8_t *e = tab + k * ICON_PACK_ENTRY_SIZE;
            uint32_t off = icon_pack_get32(e + ICON_PACK_NAME_LEN);
            if (e[ICON_PACK_NAME_LEN - 1] != 0 || e[0] == 0 ||
                strcmp(prev, (const char *)e) >= 0 ||
                off < first || off > h->total_len || h->total_len - off < len)
                return -EINVAL;
            memcpy(prev, e, ICON_PACK_NAME_LEN);
        }
    }
    return sum == h->check ? 0 : -EINVAL;
}

int icon_pack_find(int fd, const icon_pack_hdr_t *h, const char *name, uint32_t *off)
{
    uint8_t e[ICON_PACK_ENTRY_SIZE];
    if (strlen(name) >= ICON_PACK_NAME_LEN) return -ENOENT;
    int lo = 0, hi = (int)h->count - 1;
    while (lo <= hi) {
        int mid = (lo + hi) / 2;
        if (read_at(fd, ICON_PACK_HEADER_SIZE + (uint32_t)mid * ICON_PACK_ENTRY_SIZE, e,
                    sizeof e) != 0)
            return -EIO;
        int c = strcmp(name, (const char *)e);
        if (c == 0) {
            *off = icon_pack_get32(e + ICON_PACK_NAME_LEN);
            return 0;
        }
        if (c < 0) hi = mid - 1; else lo = mid + 1;
    }
    return -ENOENT;
}

/* ----- the pack a frame is reading ----------------------------------------
 * One pack stays open while icons of its size are resolved and drawn, so a
 * redraw opens each size's pack once; whoever is done calls icon_pack_end(). */

static struct {
    int      fd1;      /* fd + 1, 0 = none */
    uint32_t hash;     /* of the pack path */
    uint16_t count;
    uint32_t opens;
} s;

void icon_pack_end(void)
{
    if (s.fd1) close(s.fd1 - 1);
    s.fd1 = 0;
}

static uint32_t path_hash(const char *p, size_t n)
{
    return icon_pack_check_add(ICON_PACK_CHECK_INIT, (const uint8_t *)p, n);
}

/* The pack of path[0..plen) is the session. `full` checks everything, as a
 * resolver does before it trusts the pack; a draw of an icon already resolved
 * only needs the light check. */
static int session_open(const char *path, size_t plen, bool full)
{
    char p[PACK_PATH_MAX];
    icon_pack_hdr_t h;
    uint32_t hash = path_hash(path, plen);
    int size = 0, rc;

    if (s.fd1 && s.hash == hash) return 0;
    icon_pack_end();
    s.opens++;
    if (plen >= sizeof p) return -ENAMETOOLONG;
    memcpy(p, path, plen);
    p[plen] = '\0';
    int fd = open(p, O_RDONLY);
    if (fd < 0) return -errno;
    {
        const char *q = p + plen - sizeof ICON_PACK_FILE;   /* the '/' before icons.pack */
        while (q > p && q[-1] != '/') q--;
        size = atoi(q);
    }
    rc = full ? icon_pack_validate(fd, size, &h) : icon_pack_head(fd, &h);
    if (rc != 0) {
        close(fd);
        return rc;
    }
    s.fd1 = fd + 1;
    s.hash = hash;
    s.count = h.count;
    return 0;
}

/* A reference is "<pack path>#<name>": an icon inside a pack, in the place of the
 * path of a file. */
static const char *ref_name(const char *ref, size_t *plen)
{
    const char *m = strstr(ref, MARK);
    if (!m) return NULL;
    *plen = (size_t)(m - ref) + sizeof MARK - 2;
    return m + sizeof MARK - 1;
}

bool icon_pack_has(const char *ref)
{
    icon_pack_hdr_t h = { .count = 0 };
    uint32_t off;
    size_t plen;
    const char *name = ref_name(ref, &plen);

    if (!name || session_open(ref, plen, true) != 0) return false;
    h.count = s.count;
    return icon_pack_find(s.fd1 - 1, &h, name, &off) == 0;
}

int icon_pack_ref_open(const char *ref, uint32_t *off)
{
    size_t plen;
    icon_pack_hdr_t h = { .count = 0 };
    const char *name = ref_name(ref, &plen);

    *off = 0;
    if (!name) {
        int fd = open(ref, O_RDONLY);
        return fd < 0 ? -errno : fd;
    }
    int rc = session_open(ref, plen, false);
    if (rc != 0) return rc;
    h.count = s.count;
    if ((rc = icon_pack_find(s.fd1 - 1, &h, name, off)) != 0) return rc;
    return lseek(s.fd1 - 1, (off_t)*off, SEEK_SET) == (off_t)*off ? s.fd1 - 1 : -EIO;
}

void icon_pack_ref_done(int fd)
{
    if (fd >= 0 && fd != s.fd1 - 1) close(fd);
}

unsigned icon_pack_opens(void)
{
    return s.opens;
}
