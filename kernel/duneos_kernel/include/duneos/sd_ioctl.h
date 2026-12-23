#pragma once

#include <stdint.h>

/*
 * DuneOS SD card administration — /dev/sdctl (SETTINGS-05, ADR 055)
 *
 * Usage:
 *   int fd = open("/dev/sdctl", O_RDWR);
 *   sdctl_info_t info;
 *   ioctl(fd, SDCTL_GET_INFO, &info);
 *   if (ioctl(fd, SDCTL_EJECT, 0) != 0) ... errno
 *   close(fd);
 *
 * The node exists only on a board with an SD slot. Opening it needs FS_READ; the
 * three actions also need FS_WRITE, checked at call time. EJECT, REMOUNT and
 * FORMAT return 0, or -1 with errno: EACCES (no FS_WRITE), ENODEV (EJECT with
 * nothing mounted; FORMAT when no card answers), EALREADY (REMOUNT while mounted), EBUSY (a file is open, an MTP
 * session is open, the USB host owns the card, usb.msc is built in, or another
 * operation is running). Read SDCTL_GET_INFO's open_handles for the count behind
 * an EBUSY.
 */

/* ioctl() is exported by the kernel ABI; declare it here for -nostdlib apps. */
extern int ioctl(int fd, unsigned long request, ...);

#define SDCTL_GET_INFO  0x01  /* arg: sdctl_info_t*                    */
#define SDCTL_EJECT     0x02  /* arg: unused                           */
#define SDCTL_REMOUNT   0x03  /* arg: unused                           */
#define SDCTL_FORMAT    0x04  /* arg: 0, or a NUL-terminated label (1-11 of
                               * [A-Za-z0-9 _-]); FAT, 16 KiB allocation */

#define SDCTL_STATE_NO_CARD  0  /* no card answered, none mounted yet  */
#define SDCTL_STATE_MOUNTED  1
#define SDCTL_STATE_EJECTED  2
#define SDCTL_STATE_UNMOUNTABLE 3  /* a card answered, its FAT did not mount */

#define SDCTL_USB_MSC_OWNS    0x01  /* the USB host owns the medium    */
#define SDCTL_USB_MTP_SESSION 0x02  /* an MTP session is open          */
#define SDCTL_USB_MSC_BUILT   0x04  /* usb.msc storage is registered   */

/* sdctl_info_t.health */
#define SDCTL_HEALTH_WP_TEMP  0x01  /* CSD TMP_WRITE_PROTECT is set             */
#define SDCTL_HEALTH_WP_PERM  0x02  /* CSD PERM_WRITE_PROTECT is set            */
#define SDCTL_HEALTH_WP_GROUP 0x08  /* CSD WP_GRP_ENABLE: groups can be locked  */
#define SDCTL_HEALTH_WRITE_ERR 0x04 /* a write was refused or its status failed
                                     * since the card was mounted (the card's
                                     * R2 status is in klog)                    */

#define SDCTL_LABEL_MAX  12   /* 11 characters and the NUL             */
#define SDCTL_NAME_MAX   8

/* While the USB host owns the medium no SD command is issued: the filesystem
 * fields (fs_total, fs_free, fat_type, label) are 0 or empty. */
typedef struct sdctl_info {
    uint64_t card_bytes;                 /* from the CSD                    */
    uint64_t fs_total;
    uint64_t fs_free;
    uint32_t open_handles;               /* /sd files and directories open  */
    uint8_t  state;                      /* SDCTL_STATE_*                   */
    uint8_t  fat_type;                   /* 12, 16, 32, or 0 when unknown   */
    uint8_t  usb;                        /* SDCTL_USB_* flags               */
    uint8_t  health;                     /* SDCTL_HEALTH_* bits             */
    char     label[SDCTL_LABEL_MAX];     /* "" when none                    */
    char     card_name[SDCTL_NAME_MAX];  /* from the CID                    */
    uint32_t cluster_bytes;              /* 0 when nothing is mounted       */
} sdctl_info_t;

/* CSD bits 13 (PERM_WRITE_PROTECT), 12 (TMP_WRITE_PROTECT) and 31 (WP_GRP_ENABLE)
 * of the 16 bytes an SPI-mode card sends for CMD9, byte 0 being CSD[127:120]. */
static inline uint8_t sdctl_csd_wp_flags(const uint8_t csd[16])
{
    return (uint8_t)(((csd[14] & 0x20) ? SDCTL_HEALTH_WP_PERM : 0) |
                     ((csd[14] & 0x10) ? SDCTL_HEALTH_WP_TEMP : 0) |
                     ((csd[12] & 0x80) ? SDCTL_HEALTH_WP_GROUP : 0));
}

/* The same bits from the raw R2 response ESP-IDF keeps in response[0..3], where
 * SD_CSD_PERM_WRITE_PROTECT, SD_CSD_TMP_WRITE_PROTECT and SD_CSD_WP_GRP_ENABLE
 * (sd_protocol_defs.h) read bits 13, 12 and 31 of response[0]. */
static inline uint8_t sdctl_csd_wp_flags_native(uint32_t response0)
{
    return (uint8_t)(((response0 & 0x2000u) ? SDCTL_HEALTH_WP_PERM : 0) |
                     ((response0 & 0x1000u) ? SDCTL_HEALTH_WP_TEMP : 0) |
                     ((response0 & 0x80000000u) ? SDCTL_HEALTH_WP_GROUP : 0));
}

/* ESP-IDF's sdmmc_write_sectors_dma sends CMD13 twice after a write in SPI mode
 * and judges the write by the second answer only. A card that reports a refused
 * write on the first (WP violation) and a clean status on the second would get
 * the write acknowledged. This follows the pair so the first answer is carried
 * into the second. */
typedef struct sdctl_wstat {
    uint16_t held;     /* R2 bits seen on the first CMD13 after a write */
    uint8_t  phase;    /* 0 none, 1 expecting the first, 2 the second   */
} sdctl_wstat_t;

static inline void sdctl_wstat_wrote(sdctl_wstat_t *s) { s->phase = 1; s->held = 0; }
static inline void sdctl_wstat_other(sdctl_wstat_t *s) { s->phase = 0; s->held = 0; }

/* A CMD13 answered with *response0 (SPI layout, R2 in the low 16 bits). Returns
 * the R2 bits that condemn the write the command follows, 0 when it follows none
 * or is clean; on the second status it ORs the first one into *response0. */
static inline uint16_t sdctl_wstat_status(sdctl_wstat_t *s, uint32_t *response0)
{
    uint16_t r = (uint16_t)(*response0 & 0xffffu);
    if (s->phase == 1) {
        s->held = r;
        s->phase = 2;
        return r;
    }
    if (s->phase == 2) {
        s->phase = 0;
        if (s->held) *response0 |= s->held;
        return (uint16_t)(r | s->held);
    }
    return 0;
}

/* The SPI-mode R2 status a card answers to CMD13 after a write: the R1 byte in
 * bits 0-7 and the second status byte in bits 8-15. Names every set bit. */
static inline const char *sdctl_r2_text(uint16_t r2, char *buf, unsigned cap)
{
    static const char *const names[16] = {
        "idle", "erase-reset", "illegal-cmd", "cmd-crc", "erase-seq", "address",
        "parameter", "reserved7", "card-locked", "wp-erase-skip", "error",
        "cc-error", "ecc-failed", "write-protect-violation", "erase-param",
        "out-of-range",
    };
    unsigned n = 0;
    if (cap == 0) return buf;
    buf[0] = '\0';
    for (unsigned b = 0; b < 16 && n + 1 < cap; b++) {
        if (!(r2 & (1u << b))) continue;
        const char *w = names[b];
        if (n > 0 && n + 1 < cap) buf[n++] = ',';
        while (*w && n + 1 < cap) buf[n++] = *w++;
        buf[n] = '\0';
    }
    if (n == 0) { const char *z = "none"; while (*z && n + 1 < cap) buf[n++] = *z++; buf[n] = '\0'; }
    return buf;
}
