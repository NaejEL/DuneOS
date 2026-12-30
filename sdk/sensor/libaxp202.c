/*
 * libaxp202 — battery backend for the AXP202 power chip.
 *
 * Reads only: the kernel owns the chip's writes and refuses one from here with EBUSY.
 * Registers as the maker's library uses them (Xinyuan-LilyGO/TTGO_TWatch_Library,
 * src/drive/axp): 0x00 bit 5 = USB present, 0x01 bit 6 = charging, 0x01 bit 5 = battery
 * connected, 0x78/0x79 = voltage in 1.1 mV steps (8 + 4 bits), 0xB9 = percent, above 100
 * while the gauge has none.
 */

#include "duneos/battery.h"
#include "duneos/board.h"
#include "duneos/smbus.h"

#include <errno.h>
#include <fcntl.h>
#include <stdlib.h>
#include <unistd.h>

#define AXP202_REG_STATUS    0x00
#define AXP202_REG_CHARGE    0x01
#define AXP202_REG_VBAT_H8   0x78
#define AXP202_REG_VBAT_L4   0x79
#define AXP202_REG_PERCENT   0xB9
#define AXP202_USB_PRESENT   0x20
#define AXP202_BAT_PRESENT   0x20
#define AXP202_CHARGING      0x40

struct battery_handle {
    int bus_fd;
};

static battery_handle_t *axp202_op_open(void)
{
    int bus = open(DUNEOS_BATTERY_I2C_DEV, O_RDWR);
    if (bus < 0) return NULL;
    battery_handle_t *h = malloc(sizeof(*h));
    if (!h) { close(bus); return NULL; }
    h->bus_fd = bus;
    return h;
}

static int reg(battery_handle_t *h, uint8_t r)
{
    return smbus_read_byte_data(h->bus_fd, DUNEOS_BATTERY_GAUGE_ADDR, r);
}

static int axp202_op_read(battery_handle_t *h, battery_info_t *out)
{
    int status = reg(h, AXP202_REG_STATUS);
    if (status < 0) return status;
    int charge = reg(h, AXP202_REG_CHARGE);
    if (charge < 0) return charge;
    if (!(charge & AXP202_BAT_PRESENT)) return -ENODEV;
    int hi = reg(h, AXP202_REG_VBAT_H8);
    if (hi < 0) return hi;
    int lo = reg(h, AXP202_REG_VBAT_L4);
    if (lo < 0) return lo;
    int pct = reg(h, AXP202_REG_PERCENT);
    if (pct < 0) return pct;
    if (pct > 100) return -EAGAIN;

    out->voltage_mv = (uint16_t)(((hi << 4) | (lo & 0x0F)) * 11 / 10);
    out->percent    = (uint8_t)pct;
    if (charge & AXP202_CHARGING)
        out->status = BATTERY_CHARGING;
    else
        out->status = (status & AXP202_USB_PRESENT) && out->percent == 100 ? BATTERY_FULL
                                                                           : BATTERY_DISCHARGING;
    return 0;
}

static void axp202_op_close(battery_handle_t *h)
{
    if (!h) return;
    close(h->bus_fd);
    free(h);
}

const battery_backend_ops_t duneos_battery_ops = {
    .open  = axp202_op_open,
    .read  = axp202_op_read,
    .close = axp202_op_close,
};
