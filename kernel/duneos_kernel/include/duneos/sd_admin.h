#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/*
 * SETTINGS-05: the decision and the handle ledger behind /dev/sdctl, USB-free and
 * ESP-IDF-free so the host suite runs the shipped code (tests/host/test_sd_admin.c).
 *
 * Unmounting FatFS under an open file frees the FIL the file still points at, so
 * the ledger counts every /sd file and directory handle the kernel can see, and
 * the check refuses an eject, remount or format while any is open. An open that
 * began before the check is counted (sd_admin_hold takes its slot first); one that
 * begins while an operation runs is refused with -EBUSY.
 */

typedef enum {
    SD_ADMIN_EJECT,
    SD_ADMIN_REMOUNT,
    SD_ADMIN_FORMAT,
} sd_admin_op_t;

typedef struct {
    bool     permitted;        /* the caller holds FS_WRITE                   */
    bool     mounted;          /* a FAT volume is mounted on /sd              */
    bool     msc_registered;   /* usb.msc storage holds the boot card         */
    bool     msc_host_owns;    /* the USB host owns the medium                */
    bool     mtp_session;      /* an MTP session is open                      */
    uint32_t open_count;       /* ledger, in-flight opens and closes included */
    bool     op_in_progress;   /* another admin operation is running          */
} sd_admin_state_t;

/* 0, or -EACCES, -ENODEV, -EALREADY, -EBUSY in that precedence; -EINVAL for an
 * unknown op. */
int sd_admin_decide(sd_admin_op_t op, const sd_admin_state_t *st);

/* "/sd" and "/sd/..." only: not "/sdx", not "/data". */
bool sd_admin_path_on_sd(const char *path);

/* The ledger is shared by every task and by the TinyUSB task: the kernel
 * installs a mutex. Without one (boot, host tests) the calls are unguarded. */
void sd_admin_set_lock(void (*lock)(void), void (*unlock)(void));

/* The probe returns 0 when fd answers, else the errno of the failed call. Only EBADF
 * means the descriptor is closed (the supervisor closed it for a dying app and it
 * never reached the wrappers; the check reclaims it); any other errno, such as the
 * EINVAL a FAT fd gives some fcntl commands, keeps it counted. */
void sd_admin_set_fd_probe(int (*probe_errno)(int fd));

/* Read under the ledger lock, in the same critical section that raises the
 * operation flag, so a session cannot open between the two. */
void sd_admin_set_mtp_probe(bool (*session_open)(void));

/* Open side. sd_admin_hold(path): -EBUSY while an operation runs and `path` is on
 * /sd; 1 when it took a slot; 0 for any other path. Pair it with one of
 * sd_admin_fd_bind, sd_admin_dir_bind or sd_admin_release. */
int  sd_admin_hold(const char *path);
void sd_admin_release(int held);

/* fd < 0 is a failed open: the slot is released. A path off /sd (held == 0) drops
 * a stale entry of a reused fd number. -EMFILE when the fd cannot be tracked: the
 * caller closes it and fails the open. sd_admin_dir_bind never fails: a handle past
 * the table is counted in an overflow counter that still blocks an eject, so the
 * ledger adds no opendir limit. */
int sd_admin_fd_bind(int held, int fd);
int sd_admin_dir_bind(int held, const void *dir);

/* Close side: 1 when the handle was counted, and the count then stays raised until
 * sd_admin_release(1) so a close in flight is never missed by the check. */
int sd_admin_fd_unbind(int fd);
int sd_admin_dir_unbind(const void *dir);

/* dup/dup2: newfd is counted when oldfd is. */
int sd_admin_fd_dup(int oldfd, int newfd);

uint32_t sd_admin_open_count(void);
bool     sd_admin_mtp_session(void);

/* Collects open_count, mtp_session and op_in_progress under the lock, decides, and
 * raises the operation flag on success. `st` arrives with the other fields set. */
int  sd_admin_begin(sd_admin_op_t op, sd_admin_state_t *st);
void sd_admin_end(void);

/* The MTP side of the same exclusion: true while an operation runs. */
bool sd_admin_busy(void);

/* Tests only: forget every handle and the operation flag. */
void sd_admin_reset(void);

/* BS_VolLab of a FAT boot sector (`sec` is 512 bytes). 0 and a NUL-terminated,
 * right-trimmed label ("" for none or "NO NAME"); -ENOENT when `sec` is not a FAT
 * boot sector. */
int sd_admin_boot_label(const uint8_t *sec, char out[12]);

/* First partition's start LBA when `sec` is an MBR, else 0. */
uint32_t sd_admin_mbr_first_lba(const uint8_t *sec);
