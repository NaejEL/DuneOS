#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "sdmmc_cmd.h"

#include "duneos/vfs_backend.h"

/*
 * The native FAT backend (ADR 062, S4): FatFS's own core (ff.c) over the SD card's
 * diskio, with no vfs_fat.c. The card is the one vfs.c brings up, so every sector
 * FatFS reads or writes is one command through sd_transaction_guarded (the bus
 * lock, the host-owns-the-medium refusal, the sd/xfer liveness section).
 *
 * One volume, one instance. The instance is created once and the mount table keeps
 * pointing at it: an eject leaves it with no volume and every call answers
 * -ENOENT, which is what the path meant before the card was there.
 */

typedef struct duneos_fat duneos_fat_t;

typedef struct {
    uint64_t total_bytes;
    uint64_t free_bytes;
    uint32_t cluster_bytes;
    uint8_t  fat_type;        /* 12, 16 or 32; 0 for exFAT or unknown */
} duneos_fat_info_t;

#define DUNEOS_FAT_FILES_MAX 8   /* open files at once, as vfs.c's SD_MAX_FILES gave */

duneos_fat_t *duneos_fat_create(void);

/* 0, -ENODEV when no FAT volume mounts (a blank card, a foreign filesystem, a read
 * error), -ENOMEM when no drive or memory is free, -EBUSY when mounted already. */
int  duneos_fat_mount(duneos_fat_t *fat, sdmmc_card_t *card);

/* Forgets the volume. The caller has refused the operation while a handle is open. */
void duneos_fat_unmount(duneos_fat_t *fat);
bool duneos_fat_mounted(const duneos_fat_t *fat);

/* Reformats the mounted volume and mounts it again. On any failure the volume is
 * unmounted, as `duneos_fat_unmount` leaves it, and the errno says which step. */
int  duneos_fat_format(duneos_fat_t *fat);

/* Formats a card nothing has mounted. */
int  duneos_fat_mkfs_card(sdmmc_card_t *card);

int  duneos_fat_info(duneos_fat_t *fat, duneos_fat_info_t *out);

extern const duneos_vfs_backend_t duneos_fat_backend;
