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
 * would resolve "/dev/./uart0" or "/dev//uart0" to the UART is the VFS's
 * business, and the decision must not be the weaker of the two readings.
 * Only the first real component is matched, because ESP-IDF routes
 * "/dev/ttyUSB0/x" to the ttyUSB0 mount by prefix. */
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
    if (numbered(node, len, "lirc"))       return DUNEOS_PERM_GPIO;
    if (numbered(node, len, "ledstrip"))   return DUNEOS_PERM_GPIO;
    if (numbered(node, len, "i2c-"))       return DUNEOS_PERM_I2C;
    if (spidev_node(node, len))            return DUNEOS_PERM_SPI;
    /* "uart" alone is ESP-IDF's "/dev/uart" mount ("/dev/uart/<N>"), and
     * "console", "secondary" and "cdcacm" are the console wires stdio_vfs.c
     * reaches through it or beside it. */
    if (numbered(node, len, "uart") || numbered(node, len, "ttyUSB") ||
        named(node, len, "uart") || named(node, len, "usbserjtag") ||
        named(node, len, "console") || named(node, len, "secondary") ||
        named(node, len, "cdcacm"))        return DUNEOS_PERM_UART;
    if (numbered(node, len, "fb") || numbered(node, len, "backlight") ||
        numbered(node, len, "shot"))
        return DUNEOS_PERM_FB;
    if (named(node, len, "input"))         return DUNEOS_PERM_INPUT;
    if (numbered(node, len, "battery"))    return DUNEOS_PERM_BATTERY;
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
        named(node, len, "klog") || named(node, len, "shellpipe") ||
        named(node, len, "logic0"))        return 0;
    /* Fail-closed: a node added without a row would otherwise be open to
     * every app, silently (PERM-03). */
    return DUNEOS_FS_PERM_UNMAPPED;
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
