#pragma once

/*
 * board_info — the text of /board.info, formatted from a fact set. Pure: no
 * ESP-IDF, no fd. vfs.c supplies the facts from board_config.h and a write
 * callback; tests/host/test_board_info.c supplies its own (SETTINGS-03).
 */

#include <stdbool.h>
#include <stddef.h>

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

/* Formats the file in chunks, each built in `buf` (cap bytes) and handed to
 * `emit` whole. Returns 0, or -EMSGSIZE when a chunk does not fit `buf` — the
 * chunk is then not emitted, so the file never silently loses a key. The head
 * is board:, psram:, heap: in that order (the launcher reads only 160 B). */
int board_info_format(const board_info_facts_t *f, unsigned heap_free,
                      char *buf, size_t cap, board_info_emit_t emit, void *ctx);
