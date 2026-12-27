#include "duneos/fs_perm.h"
#include "duneos/abi.h"

#include <errno.h>
#include <fcntl.h>
#include <stdbool.h>
#include <string.h>

#ifndef O_ACCMODE
#define O_ACCMODE (O_RDONLY | O_WRONLY | O_RDWR)
#endif

#define DEV_DIR    "/dev"
#define DEV_PREFIX "/dev/"

static bool has_dotdot_component(const char *p)
{
    while (*p) {
        while (*p == '/') p++;
        const char *end = strchr(p, '/');
        size_t len = end ? (size_t)(end - p) : strlen(p);
        if (len == 2 && p[0] == '.' && p[1] == '.') return true;
        p += len;
    }
    return false;
}

static bool is_dev_path(const char *path)
{
    return path && strncmp(path, DEV_PREFIX, sizeof(DEV_PREFIX) - 1) == 0 &&
           !has_dotdot_component(path);
}

/* `name` is "<prefix><one or more digits>" and nothing else. */
static bool numbered(const char *name, size_t len, const char *prefix)
{
    size_t plen = strlen(prefix);
    if (len <= plen || strncmp(name, prefix, plen) != 0) return false;
    for (size_t i = plen; i < len; i++)
        if (name[i] < '0' || name[i] > '9') return false;
    return true;
}

/* "spidev<B>.<C>", both numbers one or more digits. */
static bool spidev_node(const char *name, size_t len)
{
    static const char prefix[] = "spidev";
    size_t i = sizeof(prefix) - 1;
    if (len <= i || strncmp(name, prefix, i) != 0) return false;

    size_t bus_start = i;
    while (i < len && name[i] >= '0' && name[i] <= '9') i++;
    if (i == bus_start || i >= len || name[i] != '.') return false;

    size_t rank_start = ++i;
    while (i < len && name[i] >= '0' && name[i] <= '9') i++;
    return i > rank_start && i == len;
}

static bool named(const char *name, size_t len, const char *want)
{
    return len == strlen(want) && strncmp(name, want, len) == 0;
}

/* Empty and "." components are skipped before matching: whether the VFS
 * would resolve "/dev/./ttyS0" or "/dev//ttyS0" to the UART is the VFS's
 * business, and the decision must not be the weaker of the two readings.
 * Only the first real component is matched, because ESP-IDF routes
 * "/dev/ttyGS0/x" to the ttyGS0 mount by prefix. */
static uint32_t dev_node_perm(const char *node)
{
    for (;;) {
        while (*node == '/') node++;
        if (node[0] == '.' && (node[1] == '/' || node[1] == '\0')) {
            node++;
            continue;
        }
        break;
    }
    const char *end = strchr(node, '/');
    size_t len = end ? (size_t)(end - node) : strlen(node);

    if (numbered(node, len, "gpiochip"))   return DUNEOS_PERM_GPIO;
    if (named(node, len, "gpio-line"))     return DUNEOS_PERM_GPIO;
    if (numbered(node, len, "lirc"))       return DUNEOS_PERM_GPIO;
    if (numbered(node, len, "ledstrip"))   return DUNEOS_PERM_GPIO;
    if (numbered(node, len, "i2c-"))       return DUNEOS_PERM_I2C;
    if (spidev_node(node, len))            return DUNEOS_PERM_SPI;
    /* "uart" alone is ESP-IDF's "/dev/uart" mount ("/dev/uart/<N>"), and
     * "console", "secondary" and "cdcacm" are the console wires stdio_vfs.c
     * reaches through it or beside it. */
    if (numbered(node, len, "ttyS") || numbered(node, len, "ttyGS") ||
        named(node, len, "uart") || named(node, len, "usbserjtag") ||
        named(node, len, "console") || named(node, len, "secondary") ||
        named(node, len, "cdcacm"))        return DUNEOS_PERM_UART;
    if (numbered(node, len, "fb") || numbered(node, len, "shot"))
        return DUNEOS_PERM_FB;
    if (named(node, len, "input"))         return DUNEOS_PERM_INPUT;
    if (numbered(node, len, "eth"))        return DUNEOS_PERM_NET;
    if (named(node, len, "raw80211"))      return DUNEOS_PERM_NET_RAW;
    if (named(node, len, "dsp"))           return DUNEOS_PERM_AUDIO;
    if (named(node, len, "power"))         return DUNEOS_PERM_POWER;
    /* SETTINGS-05: reading the card's state is FS_READ; the actions ask for
     * FS_WRITE themselves, at call time (drv_sdctl.c). */
    if (named(node, len, "sdctl"))         return DUNEOS_PERM_FS_READ;
#ifdef CONFIG_DUNEOS_DRV_COMPANION
    if (numbered(node, len, "companion"))  return DUNEOS_PERM_FIRMWARE;
#endif
    if (named(node, len, "null") || named(node, len, "zero") ||
        named(node, len, "kmsg") || named(node, len, "shellpipe") ||
        named(node, len, "logic0"))        return 0;
    /* Fail-closed: a node added without a row would otherwise be open to
     * every app, silently (PERM-03). */
    return DUNEOS_FS_PERM_UNMAPPED;
}

/* `path` is the mount point `dir` or lies below it. */
static bool is_mount(const char *path, const char *dir)
{
    size_t n = strlen(dir);
    return path && strncmp(path, dir, n) == 0 && (path[n] == '/' || path[n] == '\0');
}

/* The part of the path below the mount point, with slashes and "." components skipped as
 * for /dev: the decision must not be the weaker of two readings of the same path. */
static const char *rest_of(const char *path, size_t mount_len)
{
    const char *p = path + mount_len;
    for (;;) {
        while (*p == '/') p++;
        if (p[0] == '.' && (p[1] == '/' || p[1] == '\0')) {
            p++;
            continue;
        }
        return p;
    }
}

/* `rest` is `want`, or begins with it followed by '/'. */
static bool within(const char *rest, const char *want)
{
    size_t n = strlen(want);
    return strncmp(rest, want, n) == 0 && (rest[n] == '\0' || rest[n] == '/');
}

/* /sys serves the power_supply and backlight classes, the ADCs, the disks and pstore (ADR 084). Like Linux's
 * world-readable attributes, reading needs FS_READ alone; the value returned is the device
 * bit that writing an attribute adds. Any other path is refused, fail-closed as /dev is. */
static uint32_t sys_node_perm(const char *rest)
{
    if (rest[0] == '\0' || strcmp(rest, "class") == 0 || strcmp(rest, "class/") == 0) return 0;
    if (strcmp(rest, "bus") == 0 || strcmp(rest, "bus/") == 0) return 0;
    if (strncmp(rest, "bus/", 4) == 0) return within(rest + 4, "iio") ? 0 : DUNEOS_FS_PERM_UNMAPPED;
    if (within(rest, "block") || within(rest, "module")) return 0;
    if (strcmp(rest, "fs") == 0 || strcmp(rest, "fs/") == 0 || within(rest, "fs/pstore")) return 0;
    if (strncmp(rest, "class/", 6) != 0) return DUNEOS_FS_PERM_UNMAPPED;
    rest += 6;
    if (within(rest, "power_supply")) return DUNEOS_PERM_BATTERY;
    if (within(rest, "backlight"))    return DUNEOS_PERM_FB;
    return DUNEOS_FS_PERM_UNMAPPED;
}

/* /proc: nothing in it is writable, so no device bit; only the mapped names exist. */
static uint32_t proc_node_perm(const char *rest)
{
    if (rest[0] == '\0') return 0;
    if (within(rest, "net")) {
        if (strcmp(rest, "net") == 0 || strcmp(rest, "net/") == 0) return 0;
        return strcmp(rest, "net/route") == 0 ? 0 : DUNEOS_FS_PERM_UNMAPPED;
    }
    if (within(rest, "meminfo") || within(rest, "mounts") || within(rest, "mtd")) return 0;

    const char *slash = strchr(rest, '/');
    size_t      len   = slash ? (size_t)(slash - rest) : strlen(rest);
    if (len == 0) return DUNEOS_FS_PERM_UNMAPPED;
    for (size_t i = 0; i < len; i++)
        if (rest[i] < '0' || rest[i] > '9') return DUNEOS_FS_PERM_UNMAPPED;
    if (!slash || slash[1] == '\0' || strcmp(slash + 1, "status") == 0) return 0;
    return DUNEOS_FS_PERM_UNMAPPED;
}

static bool write_intent(int flags)
{
    return (flags & O_ACCMODE) != O_RDONLY || (flags & (O_CREAT | O_TRUNC | O_APPEND));
}

/* *handled is set when `path` is under /sys or /proc, whose rows these are. */
static uint32_t pseudo_perm(duneos_fs_op_t op, const char *path, int flags, bool *handled)
{
    bool sys = is_mount(path, "/sys");
    if (!sys && !is_mount(path, "/proc")) return 0;
    *handled = true;
    if (has_dotdot_component(path)) return DUNEOS_FS_PERM_UNMAPPED;

    const char *rest = rest_of(path, sys ? sizeof("/sys") - 1 : sizeof("/proc") - 1);
    uint32_t    base = sys ? sys_node_perm(rest) : proc_node_perm(rest);
    if (base == DUNEOS_FS_PERM_UNMAPPED) return base;
    switch (op) {
    case DUNEOS_FS_OP_OPEN: {
        uint32_t need = (flags & O_ACCMODE) != O_WRONLY ? DUNEOS_PERM_FS_READ : 0;
        if (write_intent(flags)) need |= base | DUNEOS_PERM_FS_WRITE;
        return need;
    }
    case DUNEOS_FS_OP_STAT:
    case DUNEOS_FS_OP_OPENDIR:
        return DUNEOS_PERM_FS_READ;
    default:
        return DUNEOS_PERM_FS_WRITE;
    }
}

static uint32_t open_needed(const char *path, int flags)
{
    if (is_dev_path(path))
        return dev_node_perm(path + sizeof(DEV_PREFIX) - 1);

    int acc = flags & O_ACCMODE;
    uint32_t need = 0;
    if (acc != O_WRONLY) need |= DUNEOS_PERM_FS_READ;
    if (acc != O_RDONLY || (flags & (O_CREAT | O_TRUNC | O_APPEND)))
        need |= DUNEOS_PERM_FS_WRITE;
    return need;
}

uint32_t duneos_fs_perm_needed(duneos_fs_op_t op, const char *path, int flags)
{
    bool     handled = false;
    uint32_t pseudo  = pseudo_perm(op, path, flags, &handled);
    if (handled) return pseudo;

    switch (op) {
    case DUNEOS_FS_OP_OPEN:
        return open_needed(path, flags);
    case DUNEOS_FS_OP_STAT:
    case DUNEOS_FS_OP_OPENDIR:
        if (path && strcmp(path, DEV_DIR) == 0) return 0;
        return is_dev_path(path) ? 0 : DUNEOS_PERM_FS_READ;
    case DUNEOS_FS_OP_UNLINK:
    case DUNEOS_FS_OP_RENAME:
    case DUNEOS_FS_OP_MKDIR:
    case DUNEOS_FS_OP_RMDIR:
        return DUNEOS_PERM_FS_WRITE;
    }
    return DUNEOS_PERM_FS_READ | DUNEOS_PERM_FS_WRITE;
}

int duneos_fs_perm_check(uint32_t perms, duneos_fs_op_t op,
                         const char *path, int flags)
{
    uint32_t need = duneos_fs_perm_needed(op, path, flags);
    if (need == DUNEOS_FS_PERM_UNMAPPED) return -EACCES;
    return (need & ~perms) ? -EACCES : 0;
}

const char *duneos_fs_op_name(duneos_fs_op_t op)
{
    switch (op) {
    case DUNEOS_FS_OP_OPEN:    return "open";
    case DUNEOS_FS_OP_UNLINK:  return "unlink";
    case DUNEOS_FS_OP_RENAME:  return "rename";
    case DUNEOS_FS_OP_MKDIR:   return "mkdir";
    case DUNEOS_FS_OP_RMDIR:   return "rmdir";
    case DUNEOS_FS_OP_STAT:    return "stat";
    case DUNEOS_FS_OP_OPENDIR: return "opendir";
    }
    return "?";
}

static const struct { uint32_t bit; const char *name; } s_perm_names[] = {
    { DUNEOS_PERM_GPIO,     "GPIO" },
    { DUNEOS_PERM_UART,     "UART" },
    { DUNEOS_PERM_SPI,      "SPI" },
    { DUNEOS_PERM_I2C,      "I2C" },
    { DUNEOS_PERM_NET,      "NET" },
    { DUNEOS_PERM_FS_READ,  "FS_READ" },
    { DUNEOS_PERM_FS_WRITE, "FS_WRITE" },
    { DUNEOS_PERM_BATTERY,  "BATTERY" },
    { DUNEOS_PERM_INPUT,    "INPUT" },
    { DUNEOS_PERM_FB,       "FB" },
    { DUNEOS_PERM_NET_RAW,  "NET_RAW" },
    { DUNEOS_PERM_AUDIO,    "AUDIO" },
    { DUNEOS_PERM_TIME,     "TIME" },
    { DUNEOS_PERM_POWER,    "POWER" },
    { DUNEOS_PERM_NET_ADMIN, "NET_ADMIN" },
};

static size_t append(char *out, size_t outsz, size_t at, const char *s)
{
    if (at > 0 && at + 1 < outsz) out[at++] = '|';
    size_t n = strlen(s);
    if (at + n >= outsz) n = at < outsz ? outsz - 1 - at : 0;
    memcpy(out + at, s, n);
    return at + n;
}

void duneos_perm_names(uint32_t bits, char *out, size_t outsz)
{
    if (!out || outsz == 0) return;
    size_t at = 0;
    for (size_t i = 0; i < sizeof(s_perm_names) / sizeof(s_perm_names[0]); i++) {
        if (!(bits & s_perm_names[i].bit)) continue;
        at = append(out, outsz, at, s_perm_names[i].name);
        bits &= ~s_perm_names[i].bit;
    }
    if (bits) at = append(out, outsz, at, "?");
    out[at] = '\0';
}
