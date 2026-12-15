#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/*
 * MTP-02: the object index, USB-free and allocation-free.
 *
 * An MTP handle must name the same object for a whole session. The records
 * therefore live in storage the caller supplies (a file on /data, or a small
 * RAM store as a fallback), one fixed-size record per handle, and are written
 * once, at the slot the handle names, and never rewritten: LittleFS rewrites
 * the whole tail of a file for a write in its middle. What changes after a
 * record exists (retired, seen by the listing under way) is two bitmaps in RAM.
 *
 * Handles are issued upward only, and the counter survives a session, so a
 * handle is never given to a second object and a stale one from an earlier
 * session is below the base of the current one. Past the capacity, objects
 * are refused, never evicted.
 */

#define MTP_NAME_MAX     63          /* UTF-8 bytes; longer names are not listed */
#define MTP_PATH_MAX     192
#define MTP_MAX_DEPTH    8

#define MTP_IDX_MAX_SLOTS  4096u
#define MTP_IDX_BUCKETS    128u

#define MTP_IDX_F_DIR      0x01u

typedef struct {
    uint32_t handle;
    uint32_t parent;           /* 0 = the root of the storage */
    uint32_t next_hash;        /* older record of the same (parent, name) bucket */
    uint32_t next_sib;         /* older record of the same parent bucket */
    uint8_t  flags;
    char     name[MTP_NAME_MAX + 1];
    uint8_t  pad[3];
} mtp_rec_t;

#define MTP_IDX_REC_SIZE  84u

typedef struct {
    /* Empties the storage and returns its capacity in records, or -errno. */
    int  (*open)(void *ctx);
    int  (*read)(void *ctx, uint32_t slot, void *rec, size_t len);
    int  (*write)(void *ctx, uint32_t slot, const void *rec, size_t len);
    void (*close)(void *ctx);
} mtp_index_ops_t;

typedef struct {
    const mtp_index_ops_t *primary;
    void                  *primary_ctx;
    const mtp_index_ops_t *fallback;
    void                  *fallback_ctx;
    const mtp_index_ops_t *ops;        /* the one open, NULL between sessions */
    void                  *ctx;
    bool                   degraded;

    uint32_t base;                     /* first handle of this session */
    uint32_t next;                     /* next handle to issue */
    uint32_t cap;

    uint16_t bucket_hash[MTP_IDX_BUCKETS];
    uint16_t bucket_parent[MTP_IDX_BUCKETS];
    uint8_t  retired[MTP_IDX_MAX_SLOTS / 8];
    uint8_t  seen[MTP_IDX_MAX_SLOTS / 8];
} mtp_index_t;

void mtp_idx_init(mtp_index_t *ix, const mtp_index_ops_t *primary, void *primary_ctx,
                  const mtp_index_ops_t *fallback, void *fallback_ctx);

/* Starts a session: empties the storage, falls back when the primary cannot be
 * opened. 0 or -errno when neither opens. */
int  mtp_idx_begin(mtp_index_t *ix);

/* Ends it: every handle issued so far stops resolving. */
void mtp_idx_end(mtp_index_t *ix);

bool mtp_idx_active(const mtp_index_t *ix);
bool mtp_idx_degraded(const mtp_index_t *ix);

/* 0, -ENOENT (never issued, retired, or the record does not match: fail
 * closed) or -EIO. */
int  mtp_idx_get(mtp_index_t *ix, uint32_t handle, mtp_rec_t *rec);

/* -ENOSPC past the capacity. */
int  mtp_idx_alloc(mtp_index_t *ix, uint32_t parent, const char *name, bool is_dir,
                   mtp_rec_t *rec);

/* Live record named `name` under `parent`; -ENOENT when none. */
int  mtp_idx_lookup(mtp_index_t *ix, uint32_t parent, const char *name, mtp_rec_t *rec);

void mtp_idx_retire(mtp_index_t *ix, uint32_t handle);
void mtp_idx_mark_seen(mtp_index_t *ix, uint32_t handle);

/* Walks the live children of `parent`, newest first, and clears their seen
 * mark. `visit` gets the record and whether the listing saw it; returning
 * non-zero retires it. */
typedef int (*mtp_idx_child_cb)(void *arg, const mtp_rec_t *rec, bool seen);
int  mtp_idx_children(mtp_index_t *ix, uint32_t parent, mtp_idx_child_cb visit, void *arg);

/* Builds "root/a/b" for `handle`; `leaf` receives its record. At most
 * MTP_MAX_DEPTH + 1 record reads. -ENOENT when it or an ancestor is retired. */
int  mtp_idx_path(mtp_index_t *ix, uint32_t handle, const char *root, char *out,
                  size_t cap, mtp_rec_t *leaf);
