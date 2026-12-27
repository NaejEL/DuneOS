/*
 * SPI HAL backend on ESP-IDF's spi_master, for the RISC-V Espressif chips (the ESP32-C3 and the
 * ESP32-P4), whose DMA and cache hal_spi.c does not drive yet. No board on the bench uses it.
 *
 * Two promises of hal_spi.h are weaker here: ESP-IDF takes its bus lock without a bound, and it
 * allocates the buffer it copies through.
 */
#include "duneos/hal_spi.h"
#include "duneos/hal_gpio.h"
#include "duneos/klog.h"
#include "duneos/osal.h"

#include "driver/spi_master.h"
#include "esp_err.h"

#include <errno.h>
#include <stdlib.h>

static const char *TAG = "duneos/hal_spi";

#define MAX_TRANSFER 4096

struct duneos_hal_spi {
    spi_host_device_t host;
    unsigned          users;
};

struct duneos_hal_spi_dev {
    duneos_hal_spi_t    *bus;
    spi_device_handle_t  handle;
    int                  cs;
    bool                 held;
};

static duneos_hal_spi_t *s_bus[SPI_HOST_MAX];

duneos_hal_spi_t *duneos_hal_spi_bus_init(const duneos_hal_spi_bus_config_t *cfg)
{
    if (cfg->bus_id < 0 || cfg->bus_id >= SPI_HOST_MAX) { errno = EINVAL; return NULL; }
    duneos_hal_spi_t *h = s_bus[cfg->bus_id];
    if (h) { h->users++; return h; }
    h = calloc(1, sizeof(*h));
    if (!h) { errno = ENOMEM; return NULL; }

    const spi_bus_config_t bus_cfg = {
        .mosi_io_num     = cfg->mosi_pin,
        .miso_io_num     = cfg->miso_pin,
        .sclk_io_num     = cfg->clk_pin,
        .quadwp_io_num   = -1,
        .quadhd_io_num   = -1,
        .max_transfer_sz = MAX_TRANSFER,
    };
    h->host  = (spi_host_device_t)cfg->bus_id;
    h->users = 1;
    esp_err_t err = spi_bus_initialize(h->host, &bus_cfg, SPI_DMA_CH_AUTO);
    if (err != ESP_OK) {
        klog_e(TAG, "spi_bus_initialize bus_id=%d: %s", cfg->bus_id, esp_err_to_name(err));
        free(h);
        errno = EIO;
        return NULL;
    }
    s_bus[cfg->bus_id] = h;
    return h;
}

void duneos_hal_spi_bus_deinit(duneos_hal_spi_t *h)
{
    if (!h || --h->users != 0) return;
    s_bus[h->host] = NULL;
    spi_bus_free(h->host);
    free(h);
}

static int attach(duneos_hal_spi_dev_t *dev, const duneos_hal_spi_dev_config_t *cfg)
{
    const spi_device_interface_config_t if_cfg = {
        .mode           = cfg->mode,
        .clock_speed_hz = (int)cfg->freq_hz,
        .spics_io_num   = -1,
        .queue_size     = 1,
    };
    esp_err_t err = spi_bus_add_device(dev->bus->host, &if_cfg, &dev->handle);
    if (err == ESP_OK) return 0;
    klog_e(TAG, "spi_bus_add_device: %s", esp_err_to_name(err));
    dev->handle = NULL;
    errno = err == ESP_ERR_NOT_SUPPORTED ? ENOTSUP : EIO;
    return -1;
}

static void cs_level(const duneos_hal_spi_dev_t *dev, int level)
{
    if (dev->cs >= 0) duneos_hal_gpio_set_level(dev->cs, level);
}

duneos_hal_spi_dev_t *duneos_hal_spi_dev_add(duneos_hal_spi_t *bus,
                                              const duneos_hal_spi_dev_config_t *cfg)
{
    duneos_hal_spi_dev_t *dev = calloc(1, sizeof(*dev));
    if (!dev) { errno = ENOMEM; return NULL; }
    dev->bus = bus;
    dev->cs  = cfg->cs_pin;
    if (attach(dev, cfg) != 0) { free(dev); return NULL; }
    if (dev->cs >= 0) {
        cs_level(dev, 1);
        duneos_hal_gpio_set_dir(dev->cs, DUNEOS_GPIO_DIR_OUTPUT);
        duneos_hal_gpio_revoke(dev->cs);
    }
    return dev;
}

int duneos_hal_spi_dev_reconfig(duneos_hal_spi_dev_t *dev, const duneos_hal_spi_dev_config_t *cfg)
{
    bool held = dev->held;
    if (held) spi_device_release_bus(dev->handle);
    if (dev->handle) spi_bus_remove_device(dev->handle);
    if (attach(dev, cfg) != 0) { dev->held = false; return -1; }
    if (held) spi_device_acquire_bus(dev->handle, OSAL_WAIT_FOREVER);
    return 0;
}

uint32_t duneos_hal_spi_dev_hz(const duneos_hal_spi_dev_t *dev)
{
    int khz = 0;
    return spi_device_get_actual_freq(dev->handle, &khz) == ESP_OK ? (uint32_t)khz * 1000u : 0;
}

void duneos_hal_spi_dev_remove(duneos_hal_spi_dev_t *dev)
{
    if (!dev) return;
    if (dev->handle) spi_bus_remove_device(dev->handle);
    free(dev);
}

int duneos_hal_spi_acquire(duneos_hal_spi_dev_t *dev, uint32_t timeout_ms)
{
    (void)timeout_ms;
    if (!dev->handle || spi_device_acquire_bus(dev->handle, OSAL_WAIT_FOREVER) != ESP_OK) {
        errno = EIO;
        return -1;
    }
    dev->held = true;
    return 0;
}

void duneos_hal_spi_select(duneos_hal_spi_dev_t *dev, bool on)
{
    cs_level(dev, on ? 0 : 1);
}

void duneos_hal_spi_release(duneos_hal_spi_dev_t *dev)
{
    cs_level(dev, 1);
    if (dev->held) spi_device_release_bus(dev->handle);
    dev->held = false;
}

/* Polling: an interrupt-driven transaction mixed with a held bus once lost its wake-up. */
int duneos_hal_spi_transfer(duneos_hal_spi_dev_t *dev, const void *tx_buf, void *rx_buf, size_t len)
{
    bool held = dev->held;
    if (!held && duneos_hal_spi_acquire(dev, 0) != 0) return -1;
    if (!held) cs_level(dev, 0);
    const uint8_t *tx = tx_buf;
    uint8_t *rx = rx_buf;
    esp_err_t err = ESP_OK;
    while (len && err == ESP_OK) {
        size_t n = len < MAX_TRANSFER ? len : MAX_TRANSFER;
        spi_transaction_t t = { .length = n * 8, .tx_buffer = tx, .rx_buffer = rx };
        err = spi_device_polling_transmit(dev->handle, &t);
        if (tx) tx += n;
        if (rx) rx += n;
        len -= n;
    }
    if (!held) duneos_hal_spi_release(dev);
    if (err != ESP_OK) { errno = EIO; return -1; }
    return 0;
}
