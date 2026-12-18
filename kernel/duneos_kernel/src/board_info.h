#pragma once

/*
 * board_info — the text of /board.info, formatted from a fact set. Pure: no
 * ESP-IDF, no fd. vfs.c supplies the facts from board_config.h and a write
 * callback; tests/host/test_board_info.c supplies its own (SETTINGS-03).
 * Header-only and always_inline: it runs on the boot path (LEG-37), so it must
 * add no call frame between write_board_info and write()/snprintf.
 */

#include <errno.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdio.h>

#include "duneos/abi.h"

/* spi_host of a display that is on no SPI bus (a MIPI-DSI panel). */
#define BOARD_INFO_NO_SPI (-1)

typedef struct {
    unsigned    width, height;
    bool        fb;
    int         spi_host, mosi, clk, cs, dc, rst, bl;
    unsigned    freq_hz, rotation, madctl, swap_xy, col_offset, row_offset;
    bool        bus_shared;
} board_info_display_t;

typedef struct {
    const char *board;
    unsigned    psram_mb;
    bool        sd_slot, battery, wifi, backlight;
    const board_info_display_t *display;    /* NULL: no display block */
    bool        has_i2c0;
    int         i2c0_scl, i2c0_sda;
} board_info_facts_t;

typedef void (*board_info_emit_t)(void *ctx, const char *buf, int n);

#define BOARD_INFO_TF(b) ((b) ? "true" : "false")
#define BOARD_INFO_INLINE static inline __attribute__((always_inline))

BOARD_INFO_INLINE int board_info_put(char *buf, size_t cap, board_info_emit_t emit,
                                     void *ctx, int n)
{
    if (n < 0 || (size_t)n >= cap) return -EMSGSIZE;
    emit(ctx, buf, n);
    return 0;
}

BOARD_INFO_INLINE int board_info_display_block(const board_info_display_t *d,
                                               char *buf, size_t cap,
                                               board_info_emit_t emit, void *ctx)
{
#if defined(DUNEOS_DISPLAY_BUS_MIPI_DSI) || defined(BOARD_INFO_WITH_DSI)
    if (d->spi_host == BOARD_INFO_NO_SPI) {
        /* The panel is the fb0 size turned by `rotation` quarter turns. */
        unsigned turned = d->rotation & 1u;
        int m = snprintf(buf, cap,
            "display: st7701s\n"
            "width: %u\n"
            "height: %u\n"
            "fb: %s\n"
            "display_panel_width: %u\n"
            "display_panel_height: %u\n"
            "display_rst: %d\n"
            "display_bl: %d\n"
            "display_rotation: %u\n",
            d->width, d->height, BOARD_INFO_TF(d->fb),
            turned ? d->height : d->width, turned ? d->width : d->height,
            d->rst, d->bl, d->rotation);
        return board_info_put(buf, cap, emit, ctx, m);
    }
#endif
    int n = snprintf(buf, cap,
        "display: st7789\n"
        "width: %u\n"
        "height: %u\n"
        "fb: %s\n"
        "display_spi_host: %d\n"
        "display_mosi: %d\n"
        "display_clk: %d\n"
        "display_cs: %d\n"
        "display_dc: %d\n"
        "display_rst: %d\n"
        "display_bl: %d\n"
        "display_freq_hz: %u\n"
        "display_rotation: %u\n"
        "display_madctl: %u\n"
        "display_swap_xy: %u\n"
        "display_col_offset: %u\n"
        "display_row_offset: %u\n"
        "display_bus_shared: %s\n",
        d->width, d->height, BOARD_INFO_TF(d->fb), d->spi_host, d->mosi, d->clk,
        d->cs, d->dc, d->rst, d->bl, d->freq_hz, d->rotation, d->madctl,
        d->swap_xy, d->col_offset, d->row_offset, BOARD_INFO_TF(d->bus_shared));
    return board_info_put(buf, cap, emit, ctx, n);
}

/* Formats the file in chunks, each built in `buf` (cap bytes) and handed to
 * `emit` whole. Returns 0, or -EMSGSIZE when a chunk does not fit `buf` — the
 * chunk is then not emitted, so the file never silently loses a key. The head
 * is board:, psram:, heap: in that order (the launcher reads only 160 B). */
BOARD_INFO_INLINE int board_info_format(const board_info_facts_t *f,
                                        unsigned heap_free, char *buf, size_t cap,
                                        board_info_emit_t emit, void *ctx)
{
    int rc = board_info_put(buf, cap, emit, ctx, snprintf(buf, cap,
        "board: %s\npsram: %u\nheap: %u\n", f->board, f->psram_mb, heap_free));
    if (rc) return rc;

    rc = board_info_put(buf, cap, emit, ctx, snprintf(buf, cap,
        "version: " DUNEOS_VERSION_STRING "\n"
        "sd_slot: %s\nbattery: %s\nwifi: %s\nbacklight: %s\n",
        BOARD_INFO_TF(f->sd_slot), BOARD_INFO_TF(f->battery),
        BOARD_INFO_TF(f->wifi), BOARD_INFO_TF(f->backlight)));
    if (rc) return rc;

    if (f->display) {
        rc = board_info_display_block(f->display, buf, cap, emit, ctx);
        if (rc) return rc;
    }
    if (f->has_i2c0)
        rc = board_info_put(buf, cap, emit, ctx, snprintf(buf, cap,
            "i2c0_scl: %d\ni2c0_sda: %d\n", f->i2c0_scl, f->i2c0_sda));
    return rc;
}
