#include "sd_cli.h"

#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

const char SD_CLI_USAGE[] =
    "usage: sd info | eject | remount | check\r\n"
    "       sd format [--label NAME] [--yes]";

static bool label_ok(const char *s)
{
    size_t n = strlen(s);
    if (n < 1 || n >= SDCTL_LABEL_MAX || s[n - 1] == ' ') return false;
    for (size_t i = 0; i < n; i++) {
        char c = s[i];
        bool ok = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
                  (c >= '0' && c <= '9') || c == ' ' || c == '_' || c == '-';
        if (!ok) return false;
    }
    return true;
}

static int parse_format(int argc, char **argv, sd_args_t *out)
{
    bool yes = false;
    for (int i = 2; i < argc; i++) {
        if (strcmp(argv[i], "--yes") == 0) {
            yes = true;
        } else if (strcmp(argv[i], "--label") == 0) {
            if (++i >= argc || out->has_label || !label_ok(argv[i]))
                return SD_EXIT_USAGE;
            snprintf(out->label, sizeof out->label, "%s", argv[i]);
            out->has_label = true;
        } else {
            return SD_EXIT_USAGE;
        }
    }
    out->cmd = yes ? SD_CMD_FORMAT : SD_CMD_FORMAT_DRY;
    return yes ? SD_EXIT_OK : SD_EXIT_USAGE;
}

int sd_cli_parse(int argc, char **argv, sd_args_t *out)
{
    memset(out, 0, sizeof *out);
    out->cmd = SD_CMD_USAGE;
    if (argc < 2) return SD_EXIT_USAGE;

    const char *sub = argv[1];
    if (strcmp(sub, "format") == 0) return parse_format(argc, argv, out);

    sd_cmd_t cmd;
    if (strcmp(sub, "info") == 0)         cmd = SD_CMD_INFO;
    else if (strcmp(sub, "eject") == 0)   cmd = SD_CMD_EJECT;
    else if (strcmp(sub, "remount") == 0) cmd = SD_CMD_REMOUNT;
    else if (strcmp(sub, "check") == 0)   cmd = SD_CMD_CHECK;
    else return SD_EXIT_USAGE;

    if (argc != 2) return SD_EXIT_USAGE;
    out->cmd = cmd;
    return SD_EXIT_OK;
}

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

const char *sd_cli_state_text(uint8_t state)
{
    switch (state) {
    case SDCTL_STATE_MOUNTED:     return "mounted";
    case SDCTL_STATE_EJECTED:     return "ejected";
    case SDCTL_STATE_UNMOUNTABLE: return "unmountable";
    default:                      return "no card";
    }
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

const char *sd_cli_message(sd_op_t op, int err, const sdctl_info_t *info,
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
                             "run 'sd format --yes'");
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

static void size_text(uint64_t bytes, char *out, size_t cap)
{
    if (bytes >= (1ull << 30))
        snprintf(out, cap, "%u.%u GiB", (unsigned)(bytes >> 30),
                 (unsigned)(((bytes & ((1ull << 30) - 1)) * 10) >> 30));
    else
        snprintf(out, cap, "%u MiB", (unsigned)(bytes >> 20));
}

static void card_text(const sdctl_info_t *info, char *buf, size_t cap)
{
    char sz[24], name[SDCTL_NAME_MAX];
    memcpy(name, info->card_name, SDCTL_NAME_MAX);
    name[SDCTL_NAME_MAX - 1] = '\0';
    if (info->card_bytes == 0 && name[0] == '\0') {
        append(buf, cap, "unknown\r\n");
        return;
    }
    size_text(info->card_bytes, sz, sizeof sz);
    append(buf, cap, "%s, %s\r\n", name[0] ? name : "?", sz);
}

const char *sd_cli_render_info(const sdctl_info_t *info, char *buf, size_t cap)
{
    char sz[24];
    buf[0] = '\0';

    append(buf, cap, "state:    %s\r\n", sd_cli_state_text(info->state));
    append(buf, cap, "card:     ");
    card_text(info, buf, cap);
    if (info->state == SDCTL_STATE_MOUNTED && info->fs_total > 0) {
        size_text(info->fs_total, sz, sizeof sz);
        append(buf, cap, "fs size:  %s\r\n", sz);
        size_text(info->fs_free, sz, sizeof sz);
        append(buf, cap, "free:     %s\r\n", sz);
        append(buf, cap, "fat:      FAT%u\r\n", (unsigned)info->fat_type);
    }
    if (info->cluster_bytes > 0)
        append(buf, cap, "cluster:  %u bytes\r\n", (unsigned)info->cluster_bytes);
    append(buf, cap, "label:    %s\r\n", info->label[0] ? info->label : "none");
    append(buf, cap, "protect:  %s\r\n",
           (info->health & SDCTL_HEALTH_WP_PERM) ? "permanent write protect (CSD)" :
           (info->health & SDCTL_HEALTH_WP_TEMP) ? "temporary write protect (CSD)" :
           (info->health & SDCTL_HEALTH_WP_GROUP) ? "none set (write protect groups are enabled)" : "none");
    append(buf, cap, "writes:   %s\r\n",
           (info->health & SDCTL_HEALTH_WRITE_ERR)
               ? "failed since mount (card status in dmesg)" : "no error since mount");

    append(buf, cap, "usb:      ");
    if (info->usb == 0) append(buf, cap, "none");
    if (info->usb & SDCTL_USB_MSC_OWNS)    append(buf, cap, "MSC owns the card ");
    if (info->usb & SDCTL_USB_MSC_BUILT)   append(buf, cap, "usb.msc built in ");
    if (info->usb & SDCTL_USB_MTP_SESSION) append(buf, cap, "MTP session open ");
    append(buf, cap, "\r\n");
    append(buf, cap, "open:     %u\r\n", (unsigned)info->open_handles);
    return buf;
}

const char *sd_cli_render_plan(const sdctl_info_t *info, const sd_args_t *args,
                               char *buf, size_t cap)
{
    char sz[24];
    buf[0] = '\0';

    append(buf, cap, "card:     ");
    card_text(info, buf, cap);
    if (info->state == SDCTL_STATE_MOUNTED && info->fs_total > 0) {
        append(buf, cap, "fat:      FAT%u, label %s\r\n", (unsigned)info->fat_type,
               info->label[0] ? info->label : "none");
        size_text(info->fs_total > info->fs_free ? info->fs_total - info->fs_free : 0,
                  sz, sizeof sz);
        append(buf, cap, "used:     %s\r\n", sz);
    }
    if (args->has_label)
        append(buf, cap, "label:    %s (new)\r\n", args->label);
    append(buf, cap, "All data on the card will be erased; add --yes to proceed.\r\n");
    return buf;
}
