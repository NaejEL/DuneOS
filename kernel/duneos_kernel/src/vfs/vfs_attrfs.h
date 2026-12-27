#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "duneos/vfs_backend.h"

/*
 * The engine behind /sys and /proc: a read-mostly tree of text attributes (ADR 019
 * addendum, ADR 084). Pure: no ESP-IDF, no heap but one calloc per open directory.
 *
 * The tree is a const table in flash. A file is a list of lines a provider renders on
 * demand into the reader's buffer, so nothing is cached and the only state is one small
 * handle per open file. The one dynamic shape is /proc's <pid>/ directories: `pid_nodes`
 * are the leaves under every pid `pid_exists` accepts.
 */

#define ATTRFS_DIR   0
#define ATTRFS_FILE  1
#define ATTRFS_SEQ   2       /* a file read through a cursor, not by line number */

/* The longest line a provider may return, NUL excluded. */
#define ATTRFS_LINE_MAX  127

#define ATTRFS_HANDLES   6

typedef struct {
    const char *path;       /* below the mount point, no slash at either end; "" is the root */
    uint8_t     kind;       /* ATTRFS_* */
    uint8_t     group;      /* 0: always there; otherwise def->visible(group) decides */
    uint8_t     id;         /* handed back to the provider */
    uint8_t     writable;
} attrfs_node_t;

typedef struct {
    const attrfs_node_t *nodes;
    uint8_t              count;
    const attrfs_node_t *pid_nodes;     /* leaves of <pid>/, NULL when the tree has none */
    uint8_t              pid_count;
    bool (*visible)(uint8_t group);
    /* Line `idx` of file `id` into buf (n bytes, at most ATTRFS_LINE_MAX + 1): its length
     * (>0, the newline included), 0 past the last line, or -errno. */
    int  (*line)(uint8_t id, int pid, unsigned idx, char *buf, size_t n);
    /* The text of an ATTRFS_SEQ file at *at, 0 to begin; it moves *at past that text. Same
     * return as `line`. */
    int  (*seq)(uint8_t id, uint32_t *at, char *buf, size_t n);
    /* One write of `n` bytes of text (NUL-terminated, trailing whitespace cut): 0 or -errno. */
    int  (*write)(uint8_t id, const char *text, size_t n);
    bool (*pid_exists)(int pid);
    int  (*pid_next)(int after);        /* the smallest pid above `after`, -1 when none */
} attrfs_def_t;

typedef struct {
    uint8_t  used;
    uint8_t  in_pid;
    uint8_t  node;
    uint8_t  write;
    uint16_t line;
    uint16_t off;
    int32_t  pid;                       /* or an ATTRFS_SEQ file's cursor */
} attrfs_handle_t;

typedef struct {
    const attrfs_def_t *def;
    attrfs_handle_t     h[ATTRFS_HANDLES];
} attrfs_t;

int     attrfs_open(void *ctx, const char *path, int flags, int mode);
int     attrfs_close(void *ctx, int handle);
ssize_t attrfs_read(void *ctx, int handle, void *buf, size_t n);
ssize_t attrfs_write(void *ctx, int handle, const void *buf, size_t n);
off_t   attrfs_lseek(void *ctx, int handle, off_t off, int whence);
int     attrfs_fstat(void *ctx, int handle, struct stat *st);
int     attrfs_poll(void *ctx, int handle, uint32_t kinds);
int     attrfs_stat(void *ctx, const char *path, struct stat *st);
void   *attrfs_opendir(void *ctx, const char *path, int *err);
struct dirent *attrfs_readdir(void *ctx, void *dir);
int     attrfs_closedir(void *ctx, void *dir);

#define ATTRFS_BACKEND(backend_name)                 \
    {                                                \
        .name     = (backend_name),                  \
        .open     = attrfs_open,                     \
        .close    = attrfs_close,                    \
        .read     = attrfs_read,                     \
        .write    = attrfs_write,                    \
        .lseek    = attrfs_lseek,                    \
        .fstat    = attrfs_fstat,                    \
        .poll     = attrfs_poll,                     \
        .stat     = attrfs_stat,                     \
        .opendir  = attrfs_opendir,                  \
        .readdir  = attrfs_readdir,                  \
        .closedir = attrfs_closedir,                 \
    }
