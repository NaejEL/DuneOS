#include "vfs_sysfs.h"

#include "board_config.h"
#include "duneos/klog.h"
#if DUNEOS_HAS_SD
#include "duneos/sd_ioctl.h"
#include "duneos/vfs.h"
#endif

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { G_NONE, G_PS, G_BL, G_IIO, G_PSTORE, G_MMC };

/* A disk's attributes are one id each: the disk, then which of its four files. */
enum { BLK_SIZE, BLK_DEV, BLK_RO, BLK_REMOVABLE };
#define BLK_BASE        0x80
#define BLK_ID(d, what) (BLK_BASE + (d) * 4 + (what))
#define BLK_MMC         16
#define BLK_MMC_PART    17
#define A_MMC_NAME      BLK_ID(18, 0)


enum {
    A_PS_TYPE, A_PS_STATUS, A_PS_CAPACITY, A_PS_VOLTAGE, A_PS_PRESENT,
    A_LOG_LAUNCHES,
    A_BL_BRIGHTNESS, A_BL_MAX, A_BL_ACTUAL,
#ifdef DUNEOS_IIO_CHANNEL_LIST
#define IIO_NAME_ID(dev, unit)         A_IIO_NAME_##dev,
#define IIO_CHAN_ID(dev, unit, ch, g)  A_IIO_##dev##_##ch##_RAW, A_IIO_##dev##_##ch##_INPUT,
    DUNEOS_IIO_DEV_LIST(IIO_NAME_ID)
    A_IIO_CHAN,
    A_IIO_CHAN_BEFORE = A_IIO_CHAN - 1,
    DUNEOS_IIO_CHANNEL_LIST(IIO_CHAN_ID)
#endif
};

#define DIR_(p, g)        { (p), ATTRFS_DIR, (g), 0, 0 }
#define FILE_(p, g, a, w) { (p), ATTRFS_FILE, (g), (a), (w) }

#define BLK_NODES(path, g, d)                       \
    DIR_(path, g),                                  \
    FILE_(path "/size",      g, BLK_ID(d, BLK_SIZE), 0),      \
    FILE_(path "/dev",       g, BLK_ID(d, BLK_DEV), 0),       \
    FILE_(path "/ro",        g, BLK_ID(d, BLK_RO), 0),        \
    FILE_(path "/removable", g, BLK_ID(d, BLK_REMOVABLE), 0),
#define MTD_NODES(i, name, offset, size) BLK_NODES("block/mtdblock" #i, G_NONE, i)

static const attrfs_node_t s_nodes[] = {
    DIR_("", G_NONE),
    DIR_("class", G_NONE),
    DIR_("class/power_supply", G_NONE),
    DIR_("class/power_supply/battery", G_PS),
    FILE_("class/power_supply/battery/type",        G_PS, A_PS_TYPE,     0),
    FILE_("class/power_supply/battery/status",      G_PS, A_PS_STATUS,   1),
    FILE_("class/power_supply/battery/capacity",    G_PS, A_PS_CAPACITY, 1),
    FILE_("class/power_supply/battery/voltage_now", G_PS, A_PS_VOLTAGE,  1),
    FILE_("class/power_supply/battery/present",     G_PS, A_PS_PRESENT,  1),
    DIR_("block", G_NONE),
#ifdef DUNEOS_MTD_PARTS
    DUNEOS_MTD_PARTS(MTD_NODES)
#endif
#if DUNEOS_HAS_SD
    BLK_NODES("block/mmcblk0", G_MMC, BLK_MMC)
    DIR_("block/mmcblk0/device", G_MMC),
    FILE_("block/mmcblk0/device/name", G_MMC, A_MMC_NAME, 0),
    BLK_NODES("block/mmcblk0/mmcblk0p1", G_MMC, BLK_MMC_PART)
#endif
    DIR_("fs", G_NONE),
    DIR_("fs/pstore", G_NONE),
    { "fs/pstore/console-ramoops-0", ATTRFS_SEQ, G_PSTORE, 0, 0 },
    DIR_("class/backlight", G_NONE),
    DIR_("class/backlight/backlight0", G_BL),
    FILE_("class/backlight/backlight0/brightness",        G_BL, A_BL_BRIGHTNESS, 1),
    FILE_("class/backlight/backlight0/max_brightness",    G_BL, A_BL_MAX,        0),
    FILE_("class/backlight/backlight0/actual_brightness", G_BL, A_BL_ACTUAL,     0),
#ifdef DUNEOS_IIO_CHANNEL_LIST
#define IIO_DEV "bus/iio/devices/iio:device"
#define IIO_DEV_NODES(dev, unit)                                          \
    DIR_(IIO_DEV #dev, G_IIO),                                            \
    FILE_(IIO_DEV #dev "/name", G_IIO, A_IIO_NAME_##dev, 0),
#define IIO_CHAN_NODES(dev, unit, ch, g)                                  \
    FILE_(IIO_DEV #dev "/in_voltage" #ch "_raw",   G_IIO, A_IIO_##dev##_##ch##_RAW,   0), \
    FILE_(IIO_DEV #dev "/in_voltage" #ch "_input", G_IIO, A_IIO_##dev##_##ch##_INPUT, 0),
    DIR_("bus", G_IIO),
    DIR_("bus/iio", G_IIO),
    DIR_("bus/iio/devices", G_IIO),
    DUNEOS_IIO_DEV_LIST(IIO_DEV_NODES)
    DUNEOS_IIO_CHANNEL_LIST(IIO_CHAN_NODES)
#endif
    DIR_("module", G_NONE),
    DIR_("module/supervisor", G_NONE),
    DIR_("module/supervisor/parameters", G_NONE),
    FILE_("module/supervisor/parameters/log_launches", G_NONE, A_LOG_LAUNCHES, 1),
};

static const duneos_power_supply_ops_t *s_ps_ops;
static const duneos_backlight_ops_t    *s_bl_ops;
#ifdef DUNEOS_IIO_CHANNEL_LIST
static const duneos_iio_ops_t          *s_iio_ops;
#endif

/* The values a userspace gauge writes, when no kernel driver owns the battery. */
static struct {
    uint8_t  seen;
    uint8_t  present;
    uint8_t  status;
    uint8_t  capacity;
    uint32_t voltage_uv;
} s_store;

static const char *const s_status_names[] = { "Unknown", "Charging", "Discharging", "Full" };

void duneos_sysfs_power_supply_register(const duneos_power_supply_ops_t *ops) { s_ps_ops = ops; }
void duneos_sysfs_power_supply_userspace(void)                                { s_store.seen = 1; }
void duneos_sysfs_backlight_register(const duneos_backlight_ops_t *ops)       { s_bl_ops = ops; }

void duneos_sysfs_iio_register(const duneos_iio_ops_t *ops)
{
#ifdef DUNEOS_IIO_CHANNEL_LIST
    s_iio_ops = ops;
#else
    (void)ops;
#endif
}

static bool visible(uint8_t group)
{
#if DUNEOS_HAS_SD
    if (group == G_MMC) {
        sdctl_info_t card;
        duneos_vfs_sd_info(&card);
        return card.card_bytes != 0;
    }
#endif
    if (group == G_PSTORE) return klog_prev_boot();
#ifdef DUNEOS_IIO_CHANNEL_LIST
    if (group == G_IIO) return s_iio_ops != NULL;
#endif
    return group == G_PS ? (s_ps_ops != NULL || s_store.seen) : s_bl_ops != NULL;
}

static int ps_get(duneos_power_supply_t *ps)
{
    if (s_ps_ops) {
        memset(ps, 0, sizeof(*ps));
        return s_ps_ops->get(ps);
    }
    ps->present    = s_store.present;
    ps->status     = s_store.status;
    ps->capacity   = s_store.capacity;
    ps->voltage_uv = s_store.voltage_uv;
    return 0;
}

static int put(char *buf, size_t n, unsigned long v)
{
    int len = snprintf(buf, n, "%lu\n", v);
    return len < 0 || (size_t)len >= n ? -EIO : len;
}

#ifdef DUNEOS_IIO_CHANNEL_LIST
static int iio_line(uint8_t id, char *buf, size_t n)
{
#define IIO_UNIT(dev, unit) (unit),
    static const uint8_t units[] = { DUNEOS_IIO_DEV_LIST(IIO_UNIT) };
    if (id < A_IIO_CHAN) return snprintf(buf, n, "adc%u\n", units[id - A_IIO_NAME_0]);

    if (!s_iio_ops) return -ENODEV;
    const unsigned at = id - A_IIO_CHAN;
    int v  = 0;
    int rc = s_iio_ops->read(at / 2, at % 2, &v);
    return rc < 0 ? rc : snprintf(buf, n, "%d\n", v);
}
#endif

/* Sizes in 512-byte sectors, whatever the disk's own, as Linux. */
static int blk_line(uint8_t id, char *buf, size_t n)
{
    const unsigned disk = (id - BLK_BASE) / 4u;
    const unsigned what = (id - BLK_BASE) % 4u;
    if (what == BLK_REMOVABLE) return put(buf, n, 0);
    if (disk < BLK_MMC) {
#ifdef DUNEOS_MTD_PARTS
#define MTD_SIZE(i, name, offset, size) (size),
        static const uint32_t sizes[] = { DUNEOS_MTD_PARTS(MTD_SIZE) };
        if (what == BLK_SIZE) return put(buf, n, sizes[disk] / 512u);
#endif
        return what == BLK_DEV ? snprintf(buf, n, "31:%u\n", disk) : put(buf, n, 0);
    }
#if DUNEOS_HAS_SD
    if (what == BLK_DEV && id != A_MMC_NAME) return snprintf(buf, n, "179:%u\n", disk - BLK_MMC);
    sdctl_info_t card;
    duneos_vfs_sd_info(&card);
    if (id == A_MMC_NAME) return snprintf(buf, n, "%.*s\n", SDCTL_NAME_MAX, card.card_name);
    if (what == BLK_RO) return put(buf, n, (card.health & (SDCTL_HEALTH_WP_PERM | SDCTL_HEALTH_WP_TEMP)) != 0);
    /* The partition is the size of its file system, or of the card when that is not known. */
    uint64_t bytes = disk == BLK_MMC_PART && card.fs_total ? card.fs_total : card.card_bytes;
    return put(buf, n, (unsigned long)(bytes / 512u));
#else
    return -ENODEV;
#endif
}

static int line(uint8_t id, int pid, unsigned idx, char *buf, size_t n)
{
    (void)pid;
    if (idx != 0) return 0;
    if (id >= BLK_BASE) return blk_line(id, buf, n);

    if (id <= A_PS_PRESENT) {
        if (id == A_PS_TYPE) return snprintf(buf, n, "Battery\n");
        duneos_power_supply_t ps;
        int rc = ps_get(&ps);
        if (rc < 0) return rc;
        switch (id) {
        case A_PS_STATUS: {
            uint8_t s = ps.status < 4 ? ps.status : DUNEOS_PS_UNKNOWN;
            return snprintf(buf, n, "%s\n", s_status_names[s]);
        }
        case A_PS_CAPACITY: return put(buf, n, ps.capacity);
        case A_PS_VOLTAGE:  return put(buf, n, ps.voltage_uv);
        default:            return put(buf, n, ps.present ? 1 : 0);
        }
    }

    /* A module's boolean, as Linux writes one. */
    if (id == A_LOG_LAUNCHES) return snprintf(buf, n, "%c\n", klog_launches ? 'Y' : 'N');
#ifdef DUNEOS_IIO_CHANNEL_LIST
    if (id > A_BL_ACTUAL) return iio_line(id, buf, n);
#endif
    if (!s_bl_ops) return -ENODEV;
    uint32_t v = 0;
    int      rc = 0;
    switch (id) {
    case A_BL_MAX:
        return put(buf, n, s_bl_ops->max);
    case A_BL_ACTUAL:
        rc = (s_bl_ops->get_actual ? s_bl_ops->get_actual : s_bl_ops->get)(&v);
        break;
    default:
        rc = s_bl_ops->get(&v);
        break;
    }
    return rc < 0 ? rc : put(buf, n, v);
}

static int console(uint8_t id, uint32_t *at, char *buf, size_t n)
{
    (void)id;
    return (int)klog_prev_boot_piece(at, buf, n);
}

static int parse_uint(const char *text, unsigned long max, unsigned long *out)
{
    if (text[0] < '0' || text[0] > '9') return -EINVAL;
    char         *end;
    unsigned long v = strtoul(text, &end, 10);
    if (*end != '\0' || v > max) return -EINVAL;
    *out = v;
    return 0;
}

static int write_ps(uint8_t id, const char *text)
{
    if (s_ps_ops) return -EACCES;
    unsigned long v;
    int           rc = 0;
    switch (id) {
    case A_PS_STATUS:
        rc = -EINVAL;
        for (uint8_t i = 0; i < 4; i++) {
            if (strcmp(text, s_status_names[i]) == 0) {
                s_store.status = i;
                rc             = 0;
            }
        }
        break;
    case A_PS_CAPACITY:
        rc = parse_uint(text, 100, &v);
        if (rc == 0) s_store.capacity = (uint8_t)v;
        break;
    case A_PS_VOLTAGE:
        rc = parse_uint(text, UINT32_MAX, &v);
        if (rc == 0) s_store.voltage_uv = (uint32_t)v;
        break;
    case A_PS_PRESENT:
        rc = parse_uint(text, 1, &v);
        if (rc == 0) s_store.present = (uint8_t)v;
        break;
    default:
        return -EACCES;
    }
    if (rc == 0) s_store.seen = 1;
    return rc;
}

static int write_attr(uint8_t id, const char *text, size_t n)
{
    (void)n;
    if (id <= A_PS_PRESENT) return write_ps(id, text);
    if (id == A_LOG_LAUNCHES) {
        const char *yes = "1yY", *no = "0nN";
        if (text[0] == '\0' || text[1] != '\0' || (!strchr(yes, text[0]) && !strchr(no, text[0]))) return -EINVAL;
        klog_launches = strchr(yes, text[0]) != NULL;
        return 0;
    }
    if (id != A_BL_BRIGHTNESS || !s_bl_ops || !s_bl_ops->set) return -EACCES;
    unsigned long v;
    int           rc = parse_uint(text, s_bl_ops->max, &v);
    return rc < 0 ? rc : s_bl_ops->set((uint32_t)v);
}

static const attrfs_def_t s_def = {
    .nodes   = s_nodes,
    .count   = sizeof(s_nodes) / sizeof(s_nodes[0]),
    .visible = visible,
    .line    = line,
    .seq     = console,
    .write   = write_attr,
};

static attrfs_t s_fs = { .def = &s_def };

attrfs_t *duneos_sysfs_fs(void) { return &s_fs; }

const duneos_vfs_backend_t duneos_sysfs_backend = ATTRFS_BACKEND("sysfs");
