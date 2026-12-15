#include <errno.h>
#include <stdio.h>

#include "board_info.h"
#include "duneos/abi.h"

#define TF(b) ((b) ? "true" : "false")

static int put(char *buf, size_t cap, board_info_emit_t emit, void *ctx, int n)
{
    if (n < 0 || (size_t)n >= cap) return -EMSGSIZE;
    emit(ctx, buf, n);
    return 0;
}

static int display_block(const board_info_display_t *d, char *buf, size_t cap,
                         board_info_emit_t emit, void *ctx)
{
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
        d->width, d->height, TF(d->fb), d->spi_host, d->mosi, d->clk, d->cs,
        d->dc, d->rst, d->bl, d->freq_hz, d->rotation, d->madctl, d->swap_xy,
        d->col_offset, d->row_offset, TF(d->bus_shared));
    return put(buf, cap, emit, ctx, n);
}

int board_info_format(const board_info_facts_t *f, unsigned heap_free,
                      char *buf, size_t cap, board_info_emit_t emit, void *ctx)
{
    int rc = put(buf, cap, emit, ctx, snprintf(buf, cap,
        "board: %s\npsram: %u\nheap: %u\n", f->board, f->psram_mb, heap_free));
    if (rc) return rc;

    rc = put(buf, cap, emit, ctx, snprintf(buf, cap,
        "version: " DUNEOS_VERSION_STRING "\n"
        "sd_slot: %s\nbattery: %s\nwifi: %s\nbacklight: %s\n",
        TF(f->sd_slot), TF(f->battery), TF(f->wifi), TF(f->backlight)));
    if (rc) return rc;

    if (f->display) {
        rc = display_block(f->display, buf, cap, emit, ctx);
        if (rc) return rc;
    }
    if (f->has_i2c0)
        rc = put(buf, cap, emit, ctx, snprintf(buf, cap,
            "i2c0_scl: %d\ni2c0_sda: %d\n", f->i2c0_scl, f->i2c0_sda));
    return rc;
}
