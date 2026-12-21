/*
 * I2C HAL backend — ESP-IDF implementation.
 * Bridges duneos/hal_i2c.h to driver/i2c_master.h.
 * ESP-IDF types and FreeRTOS mutex stay completely inside this translation unit.
 */
#include "duneos/hal_i2c.h"
#include "duneos/hal_time.h"
#include "duneos/klog.h"
#include "i2c_recover.h"

#include "driver/gpio.h"
#include "driver/i2c_master.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "esp_err.h"

#include <stdlib.h>
#include <errno.h>

static const char *TAG = "duneos/hal_i2c";

#define HAL_I2C_MAX_DEVICES 16

/* With -1 a transfer on a bus a slave holds low never returns: the task is blocked in a
 * driver wait that is no safe point, so a stop of the app is forced and nothing reports it.
 * The bound is twice the wire time of the frame (nine clocks a byte, address and stops
 * counted as four bytes) plus 50 ms for a stretching slave. */
#define HAL_I2C_SLACK_MS 50u

static int xfer_timeout_ms(uint32_t freq_hz, size_t bytes)
{
    uint64_t wire_ms = ((uint64_t)(bytes + 4u) * 9u * 1000u) / (freq_hz ? freq_hz : 100000u);
    return (int)(2u * wire_ms + HAL_I2C_SLACK_MS);
}

typedef struct {
    uint16_t                addr;
    i2c_master_dev_handle_t dev;
} i2c_dev_entry_t;

struct duneos_hal_i2c {
    int                     port, sda_pin, scl_pin;
    i2c_master_bus_handle_t bus;
    SemaphoreHandle_t       lock;
    uint32_t                freq_hz;
    i2c_dev_entry_t         devs[HAL_I2C_MAX_DEVICES];
    int                     dev_count;
};

static esp_err_t bus_open(int port, int sda_pin, int scl_pin, i2c_master_bus_handle_t *bus)
{
    i2c_master_bus_config_t bus_cfg = {
        .i2c_port            = (i2c_port_num_t)port,
        .sda_io_num          = (gpio_num_t)sda_pin,
        .scl_io_num          = (gpio_num_t)scl_pin,
        .clk_source          = I2C_CLK_SRC_DEFAULT,
        .glitch_ignore_cnt   = 7,
        .flags.enable_internal_pullup = true,
    };
    return i2c_new_master_bus(&bus_cfg, bus);
}

typedef struct { int sda, scl; } rec_pins_t;

static void rec_scl(void *c, int level) { gpio_set_level((gpio_num_t)((rec_pins_t *)c)->scl, (uint32_t)level); }
static void rec_sda(void *c, int level) { gpio_set_level((gpio_num_t)((rec_pins_t *)c)->sda, (uint32_t)level); }
static int  rec_read(void *c) { return gpio_get_level((gpio_num_t)((rec_pins_t *)c)->sda); }
static void rec_delay(void *c, unsigned us) { (void)c; duneos_hal_delay_us(us); }

int duneos_hal_i2c_recover(int sda_pin, int scl_pin)
{
    rec_pins_t pins = { sda_pin, scl_pin };
    gpio_config_t io = {
        .pin_bit_mask = (1ULL << sda_pin) | (1ULL << scl_pin),
        .mode         = GPIO_MODE_INPUT_OUTPUT_OD,
        .pull_up_en   = GPIO_PULLUP_ENABLE,
    };
    if (gpio_config(&io) != ESP_OK) return -EIO;
    i2c_recover_ops_t ops = { &pins, rec_scl, rec_sda, rec_read, rec_delay };
    int rc = i2c_recover(&ops);
    gpio_reset_pin((gpio_num_t)sda_pin);
    gpio_reset_pin((gpio_num_t)scl_pin);
    return rc;
}

/* The transfer timed out and the controller was reset; when SDA is still held low the slave is
 * mid-byte: the bus is closed, clocked free and opened again, once per failed transfer. The device
 * handles went with the bus and are added again on their next use. */
static void bus_recover(duneos_hal_i2c_t *h)
{
    if (gpio_get_level((gpio_num_t)h->sda_pin)) return;
    for (int i = 0; i < h->dev_count; i++) i2c_master_bus_rm_device(h->devs[i].dev);
    h->dev_count = 0;
    i2c_del_master_bus(h->bus);
    h->bus = NULL;
    int rc = duneos_hal_i2c_recover(h->sda_pin, h->scl_pin);
    klog_w(TAG, "SDA held low after a timeout: bus recovery %s", rc == 0 ? "freed it" : "failed");
    if (bus_open(h->port, h->sda_pin, h->scl_pin, &h->bus) != ESP_OK) h->bus = NULL;
}

duneos_hal_i2c_t *duneos_hal_i2c_init(const duneos_hal_i2c_config_t *cfg)
{
    i2c_master_bus_handle_t bus = NULL;
    esp_err_t err = bus_open(cfg->port, cfg->sda_pin, cfg->scl_pin, &bus);
    if (err != ESP_OK) {
        klog_e(TAG, "i2c_new_master_bus port=%d: %s",
               cfg->port, esp_err_to_name(err));
        return NULL;
    }

    SemaphoreHandle_t lock = xSemaphoreCreateMutex();
    if (!lock) {
        i2c_del_master_bus(bus);
        return NULL;
    }

    duneos_hal_i2c_t *h = malloc(sizeof(*h));
    if (!h) {
        vSemaphoreDelete(lock);
        i2c_del_master_bus(bus);
        return NULL;
    }
    h->port      = cfg->port;
    h->sda_pin   = cfg->sda_pin;
    h->scl_pin   = cfg->scl_pin;
    h->bus       = bus;
    h->lock      = lock;
    h->freq_hz   = cfg->freq_hz;
    h->dev_count = 0;

    klog_i(TAG, "I2C%d ready SDA=%d SCL=%d freq=%luHz",
           cfg->port, cfg->sda_pin, cfg->scl_pin, (unsigned long)cfg->freq_hz);
    return h;
}

void duneos_hal_i2c_deinit(duneos_hal_i2c_t *h)
{
    if (!h) return;
    for (int i = 0; i < h->dev_count; i++)
        i2c_master_bus_rm_device(h->devs[i].dev);
    if (h->bus) i2c_del_master_bus(h->bus);
    vSemaphoreDelete(h->lock);
    free(h);
}

int duneos_hal_i2c_write_read(duneos_hal_i2c_t *h,
                               uint16_t        addr,
                               const uint8_t  *tx_buf, uint16_t tx_len,
                                     uint8_t  *rx_buf, uint16_t rx_len)
{
    if (!h) { errno = EINVAL; return -1; }

    xSemaphoreTake(h->lock, portMAX_DELAY);
    if (!h->bus && bus_open(h->port, h->sda_pin, h->scl_pin, &h->bus) != ESP_OK) {
        h->bus = NULL;
        xSemaphoreGive(h->lock);
        errno = EIO;
        return -1;
    }

    /* Find or create a persistent device handle for this address.
     * add_device/rm_device per-transaction causes heap churn and races. */
    i2c_master_dev_handle_t dev = NULL;
    for (int i = 0; i < h->dev_count; i++) {
        if (h->devs[i].addr == addr) {
            dev = h->devs[i].dev;
            break;
        }
    }
    if (!dev) {
        if (h->dev_count >= HAL_I2C_MAX_DEVICES) {
            xSemaphoreGive(h->lock);
            errno = ENOMEM;
            return -1;
        }
        i2c_device_config_t dev_cfg = {
            .dev_addr_length = I2C_ADDR_BIT_LEN_7,
            .device_address  = addr,
            .scl_speed_hz    = h->freq_hz,
        };
        esp_err_t cerr = i2c_master_bus_add_device(h->bus, &dev_cfg, &dev);
        if (cerr != ESP_OK) {
            xSemaphoreGive(h->lock);
            klog_e(TAG, "add_device addr=0x%02x: %s", addr, esp_err_to_name(cerr));
            errno = EIO;
            return -1;
        }
        h->devs[h->dev_count].addr = (uint16_t)addr;
        h->devs[h->dev_count].dev  = dev;
        h->dev_count++;
    }

    esp_err_t err = ESP_OK;
    int to_ms = xfer_timeout_ms(h->freq_hz, (size_t)tx_len + rx_len);
    if (tx_len > 0 && rx_len > 0) {
        err = i2c_master_transmit_receive(dev, tx_buf, tx_len,
                                          rx_buf, rx_len, to_ms);
    } else if (tx_len > 0) {
        err = i2c_master_transmit(dev, tx_buf, tx_len, to_ms);
    } else if (rx_len > 0) {
        err = i2c_master_receive(dev, rx_buf, rx_len, to_ms);
    }
    if (err == ESP_ERR_TIMEOUT) {
        (void)i2c_master_bus_reset(h->bus);
        bus_recover(h);
    }

    xSemaphoreGive(h->lock);

    if (err == ESP_ERR_TIMEOUT) { errno = ETIMEDOUT; return -1; }
    if (err != ESP_OK) { errno = EIO; return -1; }
    return 0;
}

int duneos_hal_i2c_probe(duneos_hal_i2c_t *h, uint16_t addr)
{
    if (!h) { errno = EINVAL; return -1; }
    xSemaphoreTake(h->lock, portMAX_DELAY);
    esp_err_t err = h->bus ? i2c_master_probe(h->bus, addr, 50 /* ms */) : ESP_ERR_INVALID_STATE;
    xSemaphoreGive(h->lock);
    if (err != ESP_OK) { errno = ENXIO; return -1; }
    return 0;
}
