/*
 * The native FAT backend (ADR 062, stage S4). See duneos/vfs_fat.h.
 *
 * What it does follows esp_vfs_fat's vfs_fat.c, which it replaces: the same
 * FRESULT-to-errno table, open flags, stat, and eight open files, and the same
 * lack of an ftruncate, a link or a seekdir.
 */

#include "duneos/vfs_fat.h"

#include <errno.h>
#include <dirent.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <string.h>

#include "diskio_impl.h"
#include "ff.h"

#include "duneos/klog.h"
#include "duneos/osal.h"
#include "vfs_fat_map.h"

#define FAT_MKFS_ALLOC_UNIT   (16u * 1024u)
#define FAT_MKFS_WORK_BYTES   4096u
#define FAT_PATH_MAX          (FILENAME_MAX + 3)

typedef struct {
    FIL fil;
    int flags;     /* O_APPEND | O_ACCMODE */
} fat_slot_t;

typedef struct {
    FF_DIR        dir;
    FILINFO       info;
    struct dirent ent;
} fat_dirh_t;

struct duneos_fat {
    osal_mutex_t   lock;      /* the slot table and the two path buffers */
    FATFS         *fs;
    duneos_sd_medium_t *card;
    BYTE           pdrv;
    bool           ready;
    fat_slot_t    *slots[DUNEOS_FAT_FILES_MAX];
    char           drive[3];
    char           path[2][FAT_PATH_MAX];
};

duneos_fat_t *duneos_fat_create(void)
{
    duneos_fat_t *fat = calloc(1, sizeof(*fat));
    if (!fat) return NULL;
    fat->lock = osal_mutex_create();
    if (!fat->lock) {
        free(fat);
        return NULL;
    }
    return fat;
}

/* ---- disk ---------------------------------------------------------------- */

static duneos_sd_medium_t *s_disk[FF_VOLUMES];

static DSTATUS disk_state(BYTE pdrv)
{
    return s_disk[pdrv]->read_only ? STA_PROTECT : 0;
}

static DSTATUS disk_start(BYTE pdrv)
{
    return s_disk[pdrv]->status(s_disk[pdrv]) == 0 ? disk_state(pdrv) : STA_NOINIT;
}

static DRESULT disk_get(BYTE pdrv, BYTE *buf, DWORD sector, UINT count)
{
    return s_disk[pdrv]->read(s_disk[pdrv], buf, sector, count) == 0 ? RES_OK : RES_ERROR;
}

static DRESULT disk_put(BYTE pdrv, const BYTE *buf, DWORD sector, UINT count)
{
    return s_disk[pdrv]->write(s_disk[pdrv], buf, sector, count) == 0 ? RES_OK : RES_ERROR;
}

static DRESULT disk_control(BYTE pdrv, BYTE cmd, void *buf)
{
    switch (cmd) {
    case CTRL_SYNC:        return RES_OK;      /* a write returns once the card has stored it */
    case GET_SECTOR_COUNT: *(DWORD *)buf = (DWORD)s_disk[pdrv]->sectors; return RES_OK;
    case GET_SECTOR_SIZE:  *(WORD *)buf = (WORD)s_disk[pdrv]->sector_size; return RES_OK;
    default:               return RES_ERROR;
    }
}

static void disk_register(BYTE pdrv, duneos_sd_medium_t *card)
{
    static const ff_diskio_impl_t impl = {
        .init = disk_start, .status = disk_state, .read = disk_get, .write = disk_put,
        .ioctl = disk_control,
    };
    s_disk[pdrv] = card;
    ff_diskio_register(pdrv, &impl);
}

/* ---- volume -------------------------------------------------------------- */

bool duneos_fat_mounted(const duneos_fat_t *fat)
{
    return fat->ready;
}

static void drive_name(char out[3], BYTE pdrv)
{
    out[0] = (char)('0' + pdrv);
    out[1] = ':';
    out[2] = '\0';
}

static int drive_free(duneos_fat_t *fat)
{
    for (int i = 0; i < DUNEOS_FAT_FILES_MAX; i++) {
        free(fat->slots[i]);
        fat->slots[i] = NULL;
    }
    f_mount(NULL, fat->drive, 0);
    ff_diskio_unregister(fat->pdrv);
    free(fat->fs);
    fat->fs    = NULL;
    fat->card  = NULL;
    fat->ready = false;
    return 0;
}

int duneos_fat_mount(duneos_fat_t *fat, duneos_sd_medium_t *card)
{
    osal_mutex_lock(fat->lock);
    int rc = 0;
    BYTE pdrv = FF_DRV_NOT_USED;

    if (fat->ready) {
        rc = -EBUSY;
    } else if (ff_diskio_get_drive(&pdrv) != ESP_OK || pdrv == FF_DRV_NOT_USED) {
        rc = -ENOMEM;
    } else if (!(fat->fs = calloc(1, sizeof(FATFS)))) {
        rc = -ENOMEM;
    } else {
        fat->pdrv = pdrv;
        fat->card = card;
        drive_name(fat->drive, pdrv);
        disk_register(pdrv, card);
        FRESULT fr = f_mount(fat->fs, fat->drive, 1);
        if (fr != FR_OK) {
            klog_w("duneos/fat", "no FAT volume mounted: %s", fr == FR_NO_FILESYSTEM ? "none found"
                   : fr == FR_DISK_ERR || fr == FR_NOT_READY ? "the card does not read" : "FatFS refused");
            drive_free(fat);
            rc = -ENODEV;
        } else {
            fat->ready = true;
        }
    }
    osal_mutex_unlock(fat->lock);
    return rc;
}

void duneos_fat_unmount(duneos_fat_t *fat)
{
    osal_mutex_lock(fat->lock);
    if (fat->fs) drive_free(fat);
    osal_mutex_unlock(fat->lock);
}

static int mkfs_drive(BYTE pdrv, const duneos_sd_medium_t *card)
{
    uint8_t *work = malloc(FAT_MKFS_WORK_BYTES);
    if (!work) return -ENOMEM;

    const MKFS_PARM opt = {
        FM_ANY, 2, 0, 0,
        duneos_fat_alloc_unit(card->sector_size, FAT_MKFS_ALLOC_UNIT),
    };
    char drv[3];
    drive_name(drv, pdrv);
    FRESULT fr = f_mkfs(drv, &opt, work, FAT_MKFS_WORK_BYTES);
    free(work);
    return fr == FR_OK ? 0 : -EIO;
}

int duneos_fat_format(duneos_fat_t *fat)
{
    osal_mutex_lock(fat->lock);
    int rc = -ENODEV;
    if (fat->ready) {
        fat->ready = false;
        for (int i = 0; i < DUNEOS_FAT_FILES_MAX; i++) {
            free(fat->slots[i]);
            fat->slots[i] = NULL;
        }
        rc = f_mount(NULL, fat->drive, 0) == FR_OK ? mkfs_drive(fat->pdrv, fat->card) : -EIO;
        if (rc == 0) {
            if (f_mount(fat->fs, fat->drive, 1) == FR_OK) fat->ready = true;
            else rc = -EIO;
        }
        if (rc != 0) drive_free(fat);
    }
    osal_mutex_unlock(fat->lock);
    return rc;
}

int duneos_fat_mkfs_card(duneos_sd_medium_t *card)
{
    BYTE pdrv = FF_DRV_NOT_USED;
    if (ff_diskio_get_drive(&pdrv) != ESP_OK || pdrv == FF_DRV_NOT_USED) return -ENOMEM;
    disk_register(pdrv, card);
    int rc = mkfs_drive(pdrv, card);
    ff_diskio_unregister(pdrv);
    return rc;
}

int duneos_fat_info(duneos_fat_t *fat, duneos_fat_info_t *out)
{
    osal_mutex_lock(fat->lock);
    int rc = -ENODEV;
    if (fat->ready) {
        FATFS *fs = NULL;
        DWORD free_clusters = 0;
        FRESULT fr = f_getfree(fat->drive, &free_clusters, &fs);
        if (fr != FR_OK || !fs) {
            rc = fr == FR_OK ? -EIO : duneos_fat_errno(fr);
        } else {
            uint64_t sector = FF_MIN_SS;
#if FF_MAX_SS != FF_MIN_SS
            sector = fs->ssize;
#endif
            out->total_bytes   = (uint64_t)(fs->n_fatent - 2) * fs->csize * sector;
            out->free_bytes    = (uint64_t)free_clusters * fs->csize * sector;
            out->cluster_bytes = (uint32_t)((uint64_t)fs->csize * sector);
            out->fat_type = fs->fs_type == FS_FAT12 ? 12 : fs->fs_type == FS_FAT16 ? 16
                          : fs->fs_type == FS_FAT32 ? 32 : 0;
            rc = 0;
        }
    }
    osal_mutex_unlock(fat->lock);
    return rc;
}

/* ---- files --------------------------------------------------------------- */

/* The path with the drive in front, in the buffer `which`. Held with fat->lock. */
static const char *with_drive(duneos_fat_t *fat, int which, const char *path)
{
    snprintf(fat->path[which], FAT_PATH_MAX, "%s%s", fat->drive, path);
    return fat->path[which];
}

static fat_slot_t *slot_at(duneos_fat_t *fat, int h)
{
    return h >= 0 && h < DUNEOS_FAT_FILES_MAX ? fat->slots[h] : NULL;
}

static int fat_open(void *ctx, const char *path, int flags, int mode)
{
    (void)mode;
    duneos_fat_t *fat = ctx;
    osal_mutex_lock(fat->lock);
    if (!fat->ready) {
        osal_mutex_unlock(fat->lock);
        return -ENOENT;
    }

    int h = 0;
    while (h < DUNEOS_FAT_FILES_MAX && fat->slots[h]) h++;
    if (h == DUNEOS_FAT_FILES_MAX) {
        osal_mutex_unlock(fat->lock);
        return -ENFILE;
    }
    fat_slot_t *s = calloc(1, sizeof(*s));
    if (!s) {
        osal_mutex_unlock(fat->lock);
        return -ENOMEM;
    }

    FRESULT fr = f_open(&s->fil, with_drive(fat, 0, path), (BYTE)duneos_fat_open_mode(flags));
    if (fr != FR_OK) {
        free(s);
        osal_mutex_unlock(fat->lock);
        return duneos_fat_errno(fr);
    }
    s->flags = flags & (O_APPEND | O_ACCMODE);
    fat->slots[h] = s;
    osal_mutex_unlock(fat->lock);
    return h;
}

static int fat_close(void *ctx, int h)
{
    duneos_fat_t *fat = ctx;
    osal_mutex_lock(fat->lock);
    fat_slot_t *s = slot_at(fat, h);
    int rc = -EBADF;
    if (s) {
        rc = duneos_fat_errno(f_close(&s->fil));
        free(s);
        fat->slots[h] = NULL;
    }
    osal_mutex_unlock(fat->lock);
    return rc;
}

static ssize_t fat_read(void *ctx, int h, void *buf, size_t n)
{
    duneos_fat_t *fat = ctx;
    fat_slot_t *s = slot_at(fat, h);
    if (!s) return -EBADF;
    UINT got = 0;
    FRESULT fr = f_read(&s->fil, buf, (UINT)n, &got);
    if (fr != FR_OK && got == 0) return duneos_fat_errno(fr);
    return got;
}

static ssize_t fat_write(void *ctx, int h, const void *buf, size_t n)
{
    duneos_fat_t *fat = ctx;
    fat_slot_t *s = slot_at(fat, h);
    if (!s) return -EBADF;

    osal_mutex_lock(fat->lock);
    FRESULT fr = FR_OK;
    if (s->flags & O_APPEND) fr = f_lseek(&s->fil, f_size(&s->fil));
    UINT put = 0;
    if (fr == FR_OK) fr = f_write(&s->fil, buf, (UINT)n, &put);
    osal_mutex_unlock(fat->lock);

    if (fr == FR_OK && put == 0 && n != 0) return -ENOSPC;
    if (fr != FR_OK && put == 0) return duneos_fat_errno(fr);
    return put;
}

static off_t fat_lseek(void *ctx, int h, off_t off, int whence)
{
    duneos_fat_t *fat = ctx;
    fat_slot_t *s = slot_at(fat, h);
    if (!s) return -EBADF;

    off_t pos;
    if (whence == SEEK_SET)      pos = off;
    else if (whence == SEEK_CUR) pos = (off_t)f_tell(&s->fil) + off;
    else if (whence == SEEK_END) pos = (off_t)f_size(&s->fil) + off;
    else                         return -EINVAL;

    FRESULT fr = f_lseek(&s->fil, (FSIZE_t)pos);
    return fr == FR_OK ? pos : duneos_fat_errno(fr);
}

static int fat_fstat(void *ctx, int h, struct stat *st)
{
    duneos_fat_t *fat = ctx;
    fat_slot_t *s = slot_at(fat, h);
    if (!s) return -EBADF;
    duneos_fat_fill_stat_open(st, f_size(&s->fil));
    return 0;
}

static int fat_fcntl(void *ctx, int h, int cmd, int arg)
{
    duneos_fat_t *fat = ctx;
    fat_slot_t *s = slot_at(fat, h);
    if (!s) return -EBADF;
    switch (cmd) {
    case F_GETFL: return s->flags;
    case F_SETFL: s->flags = arg; return 0;
    case F_SETLK:
    case F_SETLKW:
    case F_GETLK: return 0;
    default:      return -EINVAL;
    }
}

static int fat_fsync(void *ctx, int h)
{
    duneos_fat_t *fat = ctx;
    fat_slot_t *s = slot_at(fat, h);
    return s ? duneos_fat_errno(f_sync(&s->fil)) : -EBADF;
}

/* ---- paths --------------------------------------------------------------- */

static int fat_stat(void *ctx, const char *path, struct stat *st)
{
    if (strcmp(path, "/") == 0) {
        duneos_fat_fill_stat_root(st);
        return 0;
    }
    duneos_fat_t *fat = ctx;
    FILINFO info;
    osal_mutex_lock(fat->lock);
    FRESULT fr = fat->ready ? f_stat(with_drive(fat, 0, path), &info) : FR_NO_FILE;
    osal_mutex_unlock(fat->lock);
    if (fr != FR_OK) return duneos_fat_errno(fr);
    duneos_fat_fill_stat(st, info.fsize, info.fattrib, info.fdate, info.ftime);
    return 0;
}

static int fat_unlink(void *ctx, const char *path)
{
    duneos_fat_t *fat = ctx;
    osal_mutex_lock(fat->lock);
    FRESULT fr = fat->ready ? f_unlink(with_drive(fat, 0, path)) : FR_NO_FILE;
    osal_mutex_unlock(fat->lock);
    return duneos_fat_errno(fr);
}

static int fat_rename(void *ctx, const char *from, const char *to)
{
    duneos_fat_t *fat = ctx;
    osal_mutex_lock(fat->lock);
    FRESULT fr = FR_NO_FILE;
    if (fat->ready) {
        const char *a = with_drive(fat, 0, from);
        const char *b = with_drive(fat, 1, to);
        fr = f_rename(a, b);
    }
    osal_mutex_unlock(fat->lock);
    return duneos_fat_errno(fr);
}

static int fat_mkdir(void *ctx, const char *path, int mode)
{
    (void)mode;
    duneos_fat_t *fat = ctx;
    osal_mutex_lock(fat->lock);
    FRESULT fr = fat->ready ? f_mkdir(with_drive(fat, 0, path)) : FR_NO_FILE;
    osal_mutex_unlock(fat->lock);
    return duneos_fat_errno(fr);
}

/* f_unlink refuses a directory that is not empty, so rmdir is the same call. */
static int fat_rmdir(void *ctx, const char *path)
{
    return fat_unlink(ctx, path);
}

/* ---- directories --------------------------------------------------------- */

static void *fat_opendir(void *ctx, const char *path, int *err)
{
    duneos_fat_t *fat = ctx;
    osal_mutex_lock(fat->lock);
    fat_dirh_t *d = fat->ready ? calloc(1, sizeof(*d)) : NULL;
    FRESULT fr = fat->ready ? FR_NOT_ENOUGH_CORE : FR_NO_FILE;
    if (d) fr = f_opendir(&d->dir, with_drive(fat, 0, path));
    osal_mutex_unlock(fat->lock);
    if (fr != FR_OK) {
        free(d);
        *err = -duneos_fat_errno(fr);
        return NULL;
    }
    return d;
}

static struct dirent *fat_readdir(void *ctx, void *dir)
{
    (void)ctx;
    fat_dirh_t *d = dir;
    FRESULT fr = f_readdir(&d->dir, &d->info);
    if (fr != FR_OK) {
        errno = -duneos_fat_errno(fr);
        return NULL;
    }
    if (d->info.fname[0] == 0) return NULL;

    memset(&d->ent, 0, sizeof(d->ent));
    d->ent.d_type = (d->info.fattrib & AM_DIR) ? DT_DIR : DT_REG;
    memcpy(d->ent.d_name, d->info.fname, strnlen(d->info.fname, sizeof(d->ent.d_name) - 1));
    return &d->ent;
}

static int fat_closedir(void *ctx, void *dir)
{
    (void)ctx;
    fat_dirh_t *d = dir;
    FRESULT fr = f_closedir(&d->dir);
    free(d);
    return duneos_fat_errno(fr);
}

static bool fat_medium(void *ctx)
{
    return duneos_fat_mounted(ctx);
}

const duneos_vfs_backend_t duneos_fat_backend = {
    .name     = "fatfs",
    .open     = fat_open,
    .close    = fat_close,
    .read     = fat_read,
    .write    = fat_write,
    .lseek    = fat_lseek,
    .fstat    = fat_fstat,
    .fcntl    = fat_fcntl,
    .fsync    = fat_fsync,
    .stat     = fat_stat,
    .unlink   = fat_unlink,
    .rename   = fat_rename,
    .mkdir    = fat_mkdir,
    .rmdir    = fat_rmdir,
    .opendir  = fat_opendir,
    .readdir  = fat_readdir,
    .closedir = fat_closedir,
    .mounted  = fat_medium,
};
