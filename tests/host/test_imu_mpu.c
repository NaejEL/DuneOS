/*
 * test_imu_mpu.c — <duneos/imu.h> and the MPU backend (sdk/sensor/imu.c,
 * libmpu9250.c), from the shipped sources, against a fake SMBus.
 */
#include "duneos/imu.h"
#include "tassert.h"

#include <errno.h>
#include <math.h>
#include <stdint.h>
#include <string.h>

#define STD_G 9.80665f

static struct {
    uint8_t  who;
    int      who_err;                 /* -errno returned for the WHO_AM_I read, 0 = none */
    int      write_err_reg;           /* -1 = none */
    int      burst_err;
    int      burst_len;               /* what the block read reports */
    uint8_t  burst[14];
    struct { uint8_t reg, val; } wr[16];
    int      nwr;
    uint8_t  addr;
    int      nburst;
    int16_t  gyro_script[64][3];      /* raw gyro per burst, when script_on */
    int      script_on, script_n;
} g;

static void fake_reset(void)
{
    memset(&g, 0, sizeof(g));
    g.who = 0x71;
    g.write_err_reg = -1;
    g.burst_len = 14;
}

int open(const char *path, int flags, ...) { (void)path; (void)flags; return 3; }
int close(int fd) { (void)fd; return 0; }

int smbus_read_byte_data(int fd, uint8_t addr, uint8_t command)
{
    (void)fd;
    g.addr = addr;
    if (command != 0x75) return -EINVAL;
    if (g.who_err) return g.who_err;
    return g.who;
}

int smbus_write_byte_data(int fd, uint8_t addr, uint8_t command, uint8_t value)
{
    (void)fd;
    g.addr = addr;
    if (command == g.write_err_reg) return -EIO;
    if (g.nwr < 16) { g.wr[g.nwr].reg = command; g.wr[g.nwr].val = value; g.nwr++; }
    return 0;
}

static void put16(uint8_t *p, int16_t v)
{
    p[0] = (uint8_t)((uint16_t)v >> 8);
    p[1] = (uint8_t)((uint16_t)v & 0xFF);
}

int smbus_read_i2c_block(int fd, uint8_t addr, uint8_t command, uint8_t *buf, uint8_t len)
{
    (void)fd;
    g.addr = addr;
    if (command != 0x3B || len != 14) return -EINVAL;
    if (g.burst_err) return g.burst_err;
    if (g.script_on) {
        int k = g.nburst < g.script_n ? g.nburst : g.script_n - 1;
        for (int i = 0; i < 3; i++) put16(g.burst + 8 + 2 * i, g.gyro_script[k][i]);
    }
    g.nburst++;
    memcpy(buf, g.burst, 14);
    return g.burst_len;
}

static int reg_written(int reg)
{
    for (int i = 0; i < g.nwr; i++)
        if (g.wr[i].reg == reg) return g.wr[i].val;
    return -1;
}

static int near(float a, float b, float tol) { return fabsf(a - b) <= tol; }

static void test_init_writes_the_documented_registers(void)
{
    fake_reset();
    imu_t d;
    CHECK_INT(imu_init_fd(&d, 3, 0x68, imu_default_config()), 0);
    CHECK_INT(g.addr, 0x68);
    CHECK_INT(d.who, 0x71);
    CHECK_INT(reg_written(0x6B), 0x01);   /* PWR_MGMT_1: awake, gyro PLL clock */
    CHECK_INT(reg_written(0x19), 0x00);   /* SMPLRT_DIV */
    CHECK_INT(reg_written(0x1A), 0x02);   /* CONFIG DLPF_CFG 2 = 92 Hz */
    CHECK_INT(reg_written(0x1B), 0x08);   /* GYRO_CONFIG 500 dps = FS_SEL 1 << 3 */
    CHECK_INT(reg_written(0x1C), 0x08);   /* ACCEL_CONFIG 4 g = AFS_SEL 1 << 3 */
    CHECK_INT(reg_written(0x1D), 0x02);   /* ACCEL_CONFIG2 */
    CHECK_INT(g.nwr, 6);
    CHECK_INT(g.wr[0].reg, 0x6B);         /* woken before anything is configured */
}

static void test_other_ranges_map_to_their_selectors(void)
{
    fake_reset();
    imu_t d;
    imu_config_t c = { .accel_g = 16, .gyro_dps = 2000, .dlpf_hz = 5 };
    CHECK_INT(imu_init_fd(&d, 3, 0x68, &c), 0);
    CHECK_INT(reg_written(0x1A), 6);
    CHECK_INT(reg_written(0x1B), 0x18);
    CHECK_INT(reg_written(0x1C), 0x18);

    fake_reset();
    imu_config_t bad = { .accel_g = 3, .gyro_dps = 500, .dlpf_hz = 92 };
    CHECK_INT(imu_init_fd(&d, 3, 0x68, &bad), -EINVAL);
    CHECK_INT(g.nwr, 0);
}

static void test_who_am_i(void)
{
    static const uint8_t ok[] = { 0x71, 0x73, 0x70, 0x68 };
    for (unsigned i = 0; i < sizeof(ok); i++) {
        fake_reset();
        g.who = ok[i];
        imu_t d;
        CHECK_INT(imu_init_fd(&d, 3, 0x68, NULL), 0);
        CHECK_INT(d.who, ok[i]);
    }
    static const uint8_t bad[] = { 0x00, 0x19, 0x72, 0xFF };   /* 0x19 = MPU6886's neighbour */
    for (unsigned i = 0; i < sizeof(bad); i++) {
        fake_reset();
        g.who = bad[i];
        imu_t d;
        CHECK_INT(imu_init_fd(&d, 3, 0x68, NULL), -ENODEV);
        CHECK_INT(d.who, bad[i]);
        CHECK_INT(g.nwr, 0);               /* an unknown chip is not written to */
    }
    fake_reset();
    g.who_err = -EIO;
    imu_t d;
    CHECK_INT(imu_init_fd(&d, 3, 0x68, NULL), -EIO);
}

static void test_init_write_failure_is_returned(void)
{
    fake_reset();
    g.write_err_reg = 0x1B;
    imu_t d;
    CHECK_INT(imu_init_fd(&d, 3, 0x68, NULL), -EIO);
}

static void test_burst_decodes_to_si(void)
{
    fake_reset();
    imu_t d;
    CHECK_INT(imu_init_fd(&d, 3, 0x68, NULL), 0);
    /* Bytes 0-5 accel XYZ, 6-7 temp, 8-13 gyro XYZ, all signed big-endian.
     * +-4 g: 8192 LSB per g, so ax = 8192 -> 1 g = 9.80665 m/s^2, ay = -4096 -> -0.5 g,
     * az = 16384 -> 2 g.
     * +-500 dps: 65.536 LSB per dps, so gx = 6554 -> 100.006 dps = 1.74544 rad/s,
     * gy = -655 -> -9.994 dps; gz = 0.
     * Temperature: -3339 / 333.87 + 21 = 11.0 C. */
    put16(g.burst + 0, 8192);
    put16(g.burst + 2, -4096);
    put16(g.burst + 4, 16384);
    put16(g.burst + 6, -3339);
    put16(g.burst + 8, 6554);
    put16(g.burst + 10, -655);
    put16(g.burst + 12, 0);
    imu_sample_t s;
    CHECK_INT(imu_read(&d, &s), 0);
    CHECK(near(s.accel[0], STD_G, 1e-4f));
    CHECK(near(s.accel[1], -0.5f * STD_G, 1e-4f));
    CHECK(near(s.accel[2], 2.0f * STD_G, 1e-4f));
    CHECK(near(s.gyro[0], 100.006f * 0.0174532925f, 1e-4f));
    CHECK(near(s.gyro[1], -9.994f * 0.0174532925f, 1e-4f));
    CHECK(near(s.gyro[2], 0.0f, 1e-6f));
    CHECK(near(s.temp_c, 11.0f, 0.01f));
}

static void test_an_i2c_error_leaves_the_output_alone(void)
{
    fake_reset();
    imu_t d;
    CHECK_INT(imu_init_fd(&d, 3, 0x68, NULL), 0);
    imu_sample_t s;
    for (int i = 0; i < 3; i++) { s.accel[i] = 1.5f; s.gyro[i] = -2.5f; }
    s.temp_c = 42.0f;
    g.burst_err = -ENXIO;
    CHECK_INT(imu_read(&d, &s), -ENXIO);
    g.burst_err = 0;
    g.burst_len = 9;                       /* a short block is an error too */
    CHECK_INT(imu_read(&d, &s), -EIO);
    for (int i = 0; i < 3; i++) { CHECK(s.accel[i] == 1.5f); CHECK(s.gyro[i] == -2.5f); }
    CHECK(s.temp_c == 42.0f);
}

static void test_all_48_signed_permutations(void)
{
    static const int perms[6][3] = { {0,1,2}, {0,2,1}, {1,0,2}, {1,2,0}, {2,0,1}, {2,1,0} };
    const float chip[3] = { 1.0f, 20.0f, 300.0f };
    int count = 0;
    for (int p = 0; p < 6; p++)
        for (int s = 0; s < 8; s++) {
            int sign[3] = { (s & 1) ? -1 : 1, (s & 2) ? -1 : 1, (s & 4) ? -1 : 1 };
            float out[3];
            imu_axis_apply(perms[p], sign, chip, out);
            /* Reference: the board axis i is sign[i] * chip[perm[i]]; the chip values
             * are distinct powers of the same scale so a wrong pick shows. */
            for (int i = 0; i < 3; i++) {
                float want = (float)sign[i] * chip[perms[p][i]];
                CHECK(out[i] == want);
            }
            count++;
        }
    CHECK_INT(count, 48);
}

static void test_axis_apply_may_alias(void)
{
    const int idx[3] = { 2, 0, 1 }, sign[3] = { 1, -1, 1 };
    float v[3] = { 1, 2, 3 };
    imu_axis_apply(idx, sign, v, v);
    CHECK(v[0] == 3 && v[1] == -1 && v[2] == 2);
}

static void feed_gyro(const int16_t (*raw)[3], int n)
{
    memcpy(g.gyro_script, raw, (size_t)n * sizeof(raw[0]));
    g.script_n = n;
    g.script_on = 1;
    g.nburst = 0;
}

static void test_bias_is_the_mean_of_a_still_series(void)
{
    fake_reset();
    imu_t d;
    CHECK_INT(imu_init_fd(&d, 3, 0x68, NULL), 0);
    /* 500 dps: 1 raw LSB = 0.000266313 rad/s. Series x: 100, 110, 90, 100 (mean 100),
     * y: -50 x4 (mean -50), z: 0, 4, -4, 0 (mean 0). Peak to peak: x 20 LSB, z 8 LSB. */
    const int16_t raw[4][3] = { {100, -50, 0}, {110, -50, 4}, {90, -50, -4}, {100, -50, 0} };
    feed_gyro(raw, 4);
    const float lsb = 500.0f * 0.0174532925f / 32768.0f;
    CHECK_INT(imu_calibrate_gyro(&d, 4, 0, 30.0f * lsb), 0);
    CHECK(near(d.gyro_bias[0], 100.0f * lsb, 1e-6f));
    CHECK(near(d.gyro_bias[1], -50.0f * lsb, 1e-6f));
    CHECK(near(d.gyro_bias[2], 0.0f, 1e-6f));

    /* A read now subtracts it: raw 100 on x reads 0. */
    const int16_t one[1][3] = { {100, -50, 0} };
    feed_gyro(one, 1);
    imu_sample_t s;
    CHECK_INT(imu_read(&d, &s), 0);
    CHECK(near(s.gyro[0], 0.0f, 1e-6f));
    CHECK(near(s.gyro[1], 0.0f, 1e-6f));
}

static void test_a_moving_sensor_is_refused_and_the_bias_kept(void)
{
    fake_reset();
    imu_t d;
    CHECK_INT(imu_init_fd(&d, 3, 0x68, NULL), 0);
    d.gyro_bias[0] = 0.125f;
    const int16_t raw[3][3] = { {0, 0, 0}, {0, 0, 1000}, {0, 0, 0} };
    feed_gyro(raw, 3);
    const float lsb = 500.0f * 0.0174532925f / 32768.0f;
    /* z peak to peak = 1000 LSB = 0.266 rad/s, above the 0.1 limit. */
    CHECK_INT(imu_calibrate_gyro(&d, 3, 0, 0.1f), -EAGAIN);
    CHECK(d.gyro_bias[0] == 0.125f);
    /* Exactly at the limit is still still. */
    feed_gyro(raw, 3);
    CHECK_INT(imu_calibrate_gyro(&d, 3, 0, 1000.0f * lsb + 1e-6f), 0);
    CHECK_INT(imu_calibrate_gyro(&d, 0, 0, 1.0f), -EINVAL);
}

static int stop_after(void *ctx)
{
    int *left = ctx;
    return (*left)-- <= 0;
}

static void test_a_stop_request_ends_the_calibration_and_keeps_the_bias(void)
{
    fake_reset();
    imu_t d;
    CHECK_INT(imu_init_fd(&d, 3, 0x68, NULL), 0);
    d.gyro_bias[1] = 0.25f;
    const int16_t raw[4][3] = { {7, 7, 7}, {7, 7, 7}, {7, 7, 7}, {7, 7, 7} };
    feed_gyro(raw, 4);
    int left = 2;
    CHECK_INT(imu_calibrate_gyro_stoppable(&d, 4, 0, 1.0f, stop_after, &left), -ECANCELED);
    CHECK(d.gyro_bias[1] == 0.25f);
    feed_gyro(raw, 4);
    left = 100;
    CHECK_INT(imu_calibrate_gyro_stoppable(&d, 4, 0, 1.0f, stop_after, &left), 0);
}

static void test_a_failing_read_aborts_the_calibration(void)
{
    fake_reset();
    imu_t d;
    CHECK_INT(imu_init_fd(&d, 3, 0x68, NULL), 0);
    d.gyro_bias[2] = 0.5f;
    g.burst_err = -EIO;
    CHECK_INT(imu_calibrate_gyro(&d, 5, 0, 1.0f), -EIO);
    CHECK(d.gyro_bias[2] == 0.5f);
}

static void test_open_goes_through_the_board_macros(void)
{
    fake_reset();
    imu_t d;
    CHECK_INT(imu_open(&d, NULL), 0);
    CHECK_INT(g.addr, 0x68);
    imu_close(&d);
    CHECK_INT(d.fd, -1);

    fake_reset();
    g.who = 0x19;
    CHECK_INT(imu_open(&d, NULL), -ENODEV);
}

int main(void)
{
    test_init_writes_the_documented_registers();
    test_other_ranges_map_to_their_selectors();
    test_who_am_i();
    test_init_write_failure_is_returned();
    test_burst_decodes_to_si();
    test_an_i2c_error_leaves_the_output_alone();
    test_all_48_signed_permutations();
    test_axis_apply_may_alias();
    test_bias_is_the_mean_of_a_still_series();
    test_a_moving_sensor_is_refused_and_the_bias_kept();
    test_a_stop_request_ends_the_calibration_and_keeps_the_bias();
    test_a_failing_read_aborts_the_calibration();
    test_open_goes_through_the_board_macros();
    return t_report("test_imu_mpu");
}
