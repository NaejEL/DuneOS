#include "duneos/mtp_index.h"

#include <errno.h>
#include <string.h>

_Static_assert(sizeof(mtp_rec_t) == MTP_IDX_REC_SIZE, "index record layout");
_Static_assert((MTP_IDX_BUCKETS & (MTP_IDX_BUCKETS - 1)) == 0, "bucket count is a power of two");

#define HANDLE_LIMIT  0xFFFFFFF0u

static unsigned hash_name(uint32_t parent, const char *name)
{
    uint32_t h = 2166136261u;
    for (int i = 0; i < 4; i++) {
        h ^= (parent >> (8 * i)) & 0xFFu;
        h *= 16777619u;
    }
    for (const unsigned char *p = (const unsigned char *)name; *p; p++) {
        h ^= *p;
        h *= 16777619u;
    }
    return (h ^ (h >> 15)) & (MTP_IDX_BUCKETS - 1u);
}

static unsigned hash_parent(uint32_t parent)
{
    return (unsigned)((parent * 2654435761u) >> 16) & (MTP_IDX_BUCKETS - 1u);
}

static bool bit_get(const uint8_t *map, uint32_t slot)
{
    return (map[slot >> 3] >> (slot & 7u)) & 1u;
}

static void bit_set(uint8_t *map, uint32_t slot)
{
    map[slot >> 3] = (uint8_t)(map[slot >> 3] | (1u << (slot & 7u)));
}

static void bit_clear(uint8_t *map, uint32_t slot)
{
    map[slot >> 3] = (uint8_t)(map[slot >> 3] & ~(1u << (slot & 7u)));
}

static bool issued(const mtp_index_t *ix, uint32_t h)
{
    return ix->ops && h >= ix->base && h < ix->next;
}

static int read_slot(mtp_index_t *ix, uint32_t h, mtp_rec_t *rec)
{
    if (ix->ops->read(ix->ctx, h - ix->base, rec, sizeof *rec) < 0) return -EIO;
    if (rec->handle != h) return -ENOENT;
    return 0;
}

void mtp_idx_init(mtp_index_t *ix, const mtp_index_ops_t *primary, void *primary_ctx,
                  const mtp_index_ops_t *fallback, void *fallback_ctx)
{
    memset(ix, 0, sizeof *ix);
    ix->primary = primary;
    ix->primary_ctx = primary_ctx;
    ix->fallback = fallback;
    ix->fallback_ctx = fallback_ctx;
    ix->next = 1;
    ix->base = 1;
}

void mtp_idx_end(mtp_index_t *ix)
{
    if (ix->ops) ix->ops->close(ix->ctx);
    ix->ops = NULL;
    ix->ctx = NULL;
    ix->base = ix->next;
}

int mtp_idx_begin(mtp_index_t *ix)
{
    mtp_idx_end(ix);
    memset(ix->bucket_hash, 0, sizeof ix->bucket_hash);
    memset(ix->bucket_parent, 0, sizeof ix->bucket_parent);
    memset(ix->retired, 0, sizeof ix->retired);
    memset(ix->seen, 0, sizeof ix->seen);

    const mtp_index_ops_t *ops = ix->primary;
    void *ctx = ix->primary_ctx;
    int cap = ops ? ops->open(ctx) : -ENODEV;
    ix->degraded = false;
    if (cap <= 0 && ix->fallback) {
        ops = ix->fallback;
        ctx = ix->fallback_ctx;
        int fcap = ops->open(ctx);
        if (fcap > 0) {
            cap = fcap;
            ix->degraded = true;
        } else if (cap == 0) {
            cap = fcap;
        }
    }
    if (cap <= 0) return cap < 0 ? cap : -ENOSPC;

    ix->ops = ops;
    ix->ctx = ctx;
    ix->cap = (uint32_t)cap > MTP_IDX_MAX_SLOTS ? MTP_IDX_MAX_SLOTS : (uint32_t)cap;
    ix->base = ix->next;
    return 0;
}

bool mtp_idx_active(const mtp_index_t *ix)
{
    return ix->ops != NULL;
}

bool mtp_idx_degraded(const mtp_index_t *ix)
{
    return ix->degraded;
}

int mtp_idx_get(mtp_index_t *ix, uint32_t handle, mtp_rec_t *rec)
{
    if (!issued(ix, handle) || bit_get(ix->retired, handle - ix->base)) return -ENOENT;
    return read_slot(ix, handle, rec);
}

int mtp_idx_alloc(mtp_index_t *ix, uint32_t parent, const char *name, bool is_dir,
                  mtp_rec_t *rec)
{
    if (!ix->ops) return -ENODEV;
    uint32_t slot = ix->next - ix->base;
    if (slot >= ix->cap || ix->next >= HANDLE_LIMIT) return -ENOSPC;

    unsigned hn = hash_name(parent, name);
    unsigned hp = hash_parent(parent);
    memset(rec, 0, sizeof *rec);
    rec->handle = ix->next;
    rec->parent = parent;
    rec->next_hash = ix->bucket_hash[hn] ? ix->base + ix->bucket_hash[hn] - 1u : 0;
    rec->next_sib = ix->bucket_parent[hp] ? ix->base + ix->bucket_parent[hp] - 1u : 0;
    rec->flags = is_dir ? MTP_IDX_F_DIR : 0;
    strncpy(rec->name, name, MTP_NAME_MAX);

    if (ix->ops->write(ix->ctx, slot, rec, sizeof *rec) < 0) return -EIO;
    ix->bucket_hash[hn] = (uint16_t)(slot + 1u);
    ix->bucket_parent[hp] = (uint16_t)(slot + 1u);
    ix->next++;
    return 0;
}

int mtp_idx_lookup(mtp_index_t *ix, uint32_t parent, const char *name, mtp_rec_t *rec)
{
    if (!ix->ops) return -ENOENT;
    unsigned b = hash_name(parent, name);
    uint32_t h = ix->bucket_hash[b] ? ix->base + ix->bucket_hash[b] - 1u : 0;
    for (uint32_t guard = 0; h && guard < ix->cap; guard++) {
        int rc = read_slot(ix, h, rec);
        if (rc < 0) return rc == -EIO ? rc : -ENOENT;
        if (!bit_get(ix->retired, h - ix->base) && rec->parent == parent &&
            strcmp(rec->name, name) == 0)
            return 0;
        if (rec->next_hash >= h) break;
        h = rec->next_hash;
    }
    return -ENOENT;
}

void mtp_idx_retire(mtp_index_t *ix, uint32_t handle)
{
    if (issued(ix, handle)) bit_set(ix->retired, handle - ix->base);
}

void mtp_idx_mark_seen(mtp_index_t *ix, uint32_t handle)
{
    if (issued(ix, handle)) bit_set(ix->seen, handle - ix->base);
}

int mtp_idx_children(mtp_index_t *ix, uint32_t parent, mtp_idx_child_cb visit, void *arg)
{
    if (!ix->ops) return -ENOENT;
    unsigned b = hash_parent(parent);
    uint32_t h = ix->bucket_parent[b] ? ix->base + ix->bucket_parent[b] - 1u : 0;
    mtp_rec_t rec;
    for (uint32_t guard = 0; h && guard < ix->cap; guard++) {
        int rc = read_slot(ix, h, &rec);
        if (rc < 0) return rc == -EIO ? rc : -ENOENT;
        uint32_t slot = h - ix->base;
        if (rec.parent == parent && !bit_get(ix->retired, slot)) {
            bool seen = bit_get(ix->seen, slot);
            bit_clear(ix->seen, slot);
            if (visit(arg, &rec, seen)) bit_set(ix->retired, slot);
        }
        if (rec.next_sib >= h) break;
        h = rec.next_sib;
    }
    return 0;
}

int mtp_idx_path(mtp_index_t *ix, uint32_t handle, const char *root, char *out,
                 size_t cap, mtp_rec_t *leaf)
{
    size_t rl = strlen(root);
    if (rl + 1 > cap) return -ENAMETOOLONG;
    size_t end = cap - 1;
    out[end] = '\0';
    memset(leaf, 0, sizeof *leaf);

    uint32_t h = handle;
    for (int n = 0; h; n++) {
        if (n == MTP_MAX_DEPTH) return -ENAMETOOLONG;
        mtp_rec_t rec;
        int rc = mtp_idx_get(ix, h, &rec);
        if (rc < 0) return rc;
        if (n == 0) *leaf = rec;
        size_t need = strlen(rec.name) + 1;
        if (end < rl + need) return -ENAMETOOLONG;
        end -= need;
        out[end] = '/';
        memcpy(out + end + 1, rec.name, need - 1);
        h = rec.parent;
    }
    memmove(out + rl, out + end, cap - end);
    memcpy(out, root, rl);
    return 0;
}
