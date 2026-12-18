/*
 * /dev/fb0 on a MIPI-DSI panel (the Guition JC4880P443C's ST7701S). The contract is
 * the one drv_fb_st7789.c keeps: a host-endian RGB565 back-buffer in PSRAM that
 * apps write, and an explicit FB_FLUSH / FB_FLUSH_RECT that presents it.
 *
 * The back-buffer is the logical screen. When the logical screen is the panel as it
 * is scanned (rotation 0, the Guition held portrait) the DPI controller owns two
 * frame buffers and the app draws into the one that is not scanned: a flush writes
 * the touched rows back, swaps the scanned buffer at a frame boundary (no tearing, no
 * rotating copy), then copies the touched rows into the buffer it just left so both
 * hold the same picture. For any other rotation the panel scans a turned buffer, so
 * a flush turns the flushed rectangle onto it; every coordinate of that turn comes
 * from lib/fb_xform. The ESP-IDF side (DSI, DPI, PPA, LDO) is behind
 * duneos/hal_dsi_display.h.
 */
#include "duneos/dev_driver.h"
#include "duneos/driver_init.h"
#include "duneos/fb_ioctl.h"
#include "duneos/fb_xform.h"
#include "duneos/hal_dsi_display.h"
#include "duneos/hal_gpio.h"
#include "duneos/hal_time.h"
#include "duneos/klog.h"
#include "duneos/osal.h"
#include "duneos/st7701.h"
#include "board_config.h"
#include "../backlight/backlight.h"

#include <errno.h>
#include <string.h>

static const char *TAG = "duneos/fb0";

#define RGB565_BYTES            2u
#define FB_BYTES                ((size_t)DUNEOS_DISPLAY_WIDTH * DUNEOS_DISPLAY_HEIGHT * RGB565_BYTES)
/* The PPA wants external memory aligned to both cache line sizes (128 B on the P4). */
#define FB_ALIGN                128u
#define RESET_HIGH_MS           5u
#define RESET_LOW_MS            10u
#define RESET_SETTLE_MS         120u
#define REFRESH_SAMPLE_MS       250u

typedef struct {
    uint32_t pos;
    uint8_t  _pad[12];
} fb_priv_t;

_Static_assert(sizeof(fb_priv_t) <= DUNEOS_DEV_PRIV_SIZE, "fb_priv_t too large");

static uint16_t     *s_fb;
static osal_mutex_t  s_lock;
static fbx_geom_t    s_geom;
static bool          s_use_ppa;
static bool          s_direct;
static unsigned      s_back;
static uint16_t      s_dirty_lo, s_dirty_hi;
static bool          s_pending;
static uint16_t      s_pend_lo, s_pend_n;
static uint16_t     *s_shown;

static int dsi_cmd(void *ctx, uint8_t cmd, const uint8_t *params, size_t n)
{
    (void)ctx;
    return duneos_hal_dsi_cmd(cmd, params, n);
}

static int dsi_delay(void *ctx, unsigned ms)
{
    (void)ctx;
    osal_delay_ms(ms);
    return 0;
}

static int panel_reset(void)
{
    int rc = duneos_hal_gpio_set_dir(DUNEOS_DISPLAY_RST_PIN, DUNEOS_GPIO_DIR_OUTPUT);
    if (rc)
        return rc < 0 ? -EIO : rc;
    duneos_hal_gpio_set_level(DUNEOS_DISPLAY_RST_PIN, 1);
    osal_delay_ms(RESET_HIGH_MS);
    duneos_hal_gpio_set_level(DUNEOS_DISPLAY_RST_PIN, 0);
    osal_delay_ms(RESET_LOW_MS);
    duneos_hal_gpio_set_level(DUNEOS_DISPLAY_RST_PIN, 1);
    osal_delay_ms(RESET_SETTLE_MS);
    return 0;
}

static void log_panel_state(void)
{
    uint8_t dpm = 0;
    int rc = duneos_hal_dsi_read(ST7701_RDDPM, &dpm, 1);
    if (rc) {
        klog_w(TAG, "RDDPM read failed (%d): the command path is not proven", rc);
        return;
    }
    klog_i(TAG, "panel RDDPM 0x%02x: sleep %s, display %s", dpm,
           (dpm & ST7701_RDDPM_SLEEP_OUT) ? "out" : "in",
           (dpm & ST7701_RDDPM_DISPLAY) ? "on" : "off");
    if (!st7701_dpm_is_on(dpm))
        klog_w(TAG, "the panel did not report sleep out and display on");
}

static void log_refresh(void)
{
    uint32_t f0 = duneos_hal_dsi_frames();
    uint64_t t0 = duneos_hal_monotonic_us();
    osal_delay_ms(REFRESH_SAMPLE_MS);
    uint32_t frames = duneos_hal_dsi_frames() - f0;
    uint64_t us = duneos_hal_monotonic_us() - t0;
    uint32_t cents = us ? (uint32_t)((uint64_t)frames * 100000000ull / us) : 0;
    klog_i(TAG, "scan-out %u.%02u Hz (%u frames in %u ms)", (unsigned)(cents / 100),
           (unsigned)(cents % 100), (unsigned)frames, (unsigned)(us / 1000));
}

static int fb_init(void)
{
    int rc = fbx_geom_init(&s_geom, DUNEOS_DISPLAY_WIDTH, DUNEOS_DISPLAY_HEIGHT,
                           DUNEOS_DISPLAY_NATIVE_COLS, DUNEOS_DISPLAY_NATIVE_ROWS,
                           DUNEOS_DISPLAY_ROTATION);
    if (rc) {
        klog_e(TAG, "display geometry %dx%d is not the %dx%d panel turned by %d",
               DUNEOS_DISPLAY_WIDTH, DUNEOS_DISPLAY_HEIGHT, DUNEOS_DISPLAY_NATIVE_COLS,
               DUNEOS_DISPLAY_NATIVE_ROWS, DUNEOS_DISPLAY_ROTATION);
        return -1;
    }

    s_direct = DUNEOS_DISPLAY_ROTATION == 0;
    s_dirty_lo = s_dirty_hi = 0;
    s_pending = false;
    if (!s_direct) {
        s_fb = osal_mem_aligned_alloc(FB_ALIGN, FB_BYTES, OSAL_MEM_EXTERNAL);
        if (!s_fb) {
            klog_e(TAG, "PSRAM alloc %u bytes failed", (unsigned)FB_BYTES);
            return -1;
        }
        memset(s_fb, 0, FB_BYTES);
    }

    s_lock = osal_mutex_create();
    if (!s_lock) {
        klog_e(TAG, "no mutex");
        goto fail;
    }

    duneos_hal_dsi_cfg_t cfg = {
        .panel_w = DUNEOS_DISPLAY_NATIVE_COLS,
        .panel_h = DUNEOS_DISPLAY_NATIVE_ROWS,
        .lanes = DUNEOS_DISPLAY_DSI_LANES,
        .num_fbs = s_direct ? 2 : 1,
        .lane_mbps = DUNEOS_DISPLAY_DSI_LANE_MBPS,
        .dpi_clock_hz = DUNEOS_DISPLAY_DPI_CLOCK_HZ,
        .hsync_pulse = DUNEOS_DISPLAY_HSYNC_PULSE,
        .hsync_back = DUNEOS_DISPLAY_HSYNC_BACK,
        .hsync_front = DUNEOS_DISPLAY_HSYNC_FRONT,
        .vsync_pulse = DUNEOS_DISPLAY_VSYNC_PULSE,
        .vsync_back = DUNEOS_DISPLAY_VSYNC_BACK,
        .vsync_front = DUNEOS_DISPLAY_VSYNC_FRONT,
        .ldo_chan = DUNEOS_DISPLAY_PHY_LDO_CHAN,
        .ldo_mv = DUNEOS_DISPLAY_PHY_LDO_MV,
    };
    rc = duneos_hal_dsi_open(&cfg);
    if (rc) {
        klog_e(TAG, "DSI bring-up (PHY LDO ch%d %d mV, bus, DPI) failed (%d)",
               DUNEOS_DISPLAY_PHY_LDO_CHAN, DUNEOS_DISPLAY_PHY_LDO_MV, rc);
        goto fail;
    }
    klog_i(TAG, "PHY LDO channel %d at %d mV", DUNEOS_DISPLAY_PHY_LDO_CHAN,
           DUNEOS_DISPLAY_PHY_LDO_MV);

    rc = panel_reset();
    if (rc) {
        klog_e(TAG, "panel reset on GPIO%d failed (%d)", DUNEOS_DISPLAY_RST_PIN, rc);
        goto fail_dsi;
    }

    const st7701_io_t io = { dsi_cmd, dsi_delay };
    rc = st7701_run(&io, NULL, st7701_guition_init, st7701_guition_init_len);
    if (rc) {
        klog_e(TAG, "ST7701S init sequence failed (%d)", rc);
        goto fail_dsi;
    }
    log_panel_state();

    rc = duneos_hal_dsi_start();
    if (rc) {
        klog_e(TAG, "DPI scan-out start failed (%d)", rc);
        goto fail_dsi;
    }
    size_t scan_bytes = 0;
    uint16_t *scan = duneos_hal_dsi_scanout(&scan_bytes);
    size_t back_bytes = 0;
    if (s_direct) {
        s_back = 1;
        s_fb = duneos_hal_dsi_framebuffer(s_back, &back_bytes);
        if (!scan || !s_fb || scan_bytes < FB_BYTES || back_bytes < FB_BYTES) {
            klog_e(TAG, "frame buffers are %u and %u bytes, the screen needs %u",
                   (unsigned)scan_bytes, (unsigned)back_bytes, (unsigned)FB_BYTES);
            s_fb = NULL;
            goto fail_dsi;
        }
    }
    s_use_ppa = !s_direct && duneos_hal_dsi_has_rotator() != 0;
    klog_i(TAG, "/dev/fb0 ready: %ux%u, panel %ux%u rotation %u, %u Mbps x%u lanes, DPI %u Hz, "
           "present by %s, PSRAM %u + %u bytes",
           DUNEOS_DISPLAY_WIDTH, DUNEOS_DISPLAY_HEIGHT, DUNEOS_DISPLAY_NATIVE_COLS,
           DUNEOS_DISPLAY_NATIVE_ROWS, DUNEOS_DISPLAY_ROTATION, DUNEOS_DISPLAY_DSI_LANE_MBPS,
           DUNEOS_DISPLAY_DSI_LANES, (unsigned)DUNEOS_DISPLAY_DPI_CLOCK_HZ,
           s_direct ? "vsync buffer flip" : (s_use_ppa ? "PPA rotation" : "software rotation"),
           (unsigned)(s_direct ? back_bytes : FB_BYTES), (unsigned)scan_bytes);
    log_refresh();

    backlight_lit(true);
    return 0;

fail_dsi:
    duneos_hal_dsi_close();
fail:
    if (s_lock) {
        osal_mutex_destroy(s_lock);
        s_lock = NULL;
    }
    if (!s_direct)
        osal_mem_free(s_fb);
    s_fb = NULL;
    return -1;
}

static void present_software(fbx_rect_t logical, fbx_rect_t panel)
{
    size_t scan_bytes = 0;
    uint16_t *scan = duneos_hal_dsi_scanout(&scan_bytes);
    if (!scan)
        return;
    fbx_copy_rect(&s_geom, s_fb, scan, logical);
    duneos_hal_dsi_scanout_commit(panel.y, panel.h);
}

static void note_dirty(uint16_t lo, uint16_t hi)
{
    if (s_dirty_hi == s_dirty_lo) {
        s_dirty_lo = lo;
        s_dirty_hi = hi;
        return;
    }
    if (lo < s_dirty_lo) s_dirty_lo = lo;
    if (hi > s_dirty_hi) s_dirty_hi = hi;
}

/* A flush only asks for the swap. The old front buffer is not ours until the
 * controller has swapped, so the next write or flush waits for that, then copies the
 * rows just shown into it: both buffers are equal again. Caller holds s_lock. */
static void flip_settle(void)
{
    if (!s_pending)
        return;
    int rc = duneos_hal_dsi_flip_wait();
    if (rc)
        klog_w(TAG, "buffer flip wait failed (%d)", rc);
    size_t stride = (size_t)DUNEOS_DISPLAY_WIDTH;
    memcpy(s_fb + (size_t)s_pend_lo * stride, s_shown + (size_t)s_pend_lo * stride,
           (size_t)s_pend_n * stride * RGB565_BYTES);
    duneos_hal_dsi_scanout_commit_fb(s_back, s_pend_lo, s_pend_n);
    s_pending = false;
}

static void present_flip(uint16_t y, uint16_t h)
{
    flip_settle();
    note_dirty(y, (uint16_t)(y + h));
    uint16_t lo = s_dirty_lo, n = (uint16_t)(s_dirty_hi - s_dirty_lo);

    int rc = duneos_hal_dsi_flip_begin(s_back, lo, n);
    if (rc) {
        klog_w(TAG, "buffer flip failed (%d)", rc);
        s_dirty_lo = s_dirty_hi = 0;
        return;
    }
    s_shown = s_fb;
    s_pend_lo = lo;
    s_pend_n = n;
    s_back ^= 1u;
    s_fb = duneos_hal_dsi_framebuffer(s_back, NULL);
    s_pending = true;
    s_dirty_lo = s_dirty_hi = 0;
}

static void present(uint16_t x, uint16_t y, uint16_t w, uint16_t h)
{
    fbx_rect_t logical = { x, y, w, h };
    fbx_rect_t panel = fbx_rect_to_panel(&s_geom, logical);

    if (s_direct) {
        present_flip(panel.y, panel.h);
        return;
    }
    if (s_use_ppa) {
        int rc = duneos_hal_dsi_rotate(s_fb, s_geom.lw, s_geom.lh, x, y, w, h,
                                       panel.x, panel.y, fbx_ccw_degrees(&s_geom));
        if (rc == 0)
            return;
        klog_w(TAG, "PPA rotation failed (%d): software rotation from now on", rc);
        s_use_ppa = false;
    }
    present_software(logical, panel);
}

static int fb_open(duneos_devfd_t *fd, int flags)
{
    (void)flags;
    ((fb_priv_t *)fd->priv)->pos = 0;
    return 0;
}

static ssize_t fb_write(duneos_devfd_t *fd, const void *buf, size_t len)
{
    fb_priv_t *p = (fb_priv_t *)fd->priv;

    if (p->pos >= FB_BYTES) { errno = ENOSPC; return -1; }
    size_t avail = FB_BYTES - p->pos;
    if (len > avail) len = avail;

    osal_mutex_lock(s_lock);
    if (s_direct)
        flip_settle();
    memcpy((uint8_t *)s_fb + p->pos, buf, len);
    if (s_direct && len) {
        uint32_t row_bytes = (uint32_t)DUNEOS_DISPLAY_WIDTH * RGB565_BYTES;
        note_dirty((uint16_t)(p->pos / row_bytes), (uint16_t)((p->pos + len - 1) / row_bytes + 1));
    }
    osal_mutex_unlock(s_lock);
    p->pos += (uint32_t)len;
    return (ssize_t)len;
}

static int fb_ioctl(duneos_devfd_t *fd, int cmd, void *arg)
{
    fb_priv_t *p = (fb_priv_t *)fd->priv;

    switch (cmd) {
    case FB_GET_INFO: {
        fb_info_t *info = arg;
        info->width  = DUNEOS_DISPLAY_WIDTH;
        info->height = DUNEOS_DISPLAY_HEIGHT;
        info->bpp    = 16;
        info->stride = DUNEOS_DISPLAY_WIDTH * 2;
        return 0;
    }
    case FB_SET_POS: {
        const fb_pos_t *pos = arg;
        if (pos->x >= DUNEOS_DISPLAY_WIDTH || pos->y >= DUNEOS_DISPLAY_HEIGHT) {
            errno = EINVAL;
            return -1;
        }
        p->pos = (uint32_t)pos->y * DUNEOS_DISPLAY_WIDTH * 2 + pos->x * 2;
        return 0;
    }
    case FB_FLUSH:
        osal_mutex_lock(s_lock);
        present(0, 0, DUNEOS_DISPLAY_WIDTH, DUNEOS_DISPLAY_HEIGHT);
        osal_mutex_unlock(s_lock);
        return 0;
    case FB_FLUSH_RECT: {
        const fb_rect_t *r = arg;
        if (!r || r->x + r->w > DUNEOS_DISPLAY_WIDTH || r->y + r->h > DUNEOS_DISPLAY_HEIGHT) {
            errno = EINVAL;
            return -1;
        }
        if (r->w && r->h) {
            osal_mutex_lock(s_lock);
            present(r->x, r->y, r->w, r->h);
            osal_mutex_unlock(s_lock);
        }
        return 0;
    }
    default:
        errno = ENOTTY;
        return -1;
    }
}

static const duneos_dev_driver_t s_drv_fb = {
    .name  = "fb0",
    .init  = fb_init,
    .open  = fb_open,
    .write = fb_write,
    .ioctl = fb_ioctl,
};

void drv_fb_dsi_register(void)
{
    duneos_dev_register(&s_drv_fb);
}

DUNEOS_DRIVER_REGISTER(5, drv_fb_dsi_register);
