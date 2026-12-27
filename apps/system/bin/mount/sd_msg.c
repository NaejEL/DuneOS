#include "sd_msg.h"

#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

static void append(char *buf, size_t cap, const char *fmt, ...)
    __attribute__((format(printf, 3, 4)));

static void append(char *buf, size_t cap, const char *fmt, ...)
{
    size_t len = strlen(buf);
    if (len + 1 >= cap) return;
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf + len, cap - len, fmt, ap);
    va_end(ap);
}

static void holders(const sdctl_info_t *info, char *buf, size_t cap)
{
    const char *sep = "";
    if (info->usb & SDCTL_USB_MSC_OWNS) {
        append(buf, cap, "the USB host owns the card");
        sep = "; ";
    }
    if (info->usb & SDCTL_USB_MSC_BUILT) {
        append(buf, cap, "%susb.msc is built in", sep);
        sep = "; ";
    }
    if (info->usb & SDCTL_USB_MTP_SESSION) {
        append(buf, cap, "%san MTP session is open", sep);
        sep = "; ";
    }
    if (info->open_handles > 0) {
        append(buf, cap, "%s%u file or directory handle(s) open on /sd", sep,
               (unsigned)info->open_handles);
        sep = "; ";
    }
    if (sep[0] == '\0') append(buf, cap, "another SD operation is running");
}

const char *sd_message(sd_op_t op, int err, const sdctl_info_t *info,
                           char *buf, size_t cap)
{
    buf[0] = '\0';
    switch (err) {
    case EBUSY:
        append(buf, cap, "busy: ");
        if (info)
            holders(info, buf, cap);
        else
            append(buf, cap, "another SD operation is running");
        break;
    case ENODEV:
        append(buf, cap, op == SD_OP_FORMAT || op == SD_OP_REMOUNT
                             ? "no card answered: insert a card and try again"
                             : "no card is mounted");
        break;
    case EACCES:
        append(buf, cap, "permission denied: the SD card needs FS_READ and FS_WRITE");
        break;
    case EALREADY:
        append(buf, cap, "the card is already mounted");
        break;
    case EIO:
        if (op == SD_OP_REMOUNT && info && info->state == SDCTL_STATE_UNMOUNTABLE)
            append(buf, cap, "the card is present but its filesystem cannot be read: "
                             "run 'mkfs.vfat /dev/mmcblk0p1'");
        else
            append(buf, cap, "SD I/O error");
        break;
    case ENOENT:
        append(buf, cap, op == SD_OP_OPEN ? "no SD slot on this board"
                                          : "no such file or directory");
        break;
    case ETIMEDOUT:
        append(buf, cap, "the card did not answer in time");
        break;
    case ENOMEM:
        append(buf, cap, "not enough memory for the SD operation");
        break;
    case EINVAL:
        append(buf, cap, "invalid argument (a label is 1-11 characters of A-Z 0-9 space _ -)");
        break;
    case EFAULT:
        append(buf, cap, "bad address passed to the kernel");
        break;
    case ENOTTY:
        append(buf, cap, "this kernel does not support that SD request");
        break;
    default:
        append(buf, cap, "SD operation failed (errno %d)", err);
        break;
    }
    return buf;
}
