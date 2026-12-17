#pragma once

/*
 * What the native VFS asks of a filesystem or device backend (ADR 062).
 *
 * Only the member the pure core calls is declared here: the fd table closes a
 * handle through it. S1 adds the rest of the contract (open, read, write,
 * lseek, fstat, ioctl, readiness, directory ops) next to its first caller.
 * Error convention (ADR 001): 0 on success, -errno on failure.
 */
typedef struct duneos_vfs_backend {
    const char *name;
    int (*close)(void *ctx, int handle);
} duneos_vfs_backend_t;
