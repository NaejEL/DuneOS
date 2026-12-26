// First: a board with GPIO expanders defines DUNEOS_GPIO_DIR_INPUT as a macro, which breaks the enum.
#include "duneos/hal_gpio.h"
#include "st7789_hw.h"
#include "duneos/klog.h"
#include "duneos/hal_usb.h"
#include "board_config.h"
#include "duneos/st7789_seq.h"
#include "../backlight/backlight.h"

#include "driver/spi_master.h"
#include "duneos/osal.h"

#include <string.h>
#include <stdbool.h>

static const char *TAG = "duneos/st7789_hw";

static spi_device_handle_t s_spi       = NULL;
static bool                s_init_done = false;

/* DMA-safe line buffer for clear operations (static = internal DRAM) */
static uint16_t s_clear_line[320];

static int io_cmd(void *ctx, uint8_t c)
{
    (void)ctx;
    st7789_hw_cmd(c);
    return 0;
}

static int io_data(void *ctx, const void *buf, size_t len)
{
    (void)ctx;
    st7789_hw_data(buf, len);
    return 0;
}

static int io_delay_ms(void *ctx, unsigned ms)
{
    (void)ctx;
    osal_delay_ms(ms);
    return 0;
}

static const st7789_io_t s_io = { io_cmd, io_data, io_delay_ms };

static const st7789_geom_t s_geom = {
    .swap_xy    = DUNEOS_DISPLAY_SWAP_XY,
    .col_offset = DUNEOS_DISPLAY_COL_OFFSET,
    .row_offset = DUNEOS_DISPLAY_ROW_OFFSET,
};

esp_err_t st7789_hw_configure(void)
{
    if (st7789_seq_init(&s_io, NULL, DUNEOS_DISPLAY_MADCTL) != 0) {
        klog_e(TAG, "ST7789 init sequence failed");
        return ESP_FAIL;
    }
#if defined(DUNEOS_DISPLAY_INVERT) && !DUNEOS_DISPLAY_INVERT
    if (st7789_seq_invert(&s_io, NULL, 0) != 0) {
        klog_e(TAG, "ST7789 INVOFF failed");
        return ESP_FAIL;
    }
#endif
    return ESP_OK;
}

esp_err_t st7789_hw_init(void)
{
    if (s_init_done) return ESP_OK;

    /* ESP-IDF's gpio_config() would switch off a USB pad (usb_boot_mode.h, capability 5). */
    if (duneos_hal_usb_pin_shared(DUNEOS_DISPLAY_DC_PIN) ||
        (DUNEOS_DISPLAY_RST_PIN >= 0 && duneos_hal_usb_pin_shared(DUNEOS_DISPLAY_RST_PIN)))
        return ESP_ERR_NOT_SUPPORTED;

    /* Configure output GPIOs: DC (mandatory), RST (optional). The backlight
     * line belongs to the backlight driver (ADR 056). */
    duneos_hal_gpio_set_dir(DUNEOS_DISPLAY_DC_PIN, DUNEOS_GPIO_DIR_OUTPUT);
#if DUNEOS_DISPLAY_RST_PIN >= 0
    duneos_hal_gpio_set_dir(DUNEOS_DISPLAY_RST_PIN, DUNEOS_GPIO_DIR_OUTPUT);
#endif

#if !DUNEOS_DISPLAY_BUS_SHARED
    spi_bus_config_t bus = {
        .mosi_io_num     = DUNEOS_DISPLAY_MOSI_PIN,
        .miso_io_num     = -1,
        .sclk_io_num     = DUNEOS_DISPLAY_CLK_PIN,
        .quadwp_io_num   = -1,
        .quadhd_io_num   = -1,
        .max_transfer_sz = 4096,
    };
    esp_err_t berr = spi_bus_initialize(DUNEOS_DISPLAY_SPI_HOST, &bus, SPI_DMA_CH_AUTO);
    if (berr != ESP_OK && berr != ESP_ERR_INVALID_STATE) {
        klog_e(TAG, "spi_bus_initialize: %s", esp_err_to_name(berr));
        return berr;
    }
#endif

    spi_device_interface_config_t dev = {
        .mode           = 0,
        .clock_speed_hz = DUNEOS_DISPLAY_FREQ_HZ,
        .spics_io_num   = DUNEOS_DISPLAY_CS_PIN,
        .queue_size     = 1,
#ifdef DUNEOS_CPU_ESP32
        /* Off the IOMUX pins the ESP32 cannot read above 26 MHz and refuses the device; the panel is never read. */
        .flags          = SPI_DEVICE_NO_DUMMY,
#endif
    };
    esp_err_t err = spi_bus_add_device(DUNEOS_DISPLAY_SPI_HOST, &dev, &s_spi);
    if (err != ESP_OK) {
        klog_e(TAG, "spi_bus_add_device: %s", esp_err_to_name(err));
        return err;
    }

#if DUNEOS_DISPLAY_RST_PIN >= 0
    duneos_hal_gpio_set_level(DUNEOS_DISPLAY_RST_PIN, 0);
    osal_delay_ms(10);
    duneos_hal_gpio_set_level(DUNEOS_DISPLAY_RST_PIN, 1);
    osal_delay_ms(120);
#endif

    err = st7789_hw_configure();
    if (err != ESP_OK) return err;

    /* No readback probe here. One was tried during bring-up and removed: this
     * driver sets .miso_io_num = -1 when it owns the bus, a command and its
     * reply are two spi_device_transmit() calls so CS drops in between, and
     * the device clock is the panel's write clock, well above its read limit.
     * A probe under those three conditions returns zeroes for a healthy panel.
     * To actually read a register, add a second device handle at ~6 MHz on a
     * MISO-wired bus and issue command + dummy + data as one transaction. */

    backlight_lit(true);

    s_init_done = true;
    klog_i(TAG, "ST7789 %ux%u madctl=0x%02x swap_xy=%d col_off=%u row_off=%u ready",
           DUNEOS_DISPLAY_WIDTH, DUNEOS_DISPLAY_HEIGHT,
           DUNEOS_DISPLAY_MADCTL, DUNEOS_DISPLAY_SWAP_XY,
           DUNEOS_DISPLAY_COL_OFFSET, DUNEOS_DISPLAY_ROW_OFFSET);

    /* Clear the active display area to black on every boot so there is no
     * residual content from a previous run. */
    st7789_hw_clear(0x0000);

    return ESP_OK;
}

void st7789_hw_sleep_in(void)
{
    st7789_seq_sleep_in(&s_io, NULL);
}

void st7789_hw_sleep_out(void)
{
    st7789_seq_sleep_out(&s_io, NULL);
}

void st7789_hw_clear(uint16_t color_be)
{
    for (int i = 0; i < DUNEOS_DISPLAY_WIDTH; i++) s_clear_line[i] = color_be;
    st7789_hw_set_window(0, 0, DUNEOS_DISPLAY_WIDTH, DUNEOS_DISPLAY_HEIGHT);
    for (int row = 0; row < DUNEOS_DISPLAY_HEIGHT; row++)
        st7789_hw_data(s_clear_line, DUNEOS_DISPLAY_WIDTH * 2);
}

/* SD-CC1101-01: on a bus shared with the SD card every tenant polls (see hal_spi.c). */
static esp_err_t panel_transmit(spi_transaction_t *t)
{
#if DUNEOS_DISPLAY_BUS_SHARED
    return spi_device_polling_transmit(s_spi, t);
#else
    return spi_device_transmit(s_spi, t);
#endif
}

void st7789_hw_cmd(uint8_t c)
{
    duneos_hal_gpio_set_level(DUNEOS_DISPLAY_DC_PIN, 0);
    spi_transaction_t t = { .length = 8, .flags = SPI_TRANS_USE_TXDATA, .tx_data = { c } };
    panel_transmit(&t);
}

void st7789_hw_data(const void *buf, size_t len)
{
    if (!len) return;
    duneos_hal_gpio_set_level(DUNEOS_DISPLAY_DC_PIN, 1);
    spi_transaction_t t = { .length = len * 8, .tx_buffer = buf };
    panel_transmit(&t);
}

void st7789_hw_set_window(uint16_t x, uint16_t y, uint16_t w, uint16_t h)
{
    st7789_seq_window(&s_io, NULL, &s_geom, x, y, w, h);
}

uint16_t st7789_hw_width(void)    { return DUNEOS_DISPLAY_WIDTH; }
uint16_t st7789_hw_height(void)   { return DUNEOS_DISPLAY_HEIGHT; }
uint8_t  st7789_hw_rotation(void) { return DUNEOS_DISPLAY_ROTATION; }
