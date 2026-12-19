#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "duneos/osal.h"
#include "duneos/vfs_backend.h"

/*
 * The native VFS fd table (ADR 062). One table for every task, as ADR 059
 * relies on. Pure: no ESP-IDF, no heap. All storage is in the table struct.
 *
 * An fd names an open file; dup and dup2 make two fds name the same one, and
 * the backend sees one close, when the last of them closes. The table lock is
 * a short critical section and is never held across a backend call.
 */

/* The app ABI freezes FD_SETSIZE at 64 (socket.h). */
#define DUNEOS_VFS_FD_MAX 64

typedef struct {
    const duneos_vfs_backend_t *backend;
    void                       *ctx;
    int                         handle;   /* the backend's own handle */
} duneos_vfs_target_t;

typedef struct {
    duneos_vfs_target_t target;
    int                 refs;             /* 0 = the slot is free */
} duneos_vfs_file_t;

typedef struct {
    osal_spinlock_t   lock;
    int8_t            file_of[DUNEOS_VFS_FD_MAX];   /* fd -> index in files, -1 = free */
    uint64_t          cloexec;                      /* bit fd: FD_CLOEXEC, a property of the fd, not of the file */
    duneos_vfs_file_t files[DUNEOS_VFS_FD_MAX];
} duneos_vfs_fdtable_t;

void duneos_vfs_fdtable_init(duneos_vfs_fdtable_t *t);

/* Lowest free fd for a new open file; -EMFILE when all are taken, -EINVAL for
 * a missing backend. */
int duneos_vfs_fd_alloc(duneos_vfs_fdtable_t *t, const duneos_vfs_target_t *target);

/* -EBADF for an fd out of range or not open. */
int duneos_vfs_fd_get(duneos_vfs_fdtable_t *t, int fd, duneos_vfs_target_t *out);

/* Frees the fd; the backend's close runs, outside the lock, only when no other
 * fd names the same file, and its result is returned. -EBADF as above. */
int duneos_vfs_fd_close(duneos_vfs_fdtable_t *t, int fd);

/* F_DUPFD: the lowest free fd at or above `min_fd`. -EBADF, -EINVAL when
 * `min_fd` is outside the table, -EMFILE when none is free from there up. */
int duneos_vfs_fd_dup(duneos_vfs_fdtable_t *t, int fd, int min_fd);

/* The FD_CLOEXEC flag of an fd: 0 or 1, -EBADF when it is not open. It is
 * recorded and reported, nothing here ever execs; every new fd (open, dup,
 * dup2) starts without it. */
int duneos_vfs_fd_get_cloexec(duneos_vfs_fdtable_t *t, int fd);
int duneos_vfs_fd_set_cloexec(duneos_vfs_fdtable_t *t, int fd, bool on);

/* Makes `newfd` name the file `oldfd` names, closing what `newfd` named
 * (that close's result is dropped, as POSIX does). `oldfd == newfd` is a
 * no-op. Returns `newfd`; -EBADF when either is out of range or `oldfd` is
 * not open. */
int duneos_vfs_fd_dup2(duneos_vfs_fdtable_t *t, int oldfd, int newfd);

/* How many fds are open. */
int duneos_vfs_fd_count(duneos_vfs_fdtable_t *t);

/*
 * The fds, as a bit mask, whose file belongs to `backend` and whose backend
 * handle `match` accepts. `match` runs under the table lock and must not block
 * or allocate. `isr` takes the lock the way an interrupt handler may: a driver
 * raising readiness from an ISR finds its fds here (RAM-02: no heap).
 */
uint64_t duneos_vfs_fd_mask(duneos_vfs_fdtable_t *t, const duneos_vfs_backend_t *backend,
                            bool (*match)(int handle, void *ctx), void *ctx, bool isr);
