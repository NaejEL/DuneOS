/*
 * 24.12 — /dev/spidev's Linux layout, from the SHIPPED duneos/spidev.h.
 * The numbers are the ones <linux/spi/spidev.h> yields on a generic-_IOC
 * architecture; an app built against Linux's header must see the same bytes.
 */

#include "duneos/spidev.h"
#include "tassert.h"

#include <assert.h>
#include <stddef.h>

static_assert(sizeof(struct spi_ioc_transfer) == 32, "Linux struct size");
static_assert(offsetof(struct spi_ioc_transfer, tx_buf) == 0, "tx_buf");
static_assert(offsetof(struct spi_ioc_transfer, rx_buf) == 8, "rx_buf");
static_assert(offsetof(struct spi_ioc_transfer, len) == 16, "len");
static_assert(offsetof(struct spi_ioc_transfer, speed_hz) == 20, "speed_hz");
static_assert(offsetof(struct spi_ioc_transfer, delay_usecs) == 24, "delay_usecs");
static_assert(offsetof(struct spi_ioc_transfer, bits_per_word) == 26, "bits_per_word");
static_assert(offsetof(struct spi_ioc_transfer, cs_change) == 27, "cs_change");
static_assert(offsetof(struct spi_ioc_transfer, tx_nbits) == 28, "tx_nbits");
static_assert(offsetof(struct spi_ioc_transfer, rx_nbits) == 29, "rx_nbits");
static_assert(offsetof(struct spi_ioc_transfer, word_delay_usecs) == 30, "word_delay_usecs");

static void test_ioctl_numbers(void)
{
    CHECK_INT(SPI_IOC_MESSAGE(1), 0x40206b00);
    CHECK_INT(SPI_IOC_WR_MODE, 0x40016b01);
    CHECK((uint32_t)SPI_IOC_RD_MODE == 0x80016b01u);
    CHECK_INT(SPI_IOC_WR_LSB_FIRST, 0x40016b02);
    CHECK((uint32_t)SPI_IOC_RD_LSB_FIRST == 0x80016b02u);
    CHECK_INT(SPI_IOC_WR_BITS_PER_WORD, 0x40016b03);
    CHECK((uint32_t)SPI_IOC_RD_BITS_PER_WORD == 0x80016b03u);
    CHECK_INT(SPI_IOC_WR_MAX_SPEED_HZ, 0x40046b04);
    CHECK((uint32_t)SPI_IOC_RD_MAX_SPEED_HZ == 0x80046b04u);
    CHECK_INT(SPI_IOC_WR_MODE32, 0x40046b05);
    CHECK((uint32_t)SPI_IOC_RD_MODE32 == 0x80046b05u);
}

static void test_message_size_field(void)
{
    CHECK_INT(SPI_IOC_MESSAGE(2), 0x40406b00);
    CHECK_INT(SPI_IOC_MESSAGE(16), 0x42006b00);
    CHECK_INT(SPI_MSGSIZE(16), 512);
    CHECK_INT(SPI_MSGSIZE(512), 0);
}

static void test_mode_bits(void)
{
    CHECK_INT(SPI_CPHA, 0x01);
    CHECK_INT(SPI_CPOL, 0x02);
    CHECK_INT(SPI_MODE_0, 0);
    CHECK_INT(SPI_MODE_1, 1);
    CHECK_INT(SPI_MODE_2, 2);
    CHECK_INT(SPI_MODE_3, 3);
}

int main(void)
{
    test_ioctl_numbers();
    test_message_size_field();
    test_mode_bits();
    return t_report("test_spidev_abi");
}
