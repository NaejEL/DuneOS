#pragma once

/*
 * ST7701S command layer for the Guition JC4880P443C panel (480x800, MIPI-DSI).
 *
 * Pure C: the transport (DSI DBI writes, a wait) is the caller's, handed in as
 * function pointers, so the kernel driver and the host test run the same table.
 *
 * Source of the table: ESPHome PR #12068,
 * esphome/components/mipi_dsi/models/guition.py, DriverChip "JC4880P443",
 * commit b4b98505baed1fea37c1e2e5da11c2c8ea7d2e26; SBS docs/09_board_constants
 * lists the same bytes. tools/dbt/tests/fixtures/st7701_guition_init.txt is that
 * transcription and a test holds the table to it.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define ST7701_SLPOUT   0x11
#define ST7701_DISPON   0x29
#define ST7701_RDDPM    0x0A
#define ST7701_PAGE_SEL 0xFF

/* RDDPM bits: sleep out and display on. */
#define ST7701_RDDPM_SLEEP_OUT 0x10
#define ST7701_RDDPM_DISPLAY   0x04

#define ST7701_SLPOUT_MS 120
#define ST7701_DISPON_MS 20

typedef struct {
    uint8_t cmd;
    uint8_t n;               /* parameter bytes */
    uint8_t delay_ms;        /* wait after the command */
    const uint8_t *params;
} st7701_step_t;

extern const st7701_step_t st7701_guition_init[];
extern const size_t        st7701_guition_init_len;

typedef struct {
    int (*cmd)(void *ctx, uint8_t cmd, const uint8_t *params, size_t n);
    int (*delay_ms)(void *ctx, unsigned ms);
} st7701_io_t;

/* Sends every step in order. Returns 0 or the first non-zero value the transport
 * returned; -EINVAL on a malformed `io`. */
int st7701_run(const st7701_io_t *io, void *ctx, const st7701_step_t *steps, size_t count);

/* True when an RDDPM byte says the panel left sleep and its display is on. */
bool st7701_dpm_is_on(uint8_t rddpm);
