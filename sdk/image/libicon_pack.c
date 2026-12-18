/*
 * libicon_pack — reads an icon pack (<duneos/icon_pack.h>).
 *
 * Link it, with libicon_pack_blit.c and libimage.c, into an app that resolves and
 * draws icons from the SD cache (the launcher); an app that does not carries none
 * of it.
 */

#include "duneos/icon_pack.h"

#include <errno.h>
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define MARK          "/" ICON_PACK_FILE "#"
#define PACK_PATH_MAX 96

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

/* The table, an entry at a time; `sum` is the check of the header's first 16 bytes. */
static int check_table(int fd, const icon_pack_hdr_t *h, uint32_t sum)
{
    uint8_t e[ICON_PACK_ENTRY_SIZE], prev[ICON_PACK_ENTRY_SIZE] = { 0 };
    uint32_t first = ICON_PACK_HEADER_SIZE + (uint32_t)h->count * ICON_PACK_ENTRY_SIZE;

    for (unsigned i = 0; i < h->count; i++) {
        if (read_at(fd, ICON_PACK_HEADER_SIZE + i * ICON_PACK_ENTRY_SIZE, e, sizeof e) != 0)
            return -EIO;
        sum = icon_pack_check_add(sum, e, sizeof e);
        uint16_t size = icon_pack_get16(e + ICON_PACK_NAME_LEN);
        uint32_t off = icon_pack_get32(e + ICON_PACK_NAME_LEN + 4);
        int c = strcmp((const char *)prev, (const char *)e);
        if (e[ICON_PACK_NAME_LEN - 1] != 0 || e[0] == 0 || size == 0 || c > 0 ||
            (c == 0 && icon_pack_get16(prev + ICON_PACK_NAME_LEN) >= size) ||
            off < first || off > h->total_len || h->total_len - off < icon_pack_dr_len(size))
            return -EINVAL;
        memcpy(prev, e, sizeof e);
    }
    return sum == h->check ? 0 : -EINVAL;
}

int icon_pack_check(int fd, bool full, icon_pack_hdr_t *h)
{
    uint8_t b[ICON_PACK_HEADER_SIZE];
    int rc = read_at(fd, 0, b, sizeof b);
    off_t end;

    if (rc != 0) return rc;
    if (icon_pack_hdr_get(b, h) != 0 ||
        h->total_len < ICON_PACK_HEADER_SIZE + (uint32_t)h->count * ICON_PACK_ENTRY_SIZE)
        return -EINVAL;
    end = lseek(fd, 0, SEEK_END);
    if (end < 0 || (uint32_t)end != h->total_len) return -EINVAL;
    return full ? check_table(fd, h, icon_pack_check_add(ICON_PACK_CHECK_INIT, b, 16)) : 0;
}

int icon_pack_find(int fd, const icon_pack_hdr_t *h, const char *name, int size,
                   uint32_t *off)
{
    uint8_t e[ICON_PACK_ENTRY_SIZE];
    int lo = 0, hi = (int)h->count - 1;

    if (strlen(name) >= ICON_PACK_NAME_LEN) return -ENOENT;
    while (lo <= hi) {
        int mid = (lo + hi) / 2;
        if (read_at(fd, ICON_PACK_HEADER_SIZE + (uint32_t)mid * ICON_PACK_ENTRY_SIZE, e,
                    sizeof e) != 0)
            return -EIO;
        int c = strcmp(name, (const char *)e);
        if (c == 0) c = size - (int)icon_pack_get16(e + ICON_PACK_NAME_LEN);
        if (c == 0) {
            *off = icon_pack_get32(e + ICON_PACK_NAME_LEN + 4);
            return 0;
        }
        if (c < 0) hi = mid - 1; else lo = mid + 1;
    }
    return -ENOENT;
}

/* The pack of a theme stays open from the first icon resolved or drawn until
 * icon_pack_end(). */
static struct {
    int      fd1;      /* fd + 1, 0 = none */
    uint32_t count;
    uint32_t opens;
} s;

void icon_pack_end(void)
{
    if (s.fd1) close(s.fd1 - 1);
    s.fd1 = 0;
}

/* "<pack path>#<size>:<name>": the pack's path length, size and name. */
static const char *ref_parse(const char *ref, size_t *plen, int *size)
{
    const char *m = strstr(ref, MARK);

    if (!m) return NULL;
    *plen = (size_t)(m - ref) + sizeof MARK - 2;
    for (m += sizeof MARK - 1, *size = 0; *m >= '0' && *m <= '9'; m++)
        *size = *size * 10 + (*m - '0');
    return *m == ':' ? m + 1 : NULL;
}

/* `full` checks everything, as a resolver does before it trusts the pack; the draw
 * of an icon already resolved only needs the light check. */
static int session_open(const char *ref, size_t plen, bool full)
{
    char p[PACK_PATH_MAX];
    icon_pack_hdr_t h;
    int fd, rc;

    if (s.fd1) return 0;
    if (plen >= sizeof p) return -ENAMETOOLONG;
    memcpy(p, ref, plen);
    p[plen] = '\0';
    s.opens++;
    fd = open(p, O_RDONLY);
    if (fd < 0) return -errno;
    rc = icon_pack_check(fd, full, &h);
    if (rc != 0) {
        close(fd);
        return rc;
    }
    s.fd1 = fd + 1;
    s.count = h.count;
    return 0;
}

static int session_find(const char *ref, bool full, uint32_t *off)
{
    size_t plen;
    int size, rc;
    const char *name = ref_parse(ref, &plen, &size);
    icon_pack_hdr_t h = { .count = 0 };

    if (!name) return -EINVAL;
    if ((rc = session_open(ref, plen, full)) != 0) return rc;
    h.count = (uint16_t)s.count;
    return icon_pack_find(s.fd1 - 1, &h, name, size, off);
}

bool icon_pack_has(const char *ref)
{
    uint32_t off;
    return session_find(ref, true, &off) == 0;
}

int icon_pack_ref_open(const char *ref, uint32_t *off)
{
    int rc;

    *off = 0;
    if (!strstr(ref, MARK)) {
        int fd = open(ref, O_RDONLY);
        return fd < 0 ? -errno : fd;
    }
    rc = session_find(ref, false, off);
    if (rc != 0) return rc;
    return lseek(s.fd1 - 1, (off_t)*off, SEEK_SET) == (off_t)*off ? s.fd1 - 1 : -EIO;
}

void icon_pack_ref_done(int fd)
{
    if (fd >= 0 && fd != s.fd1 - 1) close(fd);
}

void icon_pack_uncount(void) { s.opens--; }

unsigned icon_pack_opens(void)
{
    return s.opens;
}
