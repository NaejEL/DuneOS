/*
 * test_ip5306.c — the IP5306 battery backend (sdk/sensor/libip5306.c), from the
 * shipped source, against a fake SMBus.
 */
#include "duneos/battery.h"
#include "tassert.h"

#include <errno.h>
#include <stdint.h>

#define REG_READ0 0x70
#define REG_READ1 0x71
#define REG_READ3 0x78

static struct {
    int     r0, r1, r3;
    int     fail_reg;
    int     calls;
    uint8_t addr;
} g;

int open(const char *path, int flags, ...)
{
    (void)path; (void)flags;
    return 3;
}

int close(int fd)
{
    (void)fd;
    return 0;
}

int smbus_read_byte_data(int fd, uint8_t addr, uint8_t command)
{
    (void)fd;
    g.calls++;
    g.addr = addr;
    if (command == g.fail_reg) return -EIO;
    switch (command) {
    case REG_READ0: return g.r0;
    case REG_READ1: return g.r1;
    case REG_READ3: return g.r3;
    default:        return -EINVAL;
    }
}

static void regs(int r0, int r1, int r3)
{
    g.r0 = r0; g.r1 = r1; g.r3 = r3;
    g.fail_reg = 0;
}

static int read_once(battery_info_t *out)
{
    battery_handle_t *h = duneos_battery_ops.open();
    CHECK(h != NULL);
    int rc = duneos_battery_ops.read(h, out);
    duneos_battery_ops.close(h);
    return rc;
}

static void test_the_level_nibble_maps_to_quarters(void)
{
    static const struct { int reg; int percent; } want[] = {
        { 0x00, 100 }, { 0x80, 75 }, { 0xC0, 50 }, { 0xE0, 25 },
        { 0x40, 0 },   { 0xF0, 0 },
    };
    for (unsigned i = 0; i < sizeof(want) / sizeof(want[0]); i++) {
        regs(0, 0, want[i].reg);
        battery_info_t info = { 0 };
        CHECK_INT(read_once(&info), 0);
        CHECK_INT(info.percent, want[i].percent);
        CHECK_INT(info.voltage_mv, 0);
    }
}

static void test_only_the_high_nibble_counts(void)
{
    regs(0, 0, 0x8F);
    battery_info_t info = { 0 };
    CHECK_INT(read_once(&info), 0);
    CHECK_INT(info.percent, 75);
}

static void test_the_bench_values_read_full_and_100(void)
{
    regs(0x19, 0xA8, 0x00);
    battery_info_t info = { 0 };
    CHECK_INT(read_once(&info), 0);
    CHECK_INT(info.status, BATTERY_FULL);
    CHECK_INT(info.percent, 100);
    CHECK_INT(g.addr, 0x75);
}

static void test_charging_and_discharging(void)
{
    battery_info_t info = { 0 };
    regs(0x08, 0x00, 0xC0);
    CHECK_INT(read_once(&info), 0);
    CHECK_INT(info.status, BATTERY_CHARGING);

    regs(0x00, 0x00, 0xC0);
    CHECK_INT(read_once(&info), 0);
    CHECK_INT(info.status, BATTERY_DISCHARGING);
}

static void test_a_bus_error_is_returned_and_leaves_the_result_alone(void)
{
    static const int regs_read[] = { REG_READ0, REG_READ1, REG_READ3 };
    for (unsigned i = 0; i < 3; i++) {
        regs(0x08, 0x08, 0x00);
        g.fail_reg = regs_read[i];
        battery_info_t info = { .voltage_mv = 1234, .percent = 42, .status = BATTERY_CHARGING };
        CHECK_INT(read_once(&info), -EIO);
        CHECK_INT(info.voltage_mv, 1234);
        CHECK_INT(info.percent, 42);
        CHECK_INT(info.status, BATTERY_CHARGING);
    }
}

int main(void)
{
    test_the_level_nibble_maps_to_quarters();
    test_only_the_high_nibble_counts();
    test_the_bench_values_read_full_and_100();
    test_charging_and_discharging();
    test_a_bus_error_is_returned_and_leaves_the_result_alone();
    return t_report("test_ip5306");
}
