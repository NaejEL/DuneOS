#pragma once

#include <stdint.h>

#include "vfs_attrfs.h"

/*
 * /sys: the attributes Linux tools expect, and no more (ADR 084).
 *
 *   /sys/class/power_supply/battery/{type,status,capacity,voltage_now,present}
 *   /sys/class/backlight/backlight0/{brightness,max_brightness,actual_brightness}
 *   /sys/bus/iio/devices/iio:deviceN/{name,in_voltageC_raw,in_voltageC_input}, one device per ADC
 *     unit and only the channels of DUNEOS_IIO_CHANNEL_LIST
 *   /sys/block/{mtdblockN,mmcblk0,mmcblk0/mmcblk0p1}/{size,dev,ro,removable}: one mtdblock per
 *     flash partition, and mmcblk0 (with device/name) while a card answers. No such node is in
 *     /dev: an app cannot open a disk (ADR 055)
 *   /sys/fs/pstore/console-ramoops-0, the log of the boot before this one, there only while
 *     the ring still holds some of its lines
 *
 * A kernel driver that owns the hardware registers its ops and the tree reads them. A
 * battery with no kernel driver (a gauge read in userspace by battery_daemon) is a small
 * store the daemon writes through the attributes: a named deviation from Linux, where the
 * kernel driver owns the values (ADR 019). Reading needs FS_READ, writing needs the
 * device's bit (BATTERY or FB) and FS_WRITE, judged by fs_perm.c.
 */

#define DUNEOS_PS_UNKNOWN      0
#define DUNEOS_PS_CHARGING     1
#define DUNEOS_PS_DISCHARGING  2
#define DUNEOS_PS_FULL         3

typedef struct {
    uint8_t  present;       /* 0 or 1 */
    uint8_t  status;        /* DUNEOS_PS_* */
    uint8_t  capacity;      /* 0..100 */
    uint32_t voltage_uv;    /* microvolts, as Linux */
} duneos_power_supply_t;

typedef struct {
    /* 0 or -errno. Called on the reader's task, so it may sample hardware. */
    int (*get)(duneos_power_supply_t *out);
} duneos_power_supply_ops_t;

typedef struct {
    uint32_t max;                               /* max_brightness */
    int    (*get)(uint32_t *level);             /* brightness */
    int    (*get_actual)(uint32_t *level);      /* actual_brightness: 0 while the screen is off */
    int    (*set)(uint32_t level);              /* 0 or -errno; level <= max */
} duneos_backlight_ops_t;

typedef struct {
    /* One sample of the index-th channel of DUNEOS_IIO_CHANNEL_LIST, raw or in millivolts at the
     * pin: 0 or -errno. Called on the reader's task. */
    int (*read)(unsigned index, bool mv, int *out);
} duneos_iio_ops_t;

/* A second registration replaces the first. */
void duneos_sysfs_power_supply_register(const duneos_power_supply_ops_t *ops);
void duneos_sysfs_backlight_register(const duneos_backlight_ops_t *ops);
void duneos_sysfs_iio_register(const duneos_iio_ops_t *ops);

/* The board declares a battery that no kernel driver serves (a gauge in userspace): the
 * attributes exist, `present` reads 0, until the gauge daemon writes them. */
void duneos_sysfs_power_supply_userspace(void);

extern const duneos_vfs_backend_t duneos_sysfs_backend;
attrfs_t *duneos_sysfs_fs(void);
