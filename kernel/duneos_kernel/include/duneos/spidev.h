#pragma once

/*
 * DuneOS SPI device interface — /dev/spidev<B>.<C>, copied from Linux's
 * <linux/spi/spidev.h> (ADR 019).
 *
 *   B  the raw bus, counted from 1 in the order board.yaml declares them
 *   C  the device's rank on that bus, by ascending chip-select GPIO from 0
 *
 * The chip-select is fixed by the board, so no ioctl names a GPIO. Mode and
 * speed belong to the device, not to the file descriptor: every open of one
 * node shares them, and they return to the defaults below when the last
 * descriptor closes.
 *
 *   int fd = open(DUNEOS_RADIO_SPI_DEV, O_RDWR);
 *   uint8_t mode = SPI_MODE_0;
 *   uint32_t hz = 5000000;
 *   ioctl(fd, SPI_IOC_WR_MODE, &mode);
 *   ioctl(fd, SPI_IOC_WR_MAX_SPEED_HZ, &hz);
 *   struct spi_ioc_transfer x = { .tx_buf = (uintptr_t)tx,
 *                                 .rx_buf = (uintptr_t)rx, .len = n };
 *   ioctl(fd, SPI_IOC_MESSAGE(1), &x);     // full duplex, returns n
 *   write(fd, tx, n);                       // transmit only
 *   read(fd, rx, n);                        // receive only
 *
 * Deviations from Linux, all deliberate:
 *   - cs_change is ignored. Each transfer of a message is its own chip-select
 *     cycle and the message is atomic under the node's lock. Holding CS across
 *     transfers needs the bus held with no bound on the wait, which the
 *     T-Embed's shared bus cannot afford.
 *   - A per-transfer speed_hz that is neither 0 nor the device speed is EINVAL.
 *   - bits_per_word is 0 or 8, and 16 in a message that only sends, on a chip whose SPI has 16-bit words (RP2350): the
 *     words go out most significant bit first, so RGB565 pixels need no byte swap. tx_nbits and rx_nbits are 0 or 1 (no dual or
 *     quad I/O). delay_usecs is honoured up to SPIDEV_MAX_DELAY_US.
 *   - Only SPI_MODE_0..3 are accepted. SPI_CS_HIGH, SPI_LSB_FIRST, SPI_3WIRE,
 *     SPI_LOOP, SPI_NO_CS and SPI_READY are EINVAL. SPI_IOC_RD_LSB_FIRST reads 0.
 *   - A message's lengths add up to at most SPIDEV_MAX_MESSAGE_BYTES
 *     (EMSGSIZE).
 *   - rx_buf must lie in the caller's own writable memory (EFAULT). Linux's
 *     spidev has no such rule; DuneOS has no MMU to enforce it.
 *   - SPI_IOC_WR_MAX_SPEED_HZ above the bus's board.yaml max_freq_hz is EINVAL.
 */

#include <stddef.h>
#include <stdint.h>

/* ioctl() is exported by the kernel ABI; declare it here for -nostdlib apps. */
extern int ioctl(int fd, unsigned long request, ...);

/* The generic Linux _IOC layout: nr 8 bits, type 8, size 14, direction 2. */
#define DUNEOS_IOC_NRSHIFT    0u
#define DUNEOS_IOC_TYPESHIFT  8u
#define DUNEOS_IOC_SIZESHIFT  16u
#define DUNEOS_IOC_DIRSHIFT   30u
#define DUNEOS_IOC_SIZEBITS   14u
#define DUNEOS_IOC_NRMASK     0xffu
#define DUNEOS_IOC_TYPEMASK   0xffu
#define DUNEOS_IOC_SIZEMASK   ((1u << DUNEOS_IOC_SIZEBITS) - 1u)
#define DUNEOS_IOC_WRITE      1u
#define DUNEOS_IOC_READ       2u

#define DUNEOS_IOC(dir, type, nr, size)                                   \
    (((uint32_t)(dir) << DUNEOS_IOC_DIRSHIFT) |                           \
     ((uint32_t)(type) << DUNEOS_IOC_TYPESHIFT) |                         \
     ((uint32_t)(nr) << DUNEOS_IOC_NRSHIFT) |                             \
     ((uint32_t)(size) << DUNEOS_IOC_SIZESHIFT))

#define SPI_IOC_MAGIC  'k'

#define SPI_CPHA       0x01u
#define SPI_CPOL       0x02u
#define SPI_MODE_0     0u
#define SPI_MODE_1     SPI_CPHA
#define SPI_MODE_2     SPI_CPOL
#define SPI_MODE_3     (SPI_CPOL | SPI_CPHA)
#define SPI_CS_HIGH    0x04u
#define SPI_LSB_FIRST  0x08u
#define SPI_3WIRE      0x10u
#define SPI_LOOP       0x20u
#define SPI_NO_CS      0x40u
#define SPI_READY      0x80u

struct spi_ioc_transfer {
    uint64_t tx_buf;
    uint64_t rx_buf;
    uint32_t len;
    uint32_t speed_hz;
    uint16_t delay_usecs;
    uint8_t  bits_per_word;
    uint8_t  cs_change;
    uint8_t  tx_nbits;
    uint8_t  rx_nbits;
    uint8_t  word_delay_usecs;
    uint8_t  pad;
};

_Static_assert(sizeof(struct spi_ioc_transfer) == 32,
               "struct spi_ioc_transfer must keep Linux's 32-byte layout");
_Static_assert(offsetof(struct spi_ioc_transfer, speed_hz) == 20 &&
               offsetof(struct spi_ioc_transfer, bits_per_word) == 26 &&
               offsetof(struct spi_ioc_transfer, word_delay_usecs) == 30,
               "struct spi_ioc_transfer field offsets must match Linux");

#define SPI_MSGSIZE(n) \
    (((size_t)(n) * sizeof(struct spi_ioc_transfer)) < (1u << DUNEOS_IOC_SIZEBITS) \
         ? ((size_t)(n) * sizeof(struct spi_ioc_transfer)) : 0u)
#define SPI_IOC_MESSAGE(n) \
    DUNEOS_IOC(DUNEOS_IOC_WRITE, SPI_IOC_MAGIC, 0, SPI_MSGSIZE(n))

#define SPI_IOC_RD_MODE          DUNEOS_IOC(DUNEOS_IOC_READ,  SPI_IOC_MAGIC, 1, 1)
#define SPI_IOC_WR_MODE          DUNEOS_IOC(DUNEOS_IOC_WRITE, SPI_IOC_MAGIC, 1, 1)
#define SPI_IOC_RD_LSB_FIRST     DUNEOS_IOC(DUNEOS_IOC_READ,  SPI_IOC_MAGIC, 2, 1)
#define SPI_IOC_WR_LSB_FIRST     DUNEOS_IOC(DUNEOS_IOC_WRITE, SPI_IOC_MAGIC, 2, 1)
#define SPI_IOC_RD_BITS_PER_WORD DUNEOS_IOC(DUNEOS_IOC_READ,  SPI_IOC_MAGIC, 3, 1)
#define SPI_IOC_WR_BITS_PER_WORD DUNEOS_IOC(DUNEOS_IOC_WRITE, SPI_IOC_MAGIC, 3, 1)
#define SPI_IOC_RD_MAX_SPEED_HZ  DUNEOS_IOC(DUNEOS_IOC_READ,  SPI_IOC_MAGIC, 4, 4)
#define SPI_IOC_WR_MAX_SPEED_HZ  DUNEOS_IOC(DUNEOS_IOC_WRITE, SPI_IOC_MAGIC, 4, 4)
#define SPI_IOC_RD_MODE32        DUNEOS_IOC(DUNEOS_IOC_READ,  SPI_IOC_MAGIC, 5, 4)
#define SPI_IOC_WR_MODE32        DUNEOS_IOC(DUNEOS_IOC_WRITE, SPI_IOC_MAGIC, 5, 4)

/* Limits the driver enforces (see the deviations above). */
#define SPIDEV_MAX_MESSAGE_BYTES 4096u
#define SPIDEV_MAX_DELAY_US      1000u
#define SPIDEV_DEFAULT_MODE      SPI_MODE_0
#define SPIDEV_DEFAULT_BITS      8u
#define SPIDEV_DEFAULT_SPEED_HZ  1000000u
