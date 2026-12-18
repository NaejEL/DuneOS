#pragma once

/*
 * DuneOS Hardware Interface: MIPI-DSI display (command channel, video scan-out
 * and a rotating copy engine).
 *
 * Pure C, no SDK types. The ESP-IDF implementation is
 * arch/riscv32/hal/hal_dsi_display.c (the ESP-IDF DSI/DPI/DBI layers, the PHY LDO and the
 * PPA). One panel per kernel.
 *
 * Returns: 0 on success, -errno on failure (ADR 001). Nothing here aborts.
 */

#include <stddef.h>
#include <stdint.h>

typedef struct {
    uint16_t panel_w, panel_h;      /* native scan order */
    uint8_t  lanes;
    uint8_t  num_fbs;               /* 1, or 2 for a flip pair (duneos_hal_dsi_flip_begin) */
    uint16_t lane_mbps;
    uint32_t dpi_clock_hz;
    uint16_t hsync_pulse, hsync_back, hsync_front;
    uint16_t vsync_pulse, vsync_back, vsync_front;
    uint8_t  ldo_chan;              /* the PHY supply */
    uint16_t ldo_mv;
} duneos_hal_dsi_cfg_t;

/* Powers the PHY, brings up the DSI bus, the command channel and the scan-out
 * buffer (cleared). The panel is not scanned yet: duneos_hal_dsi_start() does. */
int duneos_hal_dsi_open(const duneos_hal_dsi_cfg_t *cfg);

/* Releases everything open() took, in reverse. Safe after a failed open(). */
void duneos_hal_dsi_close(void);

/* One DCS command with `n` parameter bytes. */
int duneos_hal_dsi_cmd(uint8_t cmd, const uint8_t *params, size_t n);

/* One DCS read of `n` bytes. */
int duneos_hal_dsi_read(uint8_t cmd, uint8_t *out, size_t n);

/* Starts the video scan-out of the buffer. */
int duneos_hal_dsi_start(void);

/* The scan-out buffer (panel_w x panel_h RGB565, host-endian, row stride
 * panel_w) and its size. NULL before open(). */
uint16_t *duneos_hal_dsi_scanout(size_t *bytes);

/* Makes CPU writes to the panel rows [y, y + h) of the scan-out visible to the
 * scan-out DMA. */
void duneos_hal_dsi_scanout_commit(uint16_t y, uint16_t h);

/* Frame buffer `idx` (0 or 1) of a num_fbs = 2 open: the same geometry and layout as the
 * scan-out, which is buffer 0. NULL when there is no such buffer. */
uint16_t *duneos_hal_dsi_framebuffer(unsigned idx, size_t *bytes);

/* Asks for buffer `idx` to become the one scanned, writing back its panel rows
 * [y, y + h) first, and returns at once. The controller swaps at a frame boundary,
 * so the picture never tears. */
int duneos_hal_dsi_flip_begin(unsigned idx, uint16_t y, uint16_t h);

/* Blocks until the swap asked for by duneos_hal_dsi_flip_begin has happened, so the
 * old buffer is free: one refresh, at most about 17 ms at 60 Hz (-ETIMEDOUT after
 * 100 ms). */
int duneos_hal_dsi_flip_wait(void);

/* The same write-back for frame buffer `idx` (0 is the scan-out). */
void duneos_hal_dsi_scanout_commit_fb(unsigned idx, uint16_t y, uint16_t h);

/* Frames the scan-out has finished since start(); wraps. */
uint32_t duneos_hal_dsi_frames(void);

/* The copy engine: rotate the block (bx, by, bw, bh) of `src` (src_w x src_h
 * RGB565, row stride src_w) counter-clockwise by `ccw_degrees` (0, 90, 180, 270)
 * into the scan-out with its top-left at (dx, dy). The caller computes the
 * destination from its transform. Returns -ENOTSUP when the engine is not there,
 * and the caller then copies with the CPU. Blocking. */
int duneos_hal_dsi_rotate(const uint16_t *src, uint16_t src_w, uint16_t src_h,
                          uint16_t bx, uint16_t by, uint16_t bw, uint16_t bh,
                          uint16_t dx, uint16_t dy, unsigned ccw_degrees);

/* True once the copy engine is registered. */
int duneos_hal_dsi_has_rotator(void);
