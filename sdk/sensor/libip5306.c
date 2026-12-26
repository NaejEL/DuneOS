/*
 * libip5306 — battery backend for the IP5306 power-bank SoC (M5Stack Core).
 *
 * The IP5306 has no voltage readout over I2C: it reports the charge in four
 * steps through the LED-level register and whether it is charging, so
 * voltage_mv is 0 and percent is 0/25/50/75/100.
 *
 * Registers as M5Stack's own driver uses them (m5stack/M5Stack,
 * src/utility/Power.cpp): READ0 0x70 bit 3 = charging, READ1 0x71 bit 3 =
 * charge full, READ3 0x78 high nibble = level.
 */

#include "duneos/battery.h"
#include "duneos/board.h"
#include "duneos/smbus.h"

#include <fcntl.h>
#include <stdlib.h>
#include <unistd.h>

/* source: m5stack/M5Stack src/utility/Power.cpp (battery status reads), see the header comment */
#define IP5306_REG_READ0  0x70
/* source: m5stack/M5Stack src/utility/Power.cpp (charge-full read) */
#define IP5306_REG_READ1  0x71
/* source: m5stack/M5Stack src/utility/Power.cpp (battery level read) */
#define IP5306_REG_READ3  0x78
/* source: m5stack/M5Stack src/utility/Power.cpp, READ0 bit 3 */
#define IP5306_CHARGING   0x08
/* source: m5stack/M5Stack src/utility/Power.cpp, READ1 bit 3 */
#define IP5306_FULL       0x08

struct battery_handle {
    int bus_fd;
};

static battery_handle_t *ip5306_op_open(void)
{
    int bus = open(DUNEOS_BATTERY_I2C_DEV, O_RDWR);
    if (bus < 0) return NULL;
    battery_handle_t *h = malloc(sizeof(*h));
    if (!h) { close(bus); return NULL; }
    h->bus_fd = bus;
    return h;
}

static uint8_t level_percent(uint8_t reg)
{
    switch (reg & 0xF0) {
    case 0x00: return 100;
    case 0x80: return 75;
    case 0xC0: return 50;
    case 0xE0: return 25;
    default:   return 0;
    }
}

static int ip5306_op_read(battery_handle_t *h, battery_info_t *out)
{
    int r0 = smbus_read_byte_data(h->bus_fd, DUNEOS_BATTERY_GAUGE_ADDR, IP5306_REG_READ0);
    if (r0 < 0) return r0;
    int r1 = smbus_read_byte_data(h->bus_fd, DUNEOS_BATTERY_GAUGE_ADDR, IP5306_REG_READ1);
    if (r1 < 0) return r1;
    int r3 = smbus_read_byte_data(h->bus_fd, DUNEOS_BATTERY_GAUGE_ADDR, IP5306_REG_READ3);
    if (r3 < 0) return r3;

    out->voltage_mv = 0;
    out->percent    = level_percent((uint8_t)r3);
    if (r1 & IP5306_FULL)           out->status = BATTERY_FULL;
    else if (r0 & IP5306_CHARGING)  out->status = BATTERY_CHARGING;
    else                            out->status = BATTERY_DISCHARGING;
    return 0;
}

static void ip5306_op_close(battery_handle_t *h)
{
    if (!h) return;
    close(h->bus_fd);
    free(h);
}

const battery_backend_ops_t duneos_battery_ops = {
    .open  = ip5306_op_open,
    .read  = ip5306_op_read,
    .close = ip5306_op_close,
};
