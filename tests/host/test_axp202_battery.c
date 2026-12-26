/* The AXP202 battery backend (sdk/sensor/libaxp202.c), from the shipped source. */
#include "duneos/battery.h"
#include "tassert.h"

#include <errno.h>
#include <stdint.h>

static uint8_t s_reg[256];
static int     s_fail;

int open(const char *path, int flags, ...) { (void)path; (void)flags; return 3; }
int close(int fd) { (void)fd; return 0; }

int smbus_read_byte_data(int fd, uint8_t addr, uint8_t command)
{
    (void)fd; (void)addr;
    return command == s_fail ? -EIO : s_reg[command];
}

static int read_once(battery_info_t *out)
{
    battery_handle_t *h = duneos_battery_ops.open();
    CHECK(h != NULL);
    int rc = duneos_battery_ops.read(h, out);
    duneos_battery_ops.close(h);
    return rc;
}

int main(void)
{
    battery_info_t i = {0};
    s_fail = -1;
    s_reg[0x01] = 0x20;
    s_reg[0x78] = 0xD4;             /* 0xD48 * 1.1 mV = 3740 mV */
    s_reg[0x79] = 0x08;
    s_reg[0xB9] = 57;
    CHECK_INT(read_once(&i), 0);
    CHECK_INT(i.voltage_mv, 3740);
    CHECK_INT(i.percent, 57);
    CHECK_INT(i.status, BATTERY_DISCHARGING);

    s_reg[0x00] = 0x20;
    s_reg[0x01] = 0x60;
    CHECK_INT(read_once(&i), 0);
    CHECK_INT(i.status, BATTERY_CHARGING);

    s_reg[0x01] = 0x20;
    s_reg[0xB9] = 100;
    CHECK_INT(read_once(&i), 0);
    CHECK_INT(i.status, BATTERY_FULL);

    s_reg[0xB9] = 0x7F;             /* the gauge has no figure yet */
    CHECK_INT(read_once(&i), -EAGAIN);
    s_reg[0xB9] = 50;
    s_reg[0x01] = 0;                /* no battery */
    CHECK_INT(read_once(&i), -ENODEV);
    s_reg[0x01] = 0x20;
    s_fail = 0x78;
    CHECK_INT(read_once(&i), -EIO);
    return t_report("test_axp202_battery");
}
