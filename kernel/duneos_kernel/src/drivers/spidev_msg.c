#include "spidev_msg.h"

#include <errno.h>

int spidev_decode_request(int cmd, spidev_req_t *out)
{
    uint32_t c    = (uint32_t)cmd;
    uint32_t type = (c >> DUNEOS_IOC_TYPESHIFT) & DUNEOS_IOC_TYPEMASK;
    uint32_t nr   = (c >> DUNEOS_IOC_NRSHIFT) & DUNEOS_IOC_NRMASK;
    uint32_t size = (c >> DUNEOS_IOC_SIZESHIFT) & DUNEOS_IOC_SIZEMASK;
    uint32_t dir  = c >> DUNEOS_IOC_DIRSHIFT;

    if (type != (uint32_t)SPI_IOC_MAGIC) return -ENOTTY;

    if (nr == 0) {
        if (dir != DUNEOS_IOC_WRITE) return -ENOTTY;
        if (size % sizeof(struct spi_ioc_transfer) != 0) return -EINVAL;
        out->kind  = SPIDEV_REQ_MESSAGE;
        out->count = size / (uint32_t)sizeof(struct spi_ioc_transfer);
        return 0;
    }

    static const struct {
        uint32_t          nr, size;
        spidev_req_kind_t rd, wr;
    } k_scalar[] = {
        { 1, 1, SPIDEV_REQ_RD_MODE,      SPIDEV_REQ_WR_MODE      },
        { 2, 1, SPIDEV_REQ_RD_LSB_FIRST, SPIDEV_REQ_WR_LSB_FIRST },
        { 3, 1, SPIDEV_REQ_RD_BITS,      SPIDEV_REQ_WR_BITS      },
        { 4, 4, SPIDEV_REQ_RD_SPEED,     SPIDEV_REQ_WR_SPEED     },
        { 5, 4, SPIDEV_REQ_RD_MODE32,    SPIDEV_REQ_WR_MODE32    },
    };
    for (size_t i = 0; i < sizeof(k_scalar) / sizeof(k_scalar[0]); i++) {
        if (k_scalar[i].nr != nr || k_scalar[i].size != size) continue;
        if (dir == DUNEOS_IOC_READ)  { out->kind = k_scalar[i].rd; out->count = 0; return 0; }
        if (dir == DUNEOS_IOC_WRITE) { out->kind = k_scalar[i].wr; out->count = 0; return 0; }
    }
    return -ENOTTY;
}

int spidev_mode_valid(uint32_t mode)
{
    return mode <= SPI_MODE_3 ? 0 : -EINVAL;
}

int spidev_speed_valid(uint32_t hz, uint32_t max_hz)
{
    return (hz != 0 && hz <= max_hz) ? 0 : -EINVAL;
}

int spidev_bits_valid(uint32_t bits)
{
    return (bits == 0 || bits == SPIDEV_DEFAULT_BITS) ? 0 : -EINVAL;
}

int spidev_message_validate(const struct spi_ioc_transfer *x, unsigned n,
                            uint32_t device_speed_hz,
                            spidev_ptr_fn readable, spidev_ptr_fn writable,
                            uint32_t *total)
{
    uint64_t sum = 0;

    for (unsigned i = 0; i < n; i++) {
        const struct spi_ioc_transfer *t = &x[i];

#ifdef CONFIG_DUNEOS_SPI_WORDS
        bool words = t->bits_per_word == 16 && t->len % 2 == 0 && !t->rx_buf;
#else
        const bool words = false;
#endif
        if (!words && spidev_bits_valid(t->bits_per_word) != 0) return -EINVAL;
        if (t->tx_nbits > 1 || t->rx_nbits > 1)       return -EINVAL;
        if (t->delay_usecs > SPIDEV_MAX_DELAY_US)     return -EINVAL;
        if (t->speed_hz != 0 && t->speed_hz != device_speed_hz) return -EINVAL;

        sum += t->len;
        if (sum > SPIDEV_MAX_MESSAGE_BYTES) return -EMSGSIZE;

        if (t->len == 0) continue;
        const void *tx = (const void *)(uintptr_t)t->tx_buf;
        const void *rx = (const void *)(uintptr_t)t->rx_buf;
        if ((uint64_t)(uintptr_t)tx != t->tx_buf ||
            (uint64_t)(uintptr_t)rx != t->rx_buf) return -EFAULT;
        if (tx && readable && !readable(tx, t->len)) return -EFAULT;
        if (rx && writable && !writable(rx, t->len)) return -EFAULT;
    }
    *total = (uint32_t)sum;
    return 0;
}
