#pragma once

/*
 * board_info — the text of /board.info, formatted from a fact set. Pure: no
 * ESP-IDF, no fd. vfs.c supplies the facts from board_config.h and a write
 * callback; tests/host/test_board_info.c supplies its own (SETTINGS-03).
 * The formatter is header-only and always_inline: it runs on the boot path
 * (LEG-37), so it adds no call frame between write_board_info and write()/snprintf.
 * The comparison with the file on flash is in board_info.c, in small frames.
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

/* Sequential read of the file on disk: bytes read, 0 at its end, or -errno. */
typedef int (*board_info_read_t)(void *ctx, char *buf, size_t n);

/* A stored heap: line this close to the current one is kept as it is. */
#define BOARD_INFO_HEAP_TOLERANCE 4096u

/* The compare of the file on disk with what board_info_format() writes now,
 * fed as board_info_format()'s emit: any byte other than the heap figure
 * differs, the heap figure is BOARD_INFO_HEAP_TOLERANCE or more away (or is not
 * the digits the formatter would print), or the file is shorter or longer.
 * It runs inside board_info_sync(), the one place the file is replaced, so it
 * adds no call frame that holds the formatter's buffers (LEG-37). */
typedef struct {
    board_info_read_t rd;
    void             *rctx;
    unsigned          heap_new;
    bool              differ;
    bool              first;
} board_info_cmp_t;

BOARD_INFO_INLINE void board_info_cmp_begin(board_info_cmp_t *c, board_info_read_t rd,
                                            void *rctx, unsigned heap_new)
{
    c->rd = rd;
    c->rctx = rctx;
    c->heap_new = heap_new;
    c->differ = false;
    c->first = true;
}

void board_info_cmp_emit(void *ctx, const char *buf, int n);

/* True when the compare found a difference or the file goes on past the text. */
bool board_info_cmp_end(board_info_cmp_t *c);

/* The file's four steps, as the boot path runs them. `open(ctx, false)` opens the
 * file to read, `open(ctx, true)` to replace it; each returns 0 or -errno. The
 * write is reached only when the compare says the file is stale. Returns 0 (kept), 1
 * (written), -EMSGSIZE (a chunk did not fit, the file is partial) or the -errno
 * of the write open. */
typedef struct {
    int  (*open)(void *ctx, bool for_write);
    int  (*read)(void *ctx, char *buf, size_t n);
    void (*emit)(void *ctx, const char *buf, int n);
    void (*close)(void *ctx);
} board_info_io_t;

BOARD_INFO_INLINE int board_info_sync(const board_info_facts_t *f, unsigned heap_free,
                                      char *buf, size_t cap, const board_info_io_t *io,
                                      void *ctx)
{
    if (io->open(ctx, false) == 0) {
        board_info_cmp_t cmp;
        board_info_cmp_begin(&cmp, io->read, ctx, heap_free);
        int rc = board_info_format(f, heap_free, buf, cap, board_info_cmp_emit, &cmp);
        bool stale = rc != 0 || board_info_cmp_end(&cmp);
        io->close(ctx);
        if (!stale) return 0;
    }
    int rc = io->open(ctx, true);
    if (rc != 0) return rc;
    rc = board_info_format(f, heap_free, buf, cap, io->emit, ctx);
    io->close(ctx);
    return rc ? rc : 1;
}
