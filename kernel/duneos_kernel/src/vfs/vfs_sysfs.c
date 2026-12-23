#include "vfs_sysfs.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { G_NONE, G_PS, G_BL };

enum {
    A_PS_TYPE, A_PS_STATUS, A_PS_CAPACITY, A_PS_VOLTAGE, A_PS_PRESENT,
    A_BL_BRIGHTNESS, A_BL_MAX, A_BL_ACTUAL,
};

#define DIR_(p, g)        { (p), ATTRFS_DIR, (g), 0, 0 }
#define FILE_(p, g, a, w) { (p), ATTRFS_FILE, (g), (a), (w) }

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
    DIR_("class/backlight", G_NONE),
    DIR_("class/backlight/backlight0", G_BL),
    FILE_("class/backlight/backlight0/brightness",        G_BL, A_BL_BRIGHTNESS, 1),
    FILE_("class/backlight/backlight0/max_brightness",    G_BL, A_BL_MAX,        0),
    FILE_("class/backlight/backlight0/actual_brightness", G_BL, A_BL_ACTUAL,     0),
};

static const duneos_power_supply_ops_t *s_ps_ops;
static const duneos_backlight_ops_t    *s_bl_ops;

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

static bool visible(uint8_t group)
{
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

static int line(uint8_t id, int pid, unsigned idx, char *buf, size_t n)
{
    (void)pid;
    if (idx != 0) return 0;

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
    .write   = write_attr,
};

static attrfs_t s_fs = { .def = &s_def };

attrfs_t *duneos_sysfs_fs(void) { return &s_fs; }

const duneos_vfs_backend_t duneos_sysfs_backend = ATTRFS_BACKEND("sysfs");
