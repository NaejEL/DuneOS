/*
 * MIPI-DSI display HAL backend: ESP-IDF esp_lcd DSI/DPI/DBI, the PHY LDO and the PPA
 * behind duneos/hal_dsi_display.h. The ESP-IDF types stay inside this translation
 * unit, and no error code leaves it as anything but -errno.
 */
#include "duneos/hal_dsi_display.h"

#include "driver/ppa.h"
#include "esp_cache.h"
#include "esp_ldo_regulator.h"
#include "esp_lcd_mipi_dsi.h"
#include "esp_lcd_panel_io.h"
#include "esp_lcd_panel_ops.h"
#include "esp_err.h"

#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"

#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#define DSI_VIRTUAL_CHANNEL 0
#define RGB565_BYTES        2u

static esp_ldo_channel_handle_t  s_ldo;
static esp_lcd_dsi_bus_handle_t  s_bus;
static esp_lcd_panel_io_handle_t s_io;
static esp_lcd_panel_handle_t    s_dpi;
static ppa_client_handle_t       s_ppa;
static uint16_t                  s_pw, s_ph;
static uint16_t                 *s_scanout;
static uint16_t                 *s_fbs[2];
static size_t                    s_scanout_bytes;
static volatile uint32_t         s_frames;
static SemaphoreHandle_t         s_vsync;

#define FLIP_FRAMES   1
#define FLIP_WAIT_MS  100

static int errno_of(esp_err_t err)
{
    switch (err) {
    case ESP_OK:                  return 0;
    case ESP_ERR_NO_MEM:          return -ENOMEM;
    case ESP_ERR_INVALID_ARG:     return -EINVAL;
    case ESP_ERR_TIMEOUT:         return -ETIMEDOUT;
    case ESP_ERR_NOT_FOUND:       return -ENODEV;
    case ESP_ERR_NOT_SUPPORTED:   return -ENOTSUP;
    case ESP_ERR_INVALID_STATE:   return -EBUSY;
    default:                      return -EIO;
    }
}

static bool on_refresh_done(esp_lcd_panel_handle_t panel,
                            esp_lcd_dpi_panel_event_data_t *edata, void *user_ctx)
{
    (void)panel; (void)edata; (void)user_ctx;
    s_frames++;
    BaseType_t woken = pdFALSE;
    if (s_vsync)
        xSemaphoreGiveFromISR(s_vsync, &woken);
    return woken == pdTRUE;
}

void duneos_hal_dsi_close(void)
{
    if (s_ppa)  { ppa_unregister_client(s_ppa); s_ppa = NULL; }
    if (s_dpi)  { esp_lcd_panel_del(s_dpi); s_dpi = NULL; }
    if (s_io)   { esp_lcd_panel_io_del(s_io); s_io = NULL; }
    if (s_bus)  { esp_lcd_del_dsi_bus(s_bus); s_bus = NULL; }
    if (s_ldo)  { esp_ldo_release_channel(s_ldo); s_ldo = NULL; }
    if (s_vsync) { vSemaphoreDelete(s_vsync); s_vsync = NULL; }
    s_scanout = NULL;
    s_fbs[0] = s_fbs[1] = NULL;
    s_scanout_bytes = 0;
}

int duneos_hal_dsi_open(const duneos_hal_dsi_cfg_t *cfg)
{
    if (!cfg || s_bus)
        return -EINVAL;

    esp_ldo_channel_config_t ldo = {
        .chan_id = cfg->ldo_chan,
        .voltage_mv = cfg->ldo_mv,
    };
    int rc = errno_of(esp_ldo_acquire_channel(&ldo, &s_ldo));
    if (rc)
        goto fail;

    esp_lcd_dsi_bus_config_t bus = {
        .bus_id = 0,
        .num_data_lanes = cfg->lanes,
        .lane_bit_rate_mbps = (float)cfg->lane_mbps,
    };
    rc = errno_of(esp_lcd_new_dsi_bus(&bus, &s_bus));
    if (rc)
        goto fail;

    esp_lcd_dbi_io_config_t dbi = {
        .virtual_channel = DSI_VIRTUAL_CHANNEL,
        .lcd_cmd_bits = 8,
        .lcd_param_bits = 8,
    };
    rc = errno_of(esp_lcd_new_panel_io_dbi(s_bus, &dbi, &s_io));
    if (rc)
        goto fail;

    esp_lcd_dpi_panel_config_t dpi = {
        .virtual_channel = DSI_VIRTUAL_CHANNEL,
        .dpi_clk_src = MIPI_DSI_DPI_CLK_SRC_DEFAULT,
        .dpi_clock_freq_mhz = (float)cfg->dpi_clock_hz / 1000000.0f,
        .in_color_format = LCD_COLOR_FMT_RGB565,
        .out_color_format = LCD_COLOR_FMT_RGB565,
        .num_fbs = cfg->num_fbs == 2 ? 2 : 1,
        .video_timing = {
            .h_size = cfg->panel_w,
            .v_size = cfg->panel_h,
            .hsync_pulse_width = cfg->hsync_pulse,
            .hsync_back_porch = cfg->hsync_back,
            .hsync_front_porch = cfg->hsync_front,
            .vsync_pulse_width = cfg->vsync_pulse,
            .vsync_back_porch = cfg->vsync_back,
            .vsync_front_porch = cfg->vsync_front,
        },
    };
    rc = errno_of(esp_lcd_new_panel_dpi(s_bus, &dpi, &s_dpi));
    if (rc)
        goto fail;

    void *fb = NULL;
    rc = errno_of(esp_lcd_dpi_panel_get_frame_buffer(s_dpi, 1, &fb));
    if (rc == 0 && !fb)
        rc = -ENOMEM;
    if (rc)
        goto fail;

    void *fb2 = NULL;
    if (cfg->num_fbs == 2) {
        rc = errno_of(esp_lcd_dpi_panel_get_frame_buffer(s_dpi, 2, &fb, &fb2));
        if (rc == 0 && (!fb || !fb2))
            rc = -ENOMEM;
        if (rc)
            goto fail;
        s_vsync = xSemaphoreCreateCounting(FLIP_FRAMES, 0);
        if (!s_vsync) {
            rc = -ENOMEM;
            goto fail;
        }
    }

    esp_lcd_dpi_panel_event_callbacks_t cbs = { .on_refresh_done = on_refresh_done };
    rc = errno_of(esp_lcd_dpi_panel_register_event_callbacks(s_dpi, &cbs, NULL));
    if (rc)
        goto fail;

    s_pw = cfg->panel_w;
    s_ph = cfg->panel_h;
    s_scanout = fb;
    s_scanout_bytes = (size_t)s_pw * s_ph * RGB565_BYTES;
    s_fbs[0] = fb;
    s_fbs[1] = fb2;
    memset(s_scanout, 0, s_scanout_bytes);
    esp_cache_msync(s_scanout, s_scanout_bytes, ESP_CACHE_MSYNC_FLAG_DIR_C2M);
    if (fb2) {
        memset(fb2, 0, s_scanout_bytes);
        esp_cache_msync(fb2, s_scanout_bytes, ESP_CACHE_MSYNC_FLAG_DIR_C2M);
    }

    ppa_client_config_t ppa = { .oper_type = PPA_OPERATION_SRM };
    if (ppa_register_client(&ppa, &s_ppa) != ESP_OK)
        s_ppa = NULL;
    return 0;

fail:
    duneos_hal_dsi_close();
    return rc;
}

int duneos_hal_dsi_cmd(uint8_t cmd, const uint8_t *params, size_t n)
{
    if (!s_io)
        return -ENODEV;
    return errno_of(esp_lcd_panel_io_tx_param(s_io, cmd, n ? params : NULL, n));
}

int duneos_hal_dsi_read(uint8_t cmd, uint8_t *out, size_t n)
{
    if (!s_io)
        return -ENODEV;
    if (!out || !n)
        return -EINVAL;
    return errno_of(esp_lcd_panel_io_rx_param(s_io, cmd, out, n));
}

int duneos_hal_dsi_start(void)
{
    if (!s_dpi)
        return -ENODEV;
    s_frames = 0;
    return errno_of(esp_lcd_panel_init(s_dpi));
}

uint16_t *duneos_hal_dsi_scanout(size_t *bytes)
{
    if (bytes)
        *bytes = s_scanout_bytes;
    return s_scanout;
}

void duneos_hal_dsi_scanout_commit_fb(unsigned idx, uint16_t y, uint16_t h)
{
    uint16_t *fb = idx ? s_fbs[1] : s_scanout;
    if (!fb || y >= s_ph)
        return;
    if (h > s_ph - y)
        h = (uint16_t)(s_ph - y);
    esp_cache_msync(&fb[(size_t)y * s_pw], (size_t)h * s_pw * RGB565_BYTES,
                    ESP_CACHE_MSYNC_FLAG_DIR_C2M | ESP_CACHE_MSYNC_FLAG_UNALIGNED);
}

void duneos_hal_dsi_scanout_commit(uint16_t y, uint16_t h)
{
    duneos_hal_dsi_scanout_commit_fb(0, y, h);
}

uint16_t *duneos_hal_dsi_framebuffer(unsigned idx, size_t *bytes)
{
    if (idx > 1 || !s_fbs[idx])
        return NULL;
    if (bytes)
        *bytes = s_scanout_bytes;
    return s_fbs[idx];
}

int duneos_hal_dsi_flip_begin(unsigned idx, uint16_t y, uint16_t h)
{
    if (idx > 1 || !s_fbs[idx] || !s_vsync || !s_dpi)
        return -ENODEV;
    if (y >= s_ph || !h)
        return -EINVAL;
    if (h > s_ph - y)
        h = (uint16_t)(s_ph - y);

    while (xSemaphoreTake(s_vsync, 0) == pdTRUE) { }
    return errno_of(esp_lcd_panel_draw_bitmap(s_dpi, 0, y, s_pw, y + h, s_fbs[idx]));
}

int duneos_hal_dsi_flip_wait(void)
{
    if (!s_vsync)
        return -ENODEV;
    for (int i = 0; i < FLIP_FRAMES; i++)
        if (xSemaphoreTake(s_vsync, pdMS_TO_TICKS(FLIP_WAIT_MS)) != pdTRUE)
            return -ETIMEDOUT;
    return 0;
}

uint32_t duneos_hal_dsi_frames(void)
{
    return s_frames;
}

int duneos_hal_dsi_has_rotator(void)
{
    return s_ppa != NULL;
}

int duneos_hal_dsi_rotate(const uint16_t *src, uint16_t src_w, uint16_t src_h,
                          uint16_t bx, uint16_t by, uint16_t bw, uint16_t bh,
                          uint16_t dx, uint16_t dy, unsigned ccw_degrees)
{
    if (!s_ppa || !s_scanout)
        return -ENOTSUP;

    ppa_srm_rotation_angle_t angle;
    switch (ccw_degrees) {
    case 0:   angle = PPA_SRM_ROTATION_ANGLE_0;   break;
    case 90:  angle = PPA_SRM_ROTATION_ANGLE_90;  break;
    case 180: angle = PPA_SRM_ROTATION_ANGLE_180; break;
    case 270: angle = PPA_SRM_ROTATION_ANGLE_270; break;
    default:  return -EINVAL;
    }

    ppa_srm_oper_config_t op = {
        .in = {
            .buffer = src,
            .pic_w = src_w, .pic_h = src_h,
            .block_w = bw, .block_h = bh,
            .block_offset_x = bx, .block_offset_y = by,
            .srm_cm = PPA_SRM_COLOR_MODE_RGB565,
        },
        .out = {
            .buffer = s_scanout,
            .buffer_size = (uint32_t)s_scanout_bytes,
            .pic_w = s_pw, .pic_h = s_ph,
            .block_offset_x = dx, .block_offset_y = dy,
            .srm_cm = PPA_SRM_COLOR_MODE_RGB565,
        },
        .rotation_angle = angle,
        .scale_x = 1.0f,
        .scale_y = 1.0f,
        .mode = PPA_TRANS_MODE_BLOCKING,
    };
    return errno_of(ppa_do_scale_rotate_mirror(s_ppa, &op));
}
