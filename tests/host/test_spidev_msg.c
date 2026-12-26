/*
 * 24.12 — the pure half of /dev/spidev: request decoding and message
 * validation, from the SHIPPED spidev_msg.c. The _IOR commands have bit 31
 * set, so every one of them reaches the decoder as a negative int.
 */

#include "spidev_msg.h"
#include "tassert.h"

#include <errno.h>
#include <string.h>

#define MAX_HZ 40000000u

static spidev_req_t decode_ok(int cmd)
{
    spidev_req_t r = { 0, 0 };
    CHECK_INT(spidev_decode_request(cmd, &r), 0);
    return r;
}

static void test_decode_scalars(void)
{
    CHECK_INT(decode_ok(SPI_IOC_RD_MODE).kind, SPIDEV_REQ_RD_MODE);
    CHECK_INT(decode_ok(SPI_IOC_WR_MODE).kind, SPIDEV_REQ_WR_MODE);
    CHECK_INT(decode_ok(SPI_IOC_RD_MODE32).kind, SPIDEV_REQ_RD_MODE32);
    CHECK_INT(decode_ok(SPI_IOC_WR_MODE32).kind, SPIDEV_REQ_WR_MODE32);
    CHECK_INT(decode_ok(SPI_IOC_RD_LSB_FIRST).kind, SPIDEV_REQ_RD_LSB_FIRST);
    CHECK_INT(decode_ok(SPI_IOC_WR_LSB_FIRST).kind, SPIDEV_REQ_WR_LSB_FIRST);
    CHECK_INT(decode_ok(SPI_IOC_RD_BITS_PER_WORD).kind, SPIDEV_REQ_RD_BITS);
    CHECK_INT(decode_ok(SPI_IOC_WR_BITS_PER_WORD).kind, SPIDEV_REQ_WR_BITS);
    CHECK_INT(decode_ok(SPI_IOC_RD_MAX_SPEED_HZ).kind, SPIDEV_REQ_RD_SPEED);
    CHECK_INT(decode_ok(SPI_IOC_WR_MAX_SPEED_HZ).kind, SPIDEV_REQ_WR_SPEED);
    CHECK((int)SPI_IOC_RD_MAX_SPEED_HZ < 0);
}

static void test_decode_message(void)
{
    static const unsigned counts[] = { 1, 2, 16 };
    for (unsigned i = 0; i < 3; i++) {
        spidev_req_t r;
        int cmd = (int)SPI_IOC_MESSAGE(counts[i]);
        CHECK_INT(spidev_decode_request(cmd, &r), 0);
        CHECK_INT(r.kind, SPIDEV_REQ_MESSAGE);
        CHECK_INT(r.count, counts[i]);
    }
}

static void test_decode_rejections(void)
{
    spidev_req_t r;
    /* A size field that is not a whole number of 32-byte transfers. */
    int odd = (int)DUNEOS_IOC(DUNEOS_IOC_WRITE, SPI_IOC_MAGIC, 0, 33);
    CHECK_INT(spidev_decode_request(odd, &r), -EINVAL);
    /* Another subsystem's magic, a spidev number that does not exist, and a
     * read-direction message. */
    CHECK_INT(spidev_decode_request(0x5401, &r), -ENOTTY);
    CHECK_INT(spidev_decode_request((int)DUNEOS_IOC(DUNEOS_IOC_READ, SPI_IOC_MAGIC, 9, 1), &r),
              -ENOTTY);
    CHECK_INT(spidev_decode_request((int)DUNEOS_IOC(DUNEOS_IOC_READ, SPI_IOC_MAGIC, 0, 32), &r),
              -ENOTTY);
    /* The right number with the wrong operand width. */
    CHECK_INT(spidev_decode_request((int)DUNEOS_IOC(DUNEOS_IOC_WRITE, SPI_IOC_MAGIC, 1, 4), &r),
              -ENOTTY);
}

static void test_settings(void)
{
    for (uint32_t m = 0; m <= 3; m++) CHECK_INT(spidev_mode_valid(m), 0);
    static const uint32_t bad_modes[] = { SPI_CS_HIGH, SPI_LSB_FIRST, SPI_3WIRE,
                                          SPI_LOOP, SPI_NO_CS, SPI_READY, 4, 0x100 };
    for (unsigned i = 0; i < sizeof(bad_modes) / sizeof(bad_modes[0]); i++)
        CHECK_INT(spidev_mode_valid(bad_modes[i]), -EINVAL);

    CHECK_INT(spidev_speed_valid(1000000, MAX_HZ), 0);
    CHECK_INT(spidev_speed_valid(MAX_HZ, MAX_HZ), 0);
    CHECK_INT(spidev_speed_valid(MAX_HZ + 1, MAX_HZ), -EINVAL);
    CHECK_INT(spidev_speed_valid(0, MAX_HZ), -EINVAL);

    CHECK_INT(spidev_bits_valid(0), 0);
    CHECK_INT(spidev_bits_valid(8), 0);
    CHECK_INT(spidev_bits_valid(16), -EINVAL);
    CHECK_INT(spidev_bits_valid(7), -EINVAL);
}

static bool only_low(const void *p, size_t len)
{
    (void)len;
    return (uintptr_t)p < 0x10000;
}

static bool any_ptr(const void *p, size_t len)
{
    (void)p; (void)len;
    return true;
}

static void test_message_total(void)
{
    uint8_t tx[8], rx[8];
    struct spi_ioc_transfer x[3];
    memset(x, 0, sizeof(x));
    x[0].tx_buf = (uintptr_t)tx; x[0].len = 3;
    x[1].rx_buf = (uintptr_t)rx; x[1].len = 5;
    x[2].tx_buf = (uintptr_t)tx; x[2].rx_buf = (uintptr_t)rx; x[2].len = 8;

    uint32_t total = 99;
    CHECK_INT(spidev_message_validate(x, 3, 1000000, any_ptr, any_ptr, &total), 0);
    CHECK_INT(total, 16);

    total = 99;
    CHECK_INT(spidev_message_validate(x, 0, 1000000, any_ptr, any_ptr, &total), 0);
    CHECK_INT(total, 0);
}

static void test_message_limits(void)
{
    struct spi_ioc_transfer x[2];
    uint32_t total = 0;

    memset(x, 0, sizeof(x));
    x[0].len = SPIDEV_MAX_MESSAGE_BYTES;
    CHECK_INT(spidev_message_validate(x, 1, 1000000, NULL, NULL, &total), 0);
    CHECK_INT(total, SPIDEV_MAX_MESSAGE_BYTES);

    x[1].len = 1;
    CHECK_INT(spidev_message_validate(x, 2, 1000000, NULL, NULL, &total), -EMSGSIZE);

    memset(x, 0, sizeof(x));
    x[0].len = 0xffffffffu;
    x[1].len = 0xffffffffu;
    CHECK_INT(spidev_message_validate(x, 2, 1000000, NULL, NULL, &total), -EMSGSIZE);
}

static void test_message_fields(void)
{
    struct spi_ioc_transfer x;
    uint32_t total;

    memset(&x, 0, sizeof(x));
    x.len = 4;
    x.bits_per_word = 8;
    x.tx_nbits = 1;
    x.rx_nbits = 1;
    x.delay_usecs = SPIDEV_MAX_DELAY_US;
    x.speed_hz = 1000000;
    CHECK_INT(spidev_message_validate(&x, 1, 1000000, NULL, NULL, &total), 0);

    x.bits_per_word = 16;
#ifdef CONFIG_DUNEOS_SPI_WORDS
    CHECK_INT(spidev_message_validate(&x, 1, 1000000, NULL, NULL, &total), 0);
    x.len = 3;                                   /* half a word */
    CHECK_INT(spidev_message_validate(&x, 1, 1000000, NULL, NULL, &total), -EINVAL);
    x.len = 4;
    x.rx_buf = 0x1000;                           /* words are only sent */
#endif
    CHECK_INT(spidev_message_validate(&x, 1, 1000000, NULL, NULL, &total), -EINVAL);
    x.rx_buf = 0;
    x.bits_per_word = 0;

    x.tx_nbits = 2;
    CHECK_INT(spidev_message_validate(&x, 1, 1000000, NULL, NULL, &total), -EINVAL);
    x.tx_nbits = 0;
    x.rx_nbits = 4;
    CHECK_INT(spidev_message_validate(&x, 1, 1000000, NULL, NULL, &total), -EINVAL);
    x.rx_nbits = 0;

    x.delay_usecs = SPIDEV_MAX_DELAY_US + 1;
    CHECK_INT(spidev_message_validate(&x, 1, 1000000, NULL, NULL, &total), -EINVAL);
    x.delay_usecs = 0;

    x.speed_hz = 2000000;
    CHECK_INT(spidev_message_validate(&x, 1, 1000000, NULL, NULL, &total), -EINVAL);
    x.speed_hz = 0;
    x.cs_change = 1;
    CHECK_INT(spidev_message_validate(&x, 1, 1000000, NULL, NULL, &total), 0);
}

static void test_message_pointers(void)
{
    struct spi_ioc_transfer x;
    uint32_t total;

    memset(&x, 0, sizeof(x));
    x.len = 4;
    x.rx_buf = 0x20000;
    CHECK_INT(spidev_message_validate(&x, 1, 1000000, NULL, only_low, &total), -EFAULT);
    x.rx_buf = 0x100;
    CHECK_INT(spidev_message_validate(&x, 1, 1000000, NULL, only_low, &total), 0);

    x.tx_buf = 0x20000;
    CHECK_INT(spidev_message_validate(&x, 1, 1000000, only_low, only_low, &total), -EFAULT);

    /* A zero-length transfer touches no buffer, so none is judged. */
    x.len = 0;
    x.rx_buf = 0x20000;
    CHECK_INT(spidev_message_validate(&x, 1, 1000000, only_low, only_low, &total), 0);
}

int main(void)
{
    test_decode_scalars();
    test_decode_message();
    test_decode_rejections();
    test_settings();
    test_message_total();
    test_message_limits();
    test_message_fields();
    test_message_pointers();
    return t_report("test_spidev_msg");
}
