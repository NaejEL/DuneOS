#pragma once

/*
 * DuneOS framebuffer ioctl API — /dev/fb0
 *
 * /dev/fb0 is a double-buffered kernel framebuffer backed by PSRAM.
 * Only available on boards where CONFIG_DUNEOS_DRV_FB=y (requires SPIRAM).
 * The screen it describes is the one the board declares (320x170, or 480x800 on
 * a portrait MIPI-DSI panel): always read FB_GET_INFO, never assume a size.
 *
 * Typical usage:
 *
 *   int fb = open("/dev/fb0", O_RDWR);
 *
 *   fb_info_t info;
 *   ioctl(fb, FB_GET_INFO, &info);  // width, height, bpp, stride
 *
 *   // Write pixels (host-endian RGB565) at (x, y):
 *   fb_pos_t pos = { .x = x, .y = y };
 *   ioctl(fb, FB_SET_POS, &pos);
 *   write(fb, pixels, w * sizeof(uint16_t)); // one row
 *
 *   ioctl(fb, FB_FLUSH, NULL);   // present the entire back-buffer on the panel
 *   close(fb);
 *
 * Deviations from Linux fbdev, named (ADR 019 has the decision for each: F3,
 * F4 and F6 are kept or match, the rest are a later change):
 *   F1  FB_GET_INFO returns fb_info_t, not FBIOGET_VSCREENINFO /
 *       FBIOGET_FSCREENINFO.
 *   F2  A write cursor plus FB_SET_POS; no mmap, no lseek.
 *   F3  Scan-out is explicit (FB_FLUSH, FB_FLUSH_RECT): the back-buffer an app
 *       writes is not the panel's memory (an SPI panel has none; a MIPI-DSI panel
 *       scans a separate, possibly rotated buffer), so Linux's implicit scan-out
 *       has nothing to attach to.
 *   F4  /dev/fb0 exists only on PSRAM boards; the CardPuter draws from
 *       userspace.
 *   F5  The ioctl numbers are bare 0x01-0x04, not FBIOGET_* (0x46xx).
 *   F6  Pixel format is host-endian RGB565, which is Linux's too.
 *
 * Pixel format: RGB565, host byte order (little-endian on ESP32-S3 and ESP32-P4).
 * Apps always write native uint16_t values: the driver does whatever its panel
 * needs at FB_FLUSH (a byte swap towards an SPI panel, a rotation towards a
 * portrait MIPI-DSI one).
 *
 * write() advances the internal write cursor by the number of bytes written.
 * FB_SET_POS resets the cursor to the given pixel coordinate.
 * write() wraps at the end of the buffer (returns ENOSPC if already full).
 */

#include <stdint.h>

/* ioctl() is exported by the kernel ABI; declare it here for -nostdlib apps. */
extern int ioctl(int fd, unsigned long request, ...);

/* ioctl commands */
#define FB_GET_INFO    0x01  /* arg → fb_info_t *                          */
#define FB_SET_POS     0x02  /* arg ← fb_pos_t  * (pixel coordinates)      */
#define FB_FLUSH       0x03  /* arg = NULL — flush entire back-buffer       */
#define FB_FLUSH_RECT  0x04  /* arg ← fb_rect_t * — flush a sub-region     */

typedef struct {
    uint16_t width;
    uint16_t height;
    uint8_t  bpp;    /* always 16 (RGB565) */
    uint16_t stride; /* bytes per row = width * 2 */
} fb_info_t;

typedef struct {
    uint16_t x;
    uint16_t y;
} fb_pos_t;

typedef struct {
    uint16_t x;
    uint16_t y;
    uint16_t w;
    uint16_t h;
} fb_rect_t;
