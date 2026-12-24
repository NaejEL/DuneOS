/*
 * tmpfs_store.h — chunked file storage for /tmp (TMPFS-01, ADR 034 addendum).
 *
 * Pure logic: the allocator and the free-heap probe come in through an ops
 * struct so the host suite compiles this file without ESP-IDF.
 *
 * A file is a singly linked list of fixed chunks. Growing appends a chunk and
 * never copies existing data, so the largest block a file ever asks the heap
 * for is one chunk, whatever the file size. Invariant: every byte of a chunk
 * past the file size is zero, which makes a write after a seek beyond the end
 * read back as a zero-filled gap.
 */
#ifndef DUNEOS_TMPFS_STORE_H
#define DUNEOS_TMPFS_STORE_H

#include <errno.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

/* ioctl(fd, TMPFS_IOC_TRUNCATE, &size_t) shrinks an open /tmp file to that
 * size. The shell uses it to restore a `>>` target after a failed write; the
 * ABI has no ftruncate. */
#define TMPFS_IOC_TRUNCATE 0x7401

/* 2 KiB total per chunk: the CardPuter's largest free internal block is about
 * 31 KiB, so a chunk fits even badly fragmented; a small file wastes at most
 * one chunk; the link costs one pointer per 2 KiB (0.2 %). Smaller chunks
 * multiply the per-block heap header, larger ones fail on a fragmented heap. */
#define TMPFS_CHUNK_BYTES 2048u
#define TMPFS_CHUNK_DATA  (TMPFS_CHUNK_BYTES - 8u)

typedef struct tmpfs_chunk {
    struct tmpfs_chunk *next;
    uint8_t             data[TMPFS_CHUNK_DATA];
} tmpfs_chunk_t;

typedef struct {
    tmpfs_chunk_t *head;
    tmpfs_chunk_t *tail;
    size_t         nchunks;
    size_t         size;
    int            control;
} tmpfs_file_t;

/* SHELL-ARGS-01: the shell's exec-args file is one chunk and must reach the
 * child even when /tmp is full for data. Its first chunk may dip below the
 * reserve while the heap keeps this much; every other chunk follows the rule. */
#define TMPFS_CONTROL_FLOOR (8u * 1024u)

/* The optional pool (RAM-05) is memory that is not heap: its chunks are used first, never
 * consult the reserve, and go back to the pool when released. pool_release returns nonzero when
 * the pointer was the pool's. Both stay NULL where there is no pool. */
typedef struct {
    void  *(*alloc)(size_t size);
    void   (*release)(void *p);
    size_t (*free_bytes)(void);
    size_t reserve;
    void  *(*pool_alloc)(void);
    int    (*pool_release)(void *p);
} tmpfs_store_ops_t;

static inline void tmpfs_chunk_free(const tmpfs_store_ops_t *ops, void *c)
{
    if (ops->pool_release && ops->pool_release(c)) {
        return;
    }
    ops->release(c);
}

/* `.exec_args` or `.exec_args.<decimal digits>` (the name /tmp sees, no slash). */
static inline int tmpfs_name_is_control(const char *name)
{
    static const char base[] = ".exec_args";
    size_t n = sizeof(base) - 1;
    if (strncmp(name, base, n) != 0) {
        return 0;
    }
    if (name[n] == '\0') {
        return 1;
    }
    if (name[n] != '.' || name[n + 1] == '\0') {
        return 0;
    }
    for (const char *p = name + n + 1; *p; p++) {
        if (*p < '0' || *p > '9') {
            return 0;
        }
    }
    return 1;
}

static inline tmpfs_chunk_t *tmpfs_chunk_new(const tmpfs_store_ops_t *ops,
                                             const tmpfs_file_t *f)
{
    if (ops->pool_alloc) {
        tmpfs_chunk_t *p = ops->pool_alloc();
        if (p) {
            memset(p, 0, sizeof(*p));
            return p;
        }
    }
    size_t keep = ops->reserve;
    if (f->control && f->nchunks == 0 && keep > TMPFS_CONTROL_FLOOR) {
        keep = TMPFS_CONTROL_FLOOR;
    }
    if (ops->free_bytes() < sizeof(tmpfs_chunk_t) + keep) {
        return NULL;
    }
    tmpfs_chunk_t *c = ops->alloc(sizeof(*c));
    if (c) {
        memset(c, 0, sizeof(*c));
    }
    return c;
}

/* Chunk number idx, appending zeroed chunks while `grow` is set. NULL when the
 * file is shorter than that and cannot grow (or the allocation failed). */
static inline tmpfs_chunk_t *tmpfs_file_chunk(tmpfs_file_t *f, size_t idx,
                                              const tmpfs_store_ops_t *ops,
                                              int grow)
{
    if (idx < f->nchunks) {
        if (idx == f->nchunks - 1) {
            return f->tail;
        }
        tmpfs_chunk_t *c = f->head;
        for (size_t i = 0; i < idx; i++) {
            c = c->next;
        }
        return c;
    }
    if (!grow) {
        return NULL;
    }
    while (f->nchunks <= idx) {
        tmpfs_chunk_t *c = tmpfs_chunk_new(ops, f);
        if (!c) {
            return NULL;
        }
        if (f->tail) {
            f->tail->next = c;
        } else {
            f->head = c;
        }
        f->tail = c;
        f->nchunks++;
    }
    return f->tail;
}

static inline void tmpfs_file_clear(tmpfs_file_t *f, const tmpfs_store_ops_t *ops)
{
    tmpfs_chunk_t *c = f->head;
    while (c) {
        tmpfs_chunk_t *next = c->next;
        tmpfs_chunk_free(ops, c);
        c = next;
    }
    int control = f->control;
    memset(f, 0, sizeof(*f));
    f->control = control;
}

/* O_TRUNC: empty the file but keep its first chunk, zeroed, until unlink
 * (tmpfs_file_clear). A rewrite then needs no allocation, so a published state
 * file stays writable when free heap is under the reserve (RAM-02). */
static inline void tmpfs_file_reset(tmpfs_file_t *f, const tmpfs_store_ops_t *ops)
{
    tmpfs_chunk_t *head = f->head;
    if (!head) {
        return;
    }
    tmpfs_chunk_t *c = head->next;
    while (c) {
        tmpfs_chunk_t *next = c->next;
        tmpfs_chunk_free(ops, c);
        c = next;
    }
    memset(head, 0, sizeof(*head));
    f->tail = head;
    f->nchunks = 1;
    f->size = 0;
}

/* Shrink to `size`, releasing the chunks past it. Never grows. The bytes of
 * the last kept chunk past `size` are zeroed again (the invariant above). */
static inline void tmpfs_file_truncate(tmpfs_file_t *f, size_t size,
                                       const tmpfs_store_ops_t *ops)
{
    if (size >= f->size) {
        return;
    }
    if (size == 0) {
        tmpfs_file_clear(f, ops);
        return;
    }
    size_t keep = (size + TMPFS_CHUNK_DATA - 1) / TMPFS_CHUNK_DATA;
    tmpfs_chunk_t *last = f->head;
    for (size_t i = 1; i < keep; i++) {
        last = last->next;
    }
    tmpfs_chunk_t *c = last->next;
    while (c) {
        tmpfs_chunk_t *next = c->next;
        tmpfs_chunk_free(ops, c);
        c = next;
    }
    last->next = NULL;
    f->tail = last;
    f->nchunks = keep;
    size_t off = size - (keep - 1) * TMPFS_CHUNK_DATA;
    memset(last->data + off, 0, TMPFS_CHUNK_DATA - off);
    f->size = size;
}

static inline size_t tmpfs_file_read(tmpfs_file_t *f, size_t pos, void *buf, size_t len)
{
    if (pos >= f->size) {
        return 0;
    }
    if (len > f->size - pos) {
        len = f->size - pos;
    }
    size_t done = 0;
    tmpfs_chunk_t *c = NULL;
    size_t idx = pos / TMPFS_CHUNK_DATA;
    while (done < len) {
        c = c ? c->next : tmpfs_file_chunk(f, idx, NULL, 0);
        size_t off = (pos + done) % TMPFS_CHUNK_DATA;
        size_t n = TMPFS_CHUNK_DATA - off;
        if (n > len - done) {
            n = len - done;
        }
        memcpy((uint8_t *)buf + done, c->data + off, n);
        done += n;
    }
    return done;
}

/* Bytes written (possibly fewer than len), or 0 with *err set when none could
 * be. A short count leaves the file consistent: size covers exactly the bytes
 * that landed. */
static inline size_t tmpfs_file_write(tmpfs_file_t *f, size_t pos, const void *buf,
                                      size_t len, const tmpfs_store_ops_t *ops,
                                      int *err)
{
    size_t done = 0;
    *err = 0;
    while (done < len) {
        size_t abs = pos + done;
        tmpfs_chunk_t *c = tmpfs_file_chunk(f, abs / TMPFS_CHUNK_DATA, ops, 1);
        if (!c) {
            break;
        }
        size_t off = abs % TMPFS_CHUNK_DATA;
        size_t n = TMPFS_CHUNK_DATA - off;
        if (n > len - done) {
            n = len - done;
        }
        memcpy(c->data + off, (const uint8_t *)buf + done, n);
        done += n;
    }
    if (done > 0 && pos + done > f->size) {
        f->size = pos + done;
    }
    if (done < len && done == 0) {
        *err = ENOSPC;
    }
    return done;
}

#endif
