#include "vfs_attrfs.h"

#include "duneos/osal.h"

#include <errno.h>
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#define ATTRFS_NAME_DIGITS 10  /* INT_MAX, the last pid the kernel hands out */

static osal_spinlock_t s_lock = OSAL_SPINLOCK_INIT;

typedef struct {
    const attrfs_node_t *node;
    int                  pid;
    bool                 in_pid;
    bool                 pid_dir;
    uint8_t              index;
} lookup_t;

static const char *strip(const char *path)
{
    while (*path == '/') path++;
    return path;
}

static bool is_visible(const attrfs_def_t *d, const attrfs_node_t *n)
{
    return n->group == 0 || !d->visible || d->visible(n->group);
}

static bool path_equals(const char *rel, size_t len, const char *node_path)
{
    return strlen(node_path) == len && strncmp(rel, node_path, len) == 0;
}

/* "<digits>" at the start of rel, then end or '/'. */
static bool parse_pid(const char *rel, int *pid, const char **rest)
{
    int64_t v = 0;
    size_t i = 0;
    while (rel[i] >= '0' && rel[i] <= '9' && i < ATTRFS_NAME_DIGITS) v = v * 10 + (rel[i++] - '0');
    if (i == 0 || (rel[i] != '\0' && rel[i] != '/') || v > INT32_MAX) return false;
    *pid  = (int)v;
    *rest = rel + i + (rel[i] == '/' ? 1 : 0);
    return true;
}

static int lookup(const attrfs_def_t *d, const char *path, lookup_t *out)
{
    const char *rel = strip(path);
    size_t      len = strlen(rel);
    while (len > 0 && rel[len - 1] == '/') len--;

    for (uint8_t i = 0; i < d->count; i++) {
        if (!path_equals(rel, len, d->nodes[i].path)) continue;
        if (!is_visible(d, &d->nodes[i])) return -ENOENT;
        memset(out, 0, sizeof(*out));
        out->node  = &d->nodes[i];
        out->index = i;
        return 0;
    }

    int         pid;
    const char *rest;
    if (!d->pid_nodes || !parse_pid(rel, &pid, &rest)) return -ENOENT;
    if (!d->pid_exists || !d->pid_exists(pid)) return -ENOENT;
    memset(out, 0, sizeof(*out));
    out->pid    = pid;
    out->in_pid = true;
    if (*rest == '\0' || (rest[0] == '/' && rest[1] == '\0')) {
        out->pid_dir = true;
        return 0;
    }
    size_t rlen = strlen(rest);
    while (rlen > 0 && rest[rlen - 1] == '/') rlen--;
    for (uint8_t i = 0; i < d->pid_count; i++) {
        if (path_equals(rest, rlen, d->pid_nodes[i].path)) {
            out->node  = &d->pid_nodes[i];
            out->index = i;
            return 0;
        }
    }
    return -ENOENT;
}

static bool is_dir(const lookup_t *l)
{
    return l->pid_dir || (l->node && l->node->kind == ATTRFS_DIR);
}

int attrfs_open(void *ctx, const char *path, int flags, int mode)
{
    (void)mode;
    attrfs_t *fs = ctx;
    lookup_t  l;
    int       rc = lookup(fs->def, path, &l);
    if (rc < 0) return rc;

    bool want_write = (flags & (O_WRONLY | O_RDWR)) != 0;
    if (want_write && is_dir(&l)) return -EISDIR;
    if (want_write && !l.node->writable) return -EACCES;

    int idx = -1;
    osal_critical_enter(&s_lock);
    for (int i = 0; i < ATTRFS_HANDLES; i++) {
        if (!fs->h[i].used) {
            memset(&fs->h[i], 0, sizeof(fs->h[i]));
            fs->h[i].used = 1;
            idx           = i;
            break;
        }
    }
    osal_critical_exit(&s_lock);
    if (idx < 0) return -ENFILE;

    attrfs_handle_t *h = &fs->h[idx];
    h->in_pid = l.in_pid;
    h->node   = l.index;
    h->pid    = l.pid;
    h->write  = want_write;
    if (l.pid_dir) h->node = 0xFF;
    return idx;
}

static attrfs_handle_t *handle_of(attrfs_t *fs, int handle)
{
    if (handle < 0 || handle >= ATTRFS_HANDLES || !fs->h[handle].used) return NULL;
    return &fs->h[handle];
}

static const attrfs_node_t *node_of(const attrfs_t *fs, const attrfs_handle_t *h)
{
    if (h->node == 0xFF) return NULL;
    return h->in_pid ? &fs->def->pid_nodes[h->node] : &fs->def->nodes[h->node];
}

int attrfs_close(void *ctx, int handle)
{
    attrfs_t        *fs = ctx;
    attrfs_handle_t *h  = handle_of(fs, handle);
    if (!h) return -EBADF;
    osal_critical_enter(&s_lock);
    h->used = 0;
    osal_critical_exit(&s_lock);
    return 0;
}

ssize_t attrfs_read(void *ctx, int handle, void *buf, size_t n)
{
    attrfs_t        *fs = ctx;
    attrfs_handle_t *h  = handle_of(fs, handle);
    if (!h) return -EBADF;
    const attrfs_node_t *node = node_of(fs, h);
    if (!node || node->kind == ATTRFS_DIR) return -EISDIR;

    char   line[ATTRFS_LINE_MAX + 1];
    size_t total = 0;
    while (total < n) {
        const bool seq = node->kind == ATTRFS_SEQ;
        uint32_t   at  = (uint32_t)h->pid;
        int len = seq ? fs->def->seq(node->id, &at, line, sizeof(line))
                      : fs->def->line(node->id, h->pid, h->line, line, sizeof(line));
        if (len < 0) return total ? (ssize_t)total : len;
        if (len == 0) break;
        /* The line renders again at each call: a value that shrank since a partial read
         * leaves the offset past its end, and that line is then finished. */
        if ((size_t)len <= h->off) {
            if (seq) h->pid = (int32_t)at;
            h->line++;
            h->off = 0;
            continue;
        }
        size_t take = (size_t)len - h->off;
        if (take > n - total) take = n - total;
        memcpy((char *)buf + total, line + h->off, take);
        total += take;
        h->off = (uint16_t)(h->off + take);
        if (h->off >= (uint16_t)len) {
            if (seq) h->pid = (int32_t)at;
            h->line++;
            h->off = 0;
        }
    }
    return (ssize_t)total;
}

ssize_t attrfs_write(void *ctx, int handle, const void *buf, size_t n)
{
    attrfs_t        *fs = ctx;
    attrfs_handle_t *h  = handle_of(fs, handle);
    if (!h) return -EBADF;
    const attrfs_node_t *node = node_of(fs, h);
    if (!node || !h->write || !fs->def->write) return -EBADF;

    char text[32];
    if (n >= sizeof(text)) return -EINVAL;
    memcpy(text, buf, n);
    size_t len = n;
    while (len > 0 && (text[len - 1] == '\n' || text[len - 1] == '\r' ||
                       text[len - 1] == ' ' || text[len - 1] == '\t'))
        len--;
    text[len] = '\0';
    int rc = fs->def->write(node->id, text, len);
    return rc < 0 ? rc : (ssize_t)n;
}

off_t attrfs_lseek(void *ctx, int handle, off_t off, int whence)
{
    attrfs_t        *fs = ctx;
    attrfs_handle_t *h  = handle_of(fs, handle);
    if (!h) return -EBADF;
    if (whence != SEEK_SET || off != 0) return -ESPIPE;
    h->line = 0;
    h->off  = 0;
    if (!h->in_pid) h->pid = 0;
    return 0;
}

static void fill_stat(struct stat *st, const attrfs_node_t *node, bool dir)
{
    memset(st, 0, sizeof(*st));
    if (dir)
        st->st_mode = S_IFDIR | 0555;
    else
        st->st_mode = S_IFREG | (node->writable ? 0644 : 0444);
}

int attrfs_fstat(void *ctx, int handle, struct stat *st)
{
    attrfs_t        *fs = ctx;
    attrfs_handle_t *h  = handle_of(fs, handle);
    if (!h) return -EBADF;
    const attrfs_node_t *node = node_of(fs, h);
    fill_stat(st, node, node == NULL || node->kind == ATTRFS_DIR);
    return 0;
}

int attrfs_poll(void *ctx, int handle, uint32_t kinds)
{
    (void)ctx; (void)handle;
    return (int)kinds;
}

int attrfs_stat(void *ctx, const char *path, struct stat *st)
{
    attrfs_t *fs = ctx;
    lookup_t  l;
    int       rc = lookup(fs->def, path, &l);
    if (rc < 0) return rc;
    fill_stat(st, l.node, is_dir(&l));
    return 0;
}

/* ----- directories -------------------------------------------------------- */

#define DIR_REL_MAX 40

typedef struct {
    const attrfs_def_t *def;
    char                rel[DIR_REL_MAX];
    uint8_t             idx;
    uint8_t             pidx;
    int                 last_pid;
    bool                pid_dir;
    bool                lists_pids;
    struct dirent       ent;
} attrfs_dir_t;

void *attrfs_opendir(void *ctx, const char *path, int *err)
{
    attrfs_t *fs = ctx;
    lookup_t  l;
    int       rc = lookup(fs->def, path, &l);
    if (rc < 0) {
        *err = -rc;
        return NULL;
    }
    if (!is_dir(&l)) {
        *err = ENOTDIR;
        return NULL;
    }
    const char *rel = strip(path);
    size_t      len = strlen(rel);
    while (len > 0 && rel[len - 1] == '/') len--;
    if (len >= DIR_REL_MAX) {
        *err = ENAMETOOLONG;
        return NULL;
    }
    attrfs_dir_t *d = calloc(1, sizeof(*d));
    if (!d) {
        *err = ENOMEM;
        return NULL;
    }
    d->def = fs->def;
    memcpy(d->rel, rel, len);
    d->pid_dir    = l.pid_dir;
    d->lists_pids = len == 0 && fs->def->pid_nodes != NULL;
    return d;
}

/* The direct child name of `node_path` under `rel`, or NULL. */
static const char *child_name(const char *rel, const char *node_path)
{
    size_t rlen = strlen(rel);
    if (rlen == 0) {
        if (node_path[0] == '\0' || strchr(node_path, '/')) return NULL;
        return node_path;
    }
    if (strncmp(node_path, rel, rlen) != 0 || node_path[rlen] != '/') return NULL;
    const char *name = node_path + rlen + 1;
    if (name[0] == '\0' || strchr(name, '/')) return NULL;
    return name;
}

static struct dirent *emit(attrfs_dir_t *d, const char *name, unsigned char type)
{
    memset(&d->ent, 0, sizeof(d->ent));
    d->ent.d_type = type;
    strncpy(d->ent.d_name, name, sizeof(d->ent.d_name) - 1);
    return &d->ent;
}

struct dirent *attrfs_readdir(void *ctx, void *pdir)
{
    (void)ctx;
    attrfs_dir_t *d = pdir;

    if (d->pid_dir) {
        if (d->pidx >= d->def->pid_count) return NULL;
        const attrfs_node_t *n = &d->def->pid_nodes[d->pidx++];
        return emit(d, n->path, n->kind == ATTRFS_DIR ? DT_DIR : DT_REG);
    }

    while (d->idx < d->def->count) {
        const attrfs_node_t *n = &d->def->nodes[d->idx++];
        if (!is_visible(d->def, n)) continue;
        const char *name = child_name(d->rel, n->path);
        if (name) return emit(d, name, n->kind == ATTRFS_DIR ? DT_DIR : DT_REG);
    }
    if (d->lists_pids) {
        /* The smallest pid above the last one returned: a birth or a death between two
         * reads cannot repeat a pid or skip one that lives throughout. */
        int pid = d->def->pid_next ? d->def->pid_next(d->last_pid) : -1;
        if (pid > d->last_pid) {
            d->last_pid = pid;
            char name[ATTRFS_NAME_DIGITS + 2];
            char *p = name + sizeof(name) - 1;
            *p = '\0';
            do {
                *--p = (char)('0' + pid % 10);
                pid /= 10;
            } while (pid > 0);
            return emit(d, p, DT_DIR);
        }
    }
    return NULL;
}

int attrfs_closedir(void *ctx, void *pdir)
{
    (void)ctx;
    free(pdir);
    return 0;
}
