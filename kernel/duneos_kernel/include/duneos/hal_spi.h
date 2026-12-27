#pragma once

/*
 * DuneOS Hardware Interface — SPI
 *
 * Pure-C API: no esp_err_t, no proprietary types.
 * On the ESP32 and the ESP32-S3 it is arch/xtensa_esp32s3/hal/hal_spi.c, on the SPI registers.
 *
 * A bus has one owner at a time. duneos_hal_spi_transfer() alone is a whole transaction: it takes
 * the bus, drives the chip select low, moves the bytes and gives the bus back. A caller that
 * needs several transfers under one chip select takes the bus first (duneos_hal_spi_acquire) and
 * drives the select itself. A device is used by one task at a time; devices of one bus may be used
 * by as many tasks as there are.
 *
 * Every wait is bounded. A transfer that did not end in time resets the controller and fails with
 * ETIMEDOUT; the next one starts from a clean controller.
 *
 * Buffers may be anywhere and of any alignment. Internal, word-aligned ones avoid a copy.
 *
 * Returns: 0 / pointer on success; -1 / NULL on failure (errno set).
 */

#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>

typedef struct duneos_hal_spi      duneos_hal_spi_t;      /* bus handle  */
typedef struct duneos_hal_spi_dev  duneos_hal_spi_dev_t;  /* device handle */

typedef struct {
    int  bus_id;           /* Platform bus ID (integer).
                            * On ESP32: 1 = SPI2_HOST, 2 = SPI3_HOST.       */
    int  mosi_pin;
    int  miso_pin;         /* -1 if MISO is not used                        */
    int  clk_pin;
} duneos_hal_spi_bus_config_t;

typedef struct {
    int      cs_pin;   /* Chip-select GPIO; -1 if CS is managed externally  */
    uint8_t  mode;     /* SPI mode 0–3                                       */
    uint8_t  _pad[3];
    uint32_t freq_hz;  /* Clock frequency                                    */
} duneos_hal_spi_dev_config_t;  /* 12 bytes */

/* Bring a bus up, or join it when it is up on the same pins. NULL on failure. Each success is
 * paired with a duneos_hal_spi_bus_deinit; the last one frees the controller and the pins. */
duneos_hal_spi_t *duneos_hal_spi_bus_init(const duneos_hal_spi_bus_config_t *cfg);
void duneos_hal_spi_bus_deinit(duneos_hal_spi_t *bus);

/* Add a device (CS line + protocol settings) to a bus. Returns NULL on failure (ENOTSUP: the bus
 * cannot read at that rate through these pins). Its chip select is an output from then on and
 * stays one, high, after the device is removed. */
duneos_hal_spi_dev_t *duneos_hal_spi_dev_add   (duneos_hal_spi_t *bus,
                                                 const duneos_hal_spi_dev_config_t *cfg);

/* Change a device's mode and rate (cs_pin is not looked at). Returns 0 on success. */
int  duneos_hal_spi_dev_reconfig(duneos_hal_spi_dev_t *dev,
                                  const duneos_hal_spi_dev_config_t *cfg);

/* The rate the controller really runs the device at. */
uint32_t duneos_hal_spi_dev_hz(const duneos_hal_spi_dev_t *dev);

void duneos_hal_spi_dev_remove(duneos_hal_spi_dev_t *dev);

/* Full-duplex transfer. tx_buf or rx_buf may be NULL, and they may be the same buffer. */
int  duneos_hal_spi_transfer(duneos_hal_spi_dev_t *dev,
                              const void *tx_buf, void *rx_buf, size_t len);

/* The calls below are not on the RP2350 yet, nor is duneos_hal_spi_dev_hz.
 * Take the bus for several transfers: 0, or -1 with ETIMEDOUT after timeout_ms. The chip select
 * is high until duneos_hal_spi_select(dev, true); release drives it high again. */
int  duneos_hal_spi_acquire(duneos_hal_spi_dev_t *dev, uint32_t timeout_ms);
void duneos_hal_spi_select (duneos_hal_spi_dev_t *dev, bool on);
void duneos_hal_spi_release(duneos_hal_spi_dev_t *dev);

/* `count` 16-bit words, most significant bit first: pixels as they are in memory. Only with CONFIG_DUNEOS_SPI_WORDS. */
int  duneos_hal_spi_write_words(duneos_hal_spi_dev_t *dev, const uint16_t *words, size_t count);
