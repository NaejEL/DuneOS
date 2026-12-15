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
    uint8_t  reserved0;
    char     label[SDCTL_LABEL_MAX];     /* "" when none                    */
    char     card_name[SDCTL_NAME_MAX];  /* from the CID                    */
    uint32_t cluster_bytes;              /* 0 when nothing is mounted       */
} sdctl_info_t;
