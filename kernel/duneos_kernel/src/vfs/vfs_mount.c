#include "duneos/vfs_mount.h"

#include <errno.h>
#include <string.h>

static bool point_valid(const char *p)
{
    if (!p || p[0] != '/') return false;
    if (p[1] == '\0') return true;
    size_t n = strlen(p);
    if (n >= DUNEOS_VFS_MOUNT_PATH_MAX || p[n - 1] == '/') return false;

    for (const char *c = p + 1; *c;) {
        const char *end = strchr(c, '/');
        size_t len = end ? (size_t)(end - c) : strlen(c);
        if (len == 0) return false;
        if (len == 1 && c[0] == '.') return false;
        if (len == 2 && c[0] == '.' && c[1] == '.') return false;
        if (!end) break;
        c = end + 1;
    }
    return true;
}

static int find(const duneos_vfs_mounts_t *t, const char *path)
{
    for (int i = 0; i < t->count; i++)
        if (strcmp(t->m[i].path, path) == 0) return i;
    return -1;
}

void duneos_vfs_mounts_init(duneos_vfs_mounts_t *t)
{
    memset(t, 0, sizeof(*t));
}

int duneos_vfs_mount(duneos_vfs_mounts_t *t, const char *path,
                     const duneos_vfs_backend_t *backend, void *ctx)
{
    if (!point_valid(path) || !backend) return -EINVAL;
    if (find(t, path) >= 0) return -EEXIST;
    if (t->count >= DUNEOS_VFS_MOUNT_MAX) return -ENOSPC;

    /* Filled before it is counted: a call on another core, or ESP-IDF's startup
     * log, resolves paths while the boot code mounts. */
    duneos_vfs_mount_t *m = &t->m[t->count];
    strcpy(m->path, path);
    m->backend = backend;
    m->ctx     = ctx;
    __atomic_store_n(&t->count, t->count + 1, __ATOMIC_RELEASE);
    return 0;
}

int duneos_vfs_unmount(duneos_vfs_mounts_t *t, const char *path)
{
    int i = path ? find(t, path) : -1;
    if (i < 0) return -ENOENT;

    memmove(&t->m[i], &t->m[i + 1], (size_t)(t->count - i - 1) * sizeof(t->m[0]));
    t->count--;
    memset(&t->m[t->count], 0, sizeof(t->m[0]));
    return 0;
}

int duneos_vfs_resolve(const duneos_vfs_mounts_t *t, const char *path,
                       duneos_vfs_match_t *out)
{
    if (!path || path[0] != '/') return -EINVAL;

    const duneos_vfs_mount_t *best = NULL;
    size_t best_len = 0;

    const int count = __atomic_load_n(&t->count, __ATOMIC_ACQUIRE);
    for (int i = 0; i < count; i++) {
        const duneos_vfs_mount_t *m = &t->m[i];
        size_t len = strlen(m->path);
        bool root = len == 1;
        if (!root) {
            if (strncmp(path, m->path, len) != 0) continue;
            if (path[len] != '\0' && path[len] != '/') continue;
        }
        if (!best || len > best_len) {
            best = m;
            best_len = len;
        }
    }
    if (!best) return -ENOENT;

    out->mount = best;
    if (best_len == 1 || best->backend->whole_path)
        out->rest = path;
    else
        out->rest = path[best_len] ? path + best_len : "/";
    return 0;
}

int duneos_vfs_mounts_list(const duneos_vfs_mounts_t *t, duneos_vfs_mount_t *out, int max)
{
    for (int i = 0; i < t->count && i < max; i++) out[i] = t->m[i];
    return t->count;
}

bool duneos_vfs_mount_live(const duneos_vfs_mount_t *m)
{
    return !m->backend->mounted || m->backend->mounted(m->ctx);
}

const duneos_vfs_mount_t *duneos_vfs_mounts_nth(const duneos_vfs_mounts_t *t, unsigned idx)
{
    const int count = __atomic_load_n(&t->count, __ATOMIC_ACQUIRE);
    for (int i = 0; i < count; i++) {
        const duneos_vfs_mount_t *m = &t->m[i];
        if (strncmp(m->path, "/dev/", 5) == 0 || !duneos_vfs_mount_live(m)) continue;
        if (idx-- == 0) return m;
    }
    return NULL;
}
