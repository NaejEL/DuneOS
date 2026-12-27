/*
 * fat_port.c — what FatFs asks of the system: its disks, over the card's medium (sd_slot.h), its
 * clock, its memory and one mutex per volume.
 */
#include "fat_port.h"

#include "diskio.h"
#include "duneos/osal.h"

#include <stdint.h>
#include <string.h>
#include <time.h>

/* ---- disks ---------------------------------------------------------------- */

static duneos_sd_medium_t *s_disk[FF_VOLUMES];

int duneos_fat_drive_take(duneos_sd_medium_t *medium)
{
    for (int i = 0; i < FF_VOLUMES; i++) {
        if (s_disk[i]) continue;
        s_disk[i] = medium;
        return i;
    }
    return -1;
}

void duneos_fat_drive_give(int drive)
{
    s_disk[drive] = NULL;
}

static duneos_sd_medium_t *disk(BYTE pdrv)
{
    return pdrv < FF_VOLUMES ? s_disk[pdrv] : NULL;
}

DSTATUS disk_status(BYTE pdrv)
{
    const duneos_sd_medium_t *m = disk(pdrv);
    if (!m) return STA_NOINIT;
    return m->read_only ? STA_PROTECT : 0;
}

DSTATUS disk_initialize(BYTE pdrv)
{
    duneos_sd_medium_t *m = disk(pdrv);
    return m && m->status(m) == 0 ? disk_status(pdrv) : STA_NOINIT;
}

DRESULT disk_read(BYTE pdrv, BYTE *buf, LBA_t sector, UINT count)
{
    duneos_sd_medium_t *m = disk(pdrv);
    if (!m) return RES_NOTRDY;
    return m->read(m, buf, sector, count) == 0 ? RES_OK : RES_ERROR;
}

DRESULT disk_write(BYTE pdrv, const BYTE *buf, LBA_t sector, UINT count)
{
    duneos_sd_medium_t *m = disk(pdrv);
    if (!m) return RES_NOTRDY;
    return m->write(m, buf, sector, count) == 0 ? RES_OK : RES_ERROR;
}

DRESULT disk_ioctl(BYTE pdrv, BYTE cmd, void *buf)
{
    const duneos_sd_medium_t *m = disk(pdrv);
    if (!m) return RES_NOTRDY;
    switch (cmd) {
    case CTRL_SYNC:        return RES_OK;      /* a write returns once the card has stored it */
    case GET_SECTOR_COUNT: *(LBA_t *)buf = (LBA_t)m->sectors; return RES_OK;
    case GET_BLOCK_SIZE:   *(DWORD *)buf = 1; return RES_OK;   /* unknown */
    default:               return RES_PARERR;
    }
}

/* ---- clock ---------------------------------------------------------------- */

/* Local time, from 1980 on: before the clock is set, FatFs gets its first day. */
DWORD get_fattime(void)
{
    time_t now = time(NULL);
    struct tm tm;
    localtime_r(&now, &tm);
    int year = tm.tm_year < 80 ? 0 : tm.tm_year - 80;
    return (DWORD)year << 25 | (DWORD)(tm.tm_mon + 1) << 21 | (DWORD)tm.tm_mday << 16 |
           (DWORD)tm.tm_hour << 11 | (DWORD)tm.tm_min << 5 | (DWORD)tm.tm_sec >> 1;
}

/* ---- memory --------------------------------------------------------------- */

#if CONFIG_SPIRAM
#define BUF_LINE 128u     /* no smaller than the cache line of any chip with PSRAM */
#else
#define BUF_LINE 4u
#endif

void *ff_memalloc(UINT size)
{
    return osal_mem_alloc(size, OSAL_MEM_EXTERNAL);
}

void ff_memfree(void *ptr)
{
    osal_mem_free(ptr);
}

static size_t pad_for(size_t buf_at)
{
    return (BUF_LINE - buf_at % BUF_LINE) % BUF_LINE;
}

void *duneos_fat_alloc(size_t size, size_t buf_at)
{
    size_t pad = pad_for(buf_at);
    uint8_t *base = osal_mem_aligned_alloc(BUF_LINE, size + pad, OSAL_MEM_EXTERNAL);
    return base ? memset(base + pad, 0, size) : NULL;
}

void duneos_fat_free(void *ptr, size_t buf_at)
{
    if (ptr) osal_mem_free((uint8_t *)ptr - pad_for(buf_at));
}

/* ---- locks ---------------------------------------------------------------- */

static osal_mutex_t s_lock[FF_VOLUMES + 1];

int ff_mutex_create(int vol)
{
    s_lock[vol] = osal_mutex_create();
    return s_lock[vol] != NULL;
}

void ff_mutex_delete(int vol)
{
    osal_mutex_t lock = s_lock[vol];
    s_lock[vol] = NULL;
    if (lock) osal_mutex_destroy(lock);
}

int ff_mutex_take(int vol)
{
    return s_lock[vol] && osal_mutex_lock_timeout(s_lock[vol], FF_FS_TIMEOUT) == 0;
}

void ff_mutex_give(int vol)
{
    if (s_lock[vol]) osal_mutex_unlock(s_lock[vol]);
}
