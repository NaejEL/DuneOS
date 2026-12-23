#pragma once

#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

/*
 * The battery, as Linux's power_supply class serves it (ADR 019, ADR 084):
 *
 *   /sys/class/power_supply/battery/{type,status,capacity,voltage_now,present}
 *
 * text attributes, voltage in microvolts. Reading needs FS_READ, writing BATTERY and
 * FS_WRITE. A board whose gauge is a kernel driver (an ADC divider) is read-only; where the
 * gauge is a userspace library (battery_daemon) the daemon writes the attributes: a named
 * deviation, Linux's kernel driver owns them. There is no device node and no ioctl.
 *
 * battery_info_t is the snapshot the SDK's backends fill and the helpers below move to and
 * from the attributes. The file keeps its old name for the apps that include it.
 */

#define BATTERY_DISCHARGING  0
#define BATTERY_CHARGING     1
#define BATTERY_FULL         2

typedef struct {
    uint16_t voltage_mv;   /* raw cell voltage in millivolts */
    uint8_t  percent;      /* 0–100 */
    uint8_t  status;       /* BATTERY_DISCHARGING | CHARGING | FULL */
} battery_info_t;

#define BATTERY_SYS_DIR  "/sys/class/power_supply/battery/"

/* `path` is a whole attribute path (BATTERY_SYS_DIR "name"): no snprintf in the reader, whose
 * code every app that shows the battery carries in its exec pool. */
static __attribute__((noinline, unused)) int battery_sys_get(const char *path, char *buf, size_t n)
{
    int fd = open(path, O_RDONLY);
    if (fd < 0) return -1;
    ssize_t got = read(fd, buf, n - 1);
    close(fd);
    if (got <= 0) return -1;
    buf[got] = '\0';
    return 0;
}

/* An unsigned decimal attribute; 0 on success. */
static __attribute__((noinline, unused)) int battery_sys_num(const char *path, unsigned long *out)
{
    char v[16];
    if (battery_sys_get(path, v, sizeof(v)) != 0) return -1;
    unsigned long n = 0;
    for (const char *p = v; *p >= '0' && *p <= '9'; p++) n = n * 10 + (unsigned long)(*p - '0');
    *out = n;
    return 0;
}

static inline int battery_sys_put(const char *attr, const char *text)
{
    char path[64];
    snprintf(path, sizeof(path), BATTERY_SYS_DIR "%s", attr);
    int fd = open(path, O_WRONLY);
    if (fd < 0) return -1;
    size_t  len = strlen(text);
    ssize_t put = write(fd, text, len);
    close(fd);
    return put == (ssize_t)len ? 0 : -1;
}

/* 0 when a battery is present and its capacity could be read, -1 otherwise. noinline: the
 * statusbar reads it from two places, and an inlined copy costs each app's exec pool. */
static __attribute__((noinline, unused)) int battery_sys_read(battery_info_t *out)
{
    unsigned long n;
    char v[16];
    if (battery_sys_num(BATTERY_SYS_DIR "present", &n) != 0 || n != 1) return -1;
    if (battery_sys_num(BATTERY_SYS_DIR "capacity", &n) != 0) return -1;
    memset(out, 0, sizeof(*out));
    out->percent = n > 100 ? 100 : (uint8_t)n;

    if (battery_sys_num(BATTERY_SYS_DIR "voltage_now", &n) == 0)
        out->voltage_mv = n / 1000 > 0xFFFF ? 0xFFFF : (uint16_t)(n / 1000);
    if (battery_sys_get(BATTERY_SYS_DIR "status", v, sizeof(v)) == 0)
        out->status = v[0] == 'C' ? BATTERY_CHARGING : v[0] == 'F' ? BATTERY_FULL
                                                                    : BATTERY_DISCHARGING;
    return 0;
}

/* Percent and status only, for the status bar: no voltage read. 0 when a battery is present. */
static __attribute__((noinline, unused)) int battery_sys_level(battery_info_t *out)
{
    char v[16];
    if (battery_sys_get(BATTERY_SYS_DIR "present", v, sizeof(v)) != 0 || v[0] != '1') return -1;
    if (battery_sys_get(BATTERY_SYS_DIR "capacity", v, sizeof(v)) != 0) return -1;
    unsigned n = 0;
    for (const char *p = v; *p >= '0' && *p <= '9'; p++) n = n * 10 + (unsigned)(*p - '0');
    out->percent = (uint8_t)n;
    if (battery_sys_get(BATTERY_SYS_DIR "status", v, sizeof(v)) != 0) v[0] = 0;
    out->status = v[0] == 'C' ? BATTERY_CHARGING : v[0] == 'F' ? BATTERY_FULL
                                                               : BATTERY_DISCHARGING;
    return 0;
}

/* The gauge daemon's side; 0 when every attribute was written. */
static inline int battery_sys_write(const battery_info_t *in)
{
    static const char *const status[] = { "Discharging", "Charging", "Full" };
    char v[16];
    int  rc = battery_sys_put("present", "1\n");
    snprintf(v, sizeof(v), "%u\n", (unsigned)in->percent);
    rc |= battery_sys_put("capacity", v);
    snprintf(v, sizeof(v), "%lu\n", (unsigned long)in->voltage_mv * 1000ul);
    rc |= battery_sys_put("voltage_now", v);
    snprintf(v, sizeof(v), "%s\n", status[in->status < 3 ? in->status : 0]);
    rc |= battery_sys_put("status", v);
    return rc;
}
