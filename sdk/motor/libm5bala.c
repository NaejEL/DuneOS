/* libm5bala — see <duneos/m5bala.h>. */

#include "duneos/m5bala.h"
#include "duneos/smbus.h"

#include <errno.h>

/* The IP5306 is the Core's power chip, on the same bus as the base. Its address, register and bit
 * below are from the author's memory of M5Stack's Arduino library (src/utility/Power.cpp,
 * setPowerBoostKeepOn(): a read-modify-write of the system control register that sets or clears
 * the boost keep-on bit); the M5Stack sources and the datasheet were not reachable when this was
 * written, so none of the three is confirmed. AC28(c) of the bala spec confirms them on the bench. */
/* source: m5stack/M5Stack src/utility/Power.cpp, recalled not fetched: the IP5306 I2C address */
#define IP5306_ADDR           0x75
/* source: m5stack/M5Stack src/utility/Power.cpp, recalled not fetched: SYS_CTL0 */
#define IP5306_REG_SYS_CTL0   0x00
/* source: m5stack/M5Stack src/utility/Power.cpp, recalled not fetched: SYS_CTL0 bit 1, boost keep-on */
#define IP5306_BOOST_KEEP_ON  0x02

/* source: bench measurement recorded in <duneos/m5bala.h>; no M5Stack document was reachable */
#define REG_MOTORS  0x00
/* source: bench measurement recorded in <duneos/m5bala.h>, as REG_MOTORS */
#define REG_COUNTS  0x04

static int clamp_pwm(int v)
{
    if (v > M5BALA_PWM_MAX) return M5BALA_PWM_MAX;
    if (v < -M5BALA_PWM_MAX) return -M5BALA_PWM_MAX;
    return v;
}

static int16_t le16(const uint8_t *p)
{
    return (int16_t)((unsigned)p[0] | ((unsigned)p[1] << 8));
}

int m5bala_set_motors(int fd, int m0, int m1)
{
    int16_t a = (int16_t)clamp_pwm(m0), b = (int16_t)clamp_pwm(m1);
    uint8_t buf[4] = {
        (uint8_t)((uint16_t)a & 0xFF), (uint8_t)((uint16_t)a >> 8),
        (uint8_t)((uint16_t)b & 0xFF), (uint8_t)((uint16_t)b >> 8),
    };
    int rc = smbus_write_i2c_block(fd, M5BALA_ADDR, REG_MOTORS, buf, sizeof(buf));
    return rc < 0 ? rc : 0;
}

bool m5bala_reply_plausible(const uint8_t raw[4])
{
    if (raw[0] == 0xFF && raw[1] == 0xFF && raw[2] == 0xFF && raw[3] == 0xFF) return false;
    for (int i = 0; i < 2; i++) {
        int c = le16(&raw[2 * i]);
        if (c > M5BALA_COUNT_BOUND || c < -M5BALA_COUNT_BOUND) return false;
    }
    return true;
}

int m5bala_read_counts(int fd, int *e0, int *e1)
{
    uint8_t raw[4];
    int rc = smbus_read_i2c_block(fd, M5BALA_ADDR, REG_COUNTS, raw, sizeof(raw));
    if (rc < 0) return rc;
    if (!m5bala_reply_plausible(raw)) return -EIO;
    *e0 = le16(&raw[0]);
    *e1 = le16(&raw[2]);
    return 0;
}

int m5bala_probe(int fd)
{
    uint8_t raw[4];
    int rc = smbus_read_i2c_block(fd, M5BALA_ADDR, REG_COUNTS, raw, sizeof(raw));
    return rc < 0 ? rc : 0;
}

int m5bala_stop(int fd)
{
    int rc = -EIO;
    for (int i = 0; i < M5BALA_STOP_TRIES; i++) {
        rc = m5bala_set_motors(fd, 0, 0);
        if (rc == 0) return 0;
    }
    return rc;
}

int m5bala_boost_keep_on(int fd, bool on)
{
    int r = smbus_read_byte_data(fd, IP5306_ADDR, IP5306_REG_SYS_CTL0);
    if (r < 0) return r;
    int was = (r & IP5306_BOOST_KEEP_ON) != 0;
    if (was == on) return was;
    uint8_t v = (uint8_t)(on ? r | IP5306_BOOST_KEEP_ON : r & ~IP5306_BOOST_KEEP_ON);
    int rc = smbus_write_byte_data(fd, IP5306_ADDR, IP5306_REG_SYS_CTL0, v);
    if (rc < 0) return rc;
    r = smbus_read_byte_data(fd, IP5306_ADDR, IP5306_REG_SYS_CTL0);
    if (r < 0) return r;
    return r == v ? was : -EIO;
}
