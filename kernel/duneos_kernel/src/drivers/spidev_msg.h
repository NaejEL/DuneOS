#pragma once

/*
 * The pure half of /dev/spidev<B>.<C>: request decoding and message
 * validation. No ESP-IDF, no FreeRTOS, no fd — compiled into the kernel and
 * into tests/host/test_spidev_msg.c alike. Every function returns 0 or a
 * negative errno.
 */

#include "duneos/spidev.h"

#include <stdbool.h>
#include <stdint.h>

typedef enum {
    SPIDEV_REQ_RD_MODE,
    SPIDEV_REQ_WR_MODE,
    SPIDEV_REQ_RD_MODE32,
    SPIDEV_REQ_WR_MODE32,
    SPIDEV_REQ_RD_LSB_FIRST,
    SPIDEV_REQ_WR_LSB_FIRST,
    SPIDEV_REQ_RD_BITS,
    SPIDEV_REQ_WR_BITS,
    SPIDEV_REQ_RD_SPEED,
    SPIDEV_REQ_WR_SPEED,
    SPIDEV_REQ_MESSAGE,
} spidev_req_kind_t;

typedef struct {
    spidev_req_kind_t kind;
    unsigned          count;    /* transfers in the array, SPIDEV_REQ_MESSAGE only */
} spidev_req_t;

/* ENOTTY for a command that is not spidev's, EINVAL for a message whose size
 * field is not a whole number of transfers. `cmd` is the 32-bit pattern the
 * ioctl carries; the _IOR commands have bit 31 set, so it is taken unsigned. */
int spidev_decode_request(int cmd, spidev_req_t *out);

int spidev_mode_valid(uint32_t mode);
int spidev_speed_valid(uint32_t hz, uint32_t max_hz);
int spidev_bits_valid(uint32_t bits);

typedef bool (*spidev_ptr_fn)(const void *ptr, size_t len);

/* Checks every transfer of the message against the device speed. On success
 * *total is the sum of the len fields. EINVAL: bits_per_word, tx_nbits,
 * rx_nbits, delay_usecs or speed_hz. EMSGSIZE: the lengths add up to more than
 * SPIDEV_MAX_MESSAGE_BYTES. EFAULT: an tx_buf `readable` or an rx_buf `writable` refuses.
 * Either may be NULL, which accepts every pointer. */
int spidev_message_validate(const struct spi_ioc_transfer *x, unsigned n,
                            uint32_t device_speed_hz,
                            spidev_ptr_fn readable, spidev_ptr_fn writable,
                            uint32_t *total);
