#pragma once

#include "board_config.h"   /* DUNEOS_HAS_SD (authoritative; default below) */
#include "duneos/sd_slot.h"
#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>

/* Match vfs.c: a board that omits DUNEOS_HAS_SD is treated as "SD present", so
 * this header and vfs.c agree on whether duneos_vfs_mount_sd() is declared —
 * regardless of include order in the translation unit. */
#ifndef DUNEOS_HAS_SD
#define DUNEOS_HAS_SD 1
#endif

/*
 * DuneOS VFS initialisation.
 *
 * Mount points after duneos_vfs_init():
 *   /      — LittleFS on the 'sysbin' partition, the root FS (always, fatal if
 *            missing). Holds /bin, /etc, /share, /init.yaml.
 *   /sd    — FatFS on SD card (optional, see DUNEOS_HAS_SD in board_config.h)
 *   /tmp   — RAM-backed ephemeral storage
 *   /dev   — device files (uart, gpio, spi, i2c, …)
 * /sd, /tmp, /dev are overlay sub-mounts (longest-prefix match wins); every
 * other path resolves to the root LittleFS.
 */
/* All of these return 0 on success, -errno on failure (ADR 001). */
int duneos_vfs_init(void);
int duneos_vfs_deinit(void);

/* Mount/unmount individual filesystems (called internally by duneos_vfs_init) */
int duneos_vfs_mount_flash(void);
#if DUNEOS_HAS_SD
int duneos_vfs_mount_sd(void);
#endif
int duneos_vfs_mount_tmp(void);
int duneos_vfs_mount_dev(void);

/* Runtime availability queries */
bool duneos_vfs_flash_available(void);
bool duneos_vfs_data_available(void);
bool duneos_vfs_sd_available(void);

/*
 * List active VFS mount points (e.g. "/", "/sd", "/tmp", "/dev").
 * Copies up to `max` mount paths into `out` (each slot is char[32]).
 * Returns the count written.
 */
int duneos_vfs_list_mounts(char (*out)[32], int max);

/* Total + free bytes of the filesystem backing `path` (for `df`). 0 on success,
 * -errno (e.g. -ENODEV for /tmp, /dev which have no block accounting). */
int duneos_fs_info(const char *path, uint64_t *total, uint64_t *freeb);

/*
 * The mounted card, or NULL. The USB MSC driver reads and writes its raw sectors.
 */
duneos_sd_medium_t *duneos_vfs_get_sd_card(void);

#if DUNEOS_HAS_SD
/*
 * USB-04: the SD command-stream lock. The MSC task takes it for one sector
 * transfer; 0 on success, -ETIMEDOUT when not free within timeout_ms, -ENODEV
 * before the SD mount. Never wait forever on it.
 */
int  duneos_vfs_sd_bus_lock(uint32_t timeout_ms);
void duneos_vfs_sd_bus_unlock(void);

/* The same lock around the commands of the slot's driver (sd_slot.h): a token for
 * leave, or -EBUSY while the USB host owns the medium, -ETIMEDOUT. The task that holds
 * duneos_vfs_sd_bus_lock passes. */
int  duneos_vfs_sd_enter(void);
void duneos_vfs_sd_leave(int entered);

/* A write the card refused: named in klog once per mount, and in `sd info`. */
void duneos_vfs_sd_write_failed(unsigned cmd, int err, uint16_t status, uint32_t arg);

/* SD-WAKE-01: before a restart, wait (300 ms at most) for the SD command in flight to
 * end and keep the lock, so the reset never cuts a transfer. Idempotent; does nothing
 * when the liveness guard is the one rebooting. Runs as a shutdown handler. */
void duneos_vfs_sd_quiesce(void);

/* The USB driver says whether the host owns the medium (Q3). Until one is set
 * the device owns it. */
void duneos_vfs_sd_set_host_probe(bool (*host_owns_medium)(void));

/*
 * SETTINGS-05 (ADR 055): run-time eject, remount and format of /sd, 0 or -errno.
 * format takes a normalized volume label or NULL, and also runs on a card that is
 * present but not mounted (SDTOOL-01; -ENODEV only when no card answers).
 * Callers have already passed sd_admin_begin(): these only act. None of them
 * frees the SPI bus. duneos_vfs_sd_info fills the /dev/sdctl info struct and
 * issues no SD command while the USB host owns the medium.
 */
struct sdctl_info;
void duneos_vfs_sd_info(struct sdctl_info *out);

/* The card as last seen, for what lists disks: no command goes to it. It stays known after an unmount,
 * as a disk does on Linux, until a mount finds none. False when there is none. */
typedef struct {
    uint64_t bytes;
    uint64_t part_bytes;        /* its first partition, or the whole card without a partition table */
    char     name[8];           /* from the CID */
    bool     ro;                /* write protected by its own setting */
} duneos_sd_seen_t;
bool duneos_vfs_sd_card(duneos_sd_seen_t *out);
int  duneos_vfs_sd_eject(void);
int  duneos_vfs_sd_remount(void);
int  duneos_vfs_sd_format(const char *label);
bool duneos_vfs_sd_mounted(void);
/* True when /sd is mounted but the card no longer answers a status command (it
 * was pulled): a remount then replaces the mount instead of refusing with
 * EALREADY. Defined on an SDMMC board only (the SPI host keeps its behaviour). */
bool duneos_vfs_sd_card_gone(void);
/* Total and free bytes of the FAT volume; -ENODEV when none is mounted. */
int  duneos_vfs_sd_space(uint64_t *total, uint64_t *free_bytes);
bool duneos_vfs_sd_msc_registered(void);
bool duneos_vfs_sd_host_owns(void);
#endif

/*
 * Q3: -EBUSY while the USB host owns the SD medium and `path` is on /sd, 0
 * otherwise (always 0 on a board without SD). Until the app-facing wrappers
 * call it, an app sees the refusal as EIO (FatFS folds a diskio failure).
 */
int duneos_vfs_path_busy(const char *path);

/*
 * First-boot provisioning: copy embedded firmware blobs to /bin/.
 * No-op when g_duneos_blob_count == 0 (no blobs embedded at build time).
 * Skips individual files that already exist on flash.
 */
int duneos_vfs_provision_flash(void);

/*
 * Firmware blob descriptor — defined in the generated blobs_gen.c.
 * Each blob corresponds to a .dap file embedded via COMPONENT_EMBED_FILES.
 */
typedef struct {
    const char    *name;
    const uint8_t *data;
    size_t         size;
} duneos_blob_entry_t;

extern const duneos_blob_entry_t g_duneos_blobs[];
extern const int                 g_duneos_blob_count;
