// First: a board with GPIO expanders defines DUNEOS_GPIO_DIR_INPUT as a macro, which breaks the enum.
#include "duneos/hal_gpio.h"
#include "duneos/hal_spi.h"
#include "st7789_hw.h"
#include "duneos/klog.h"
#include "duneos/hal_usb.h"
#include "board_config.h"
#include "duneos/st7789_seq.h"
#include "../backlight/backlight.h"

#include "duneos/osal.h"

#include <errno.h>
#include <string.h>
#include <stdbool.h>

static const char *TAG = "duneos/st7789_hw";

static duneos_hal_spi_dev_t *s_spi       = NULL;
static bool                  s_init_done = false;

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

int st7789_hw_configure(void)
{
    if (st7789_seq_init(&s_io, NULL, DUNEOS_DISPLAY_MADCTL) != 0) {
        klog_e(TAG, "ST7789 init sequence failed");
        return -EIO;
    }
#if defined(DUNEOS_DISPLAY_INVERT) && !DUNEOS_DISPLAY_INVERT
    if (st7789_seq_invert(&s_io, NULL, 0) != 0) {
        klog_e(TAG, "ST7789 INVOFF failed");
        return -EIO;
    }
#endif
    return 0;
}

int st7789_hw_init(void)
{
    if (s_init_done) return 0;

    /* Setting up the pad would switch off a USB pad (usb_boot_mode.h, capability 5). */
    if (duneos_hal_usb_pin_shared(DUNEOS_DISPLAY_DC_PIN) ||
        (DUNEOS_DISPLAY_RST_PIN >= 0 && duneos_hal_usb_pin_shared(DUNEOS_DISPLAY_RST_PIN)))
        return -ENOTSUP;

    /* Configure output GPIOs: DC (mandatory), RST (optional). The backlight
     * line belongs to the backlight driver (ADR 056). */
    duneos_hal_gpio_set_dir(DUNEOS_DISPLAY_DC_PIN, DUNEOS_GPIO_DIR_OUTPUT);
#if DUNEOS_DISPLAY_RST_PIN >= 0
    duneos_hal_gpio_set_dir(DUNEOS_DISPLAY_RST_PIN, DUNEOS_GPIO_DIR_OUTPUT);
#endif

    /* On a bus the SD card shares this joins it, with the card's MISO. */
    const duneos_hal_spi_bus_config_t bus = {
        .bus_id   = DUNEOS_DISPLAY_SPI_HOST,
        .mosi_pin = DUNEOS_DISPLAY_MOSI_PIN,
        .miso_pin = -1,
        .clk_pin  = DUNEOS_DISPLAY_CLK_PIN,
    };
    const duneos_hal_spi_dev_config_t dev = {
        .cs_pin = DUNEOS_DISPLAY_CS_PIN, .mode = 0, .freq_hz = DUNEOS_DISPLAY_FREQ_HZ,
    };
    duneos_hal_spi_t *spi = duneos_hal_spi_bus_init(&bus);
    if (spi) s_spi = duneos_hal_spi_dev_add(spi, &dev);
    if (!s_spi) {
        int err = errno;
        klog_e(TAG, "panel SPI: %s", strerror(err));
        duneos_hal_spi_bus_deinit(spi);
        return -err;
    }

#if DUNEOS_DISPLAY_RST_PIN >= 0
    duneos_hal_gpio_set_level(DUNEOS_DISPLAY_RST_PIN, 0);
    osal_delay_ms(10);
    duneos_hal_gpio_set_level(DUNEOS_DISPLAY_RST_PIN, 1);
    osal_delay_ms(120);
#endif

    int rc = st7789_hw_configure();
    if (rc != 0) return rc;

    /* No readback probe here. One was tried during bring-up and removed: this
     * driver has no MISO when it owns the bus, a command and its reply are two
     * transfers so CS rises in between, and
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

    return 0;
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

void st7789_hw_cmd(uint8_t c)
{
    duneos_hal_gpio_set_level(DUNEOS_DISPLAY_DC_PIN, 0);
    duneos_hal_spi_transfer(s_spi, &c, NULL, 1);
}

void st7789_hw_data(const void *buf, size_t len)
{
    if (!len) return;
    duneos_hal_gpio_set_level(DUNEOS_DISPLAY_DC_PIN, 1);
    duneos_hal_spi_transfer(s_spi, buf, NULL, len);
}

void st7789_hw_set_window(uint16_t x, uint16_t y, uint16_t w, uint16_t h)
{
    st7789_seq_window(&s_io, NULL, &s_geom, x, y, w, h);
}

uint16_t st7789_hw_width(void)    { return DUNEOS_DISPLAY_WIDTH; }
uint16_t st7789_hw_height(void)   { return DUNEOS_DISPLAY_HEIGHT; }
uint8_t  st7789_hw_rotation(void) { return DUNEOS_DISPLAY_ROTATION; }
