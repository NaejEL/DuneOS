#include "duneos/st7789_seq.h"

#include <errno.h>

#define RET_IF(e) do { int r_ = (e); if (r_) return r_; } while (0)

static int cmd_params(const st7789_io_t *io, void *ctx, uint8_t c,
                      const uint8_t *p, size_t n, unsigned delay_ms)
{
    RET_IF(io->cmd(ctx, c));
    if (n) RET_IF(io->data(ctx, p, n));
    if (delay_ms) RET_IF(io->delay_ms(ctx, delay_ms));
    return 0;
}

int st7789_seq_init(const st7789_io_t *io, void *ctx, uint8_t madctl)
{
    if (!io || !io->cmd || !io->data || !io->delay_ms) return -EINVAL;

    /* MADCTL, COLMOD, RAMCTRL: the order of ESP-IDF's own st7789 panel driver.
     * RAMCTRL {0x00,0xF0} is the register's reset value; sending it pins the
     * panel to its default data-transfer mode. Not const: a DMA transport
     * needs the parameters on the stack, not in flash. */
    uint8_t params[] = { madctl, 0x55, 0x00, 0xF0 };
    static const struct { uint8_t cmd, n, delay_ms; } steps[] = {
        { ST7789_SWRESET, 0, 120 },
        { ST7789_SLPOUT,  0, 120 },
        { ST7789_MADCTL,  1, 0 },
        { ST7789_COLMOD,  1, 0 },
        { ST7789_RAMCTRL, 2, 0 },
        { ST7789_INVON,   0, 0 },
        { ST7789_NORON,   0, 10 },
        { ST7789_DISPON,  0, 10 },
    };
    const uint8_t *p = params;
    for (unsigned i = 0; i < sizeof(steps) / sizeof(steps[0]); i++) {
        RET_IF(cmd_params(io, ctx, steps[i].cmd, p, steps[i].n, steps[i].delay_ms));
        p += steps[i].n;
    }
    return 0;
}

int st7789_seq_invert(const st7789_io_t *io, void *ctx, int on)
{
    if (!io || !io->cmd) return -EINVAL;
    return cmd_params(io, ctx, on ? ST7789_INVON : ST7789_INVOFF, NULL, 0, 0);
}

int st7789_seq_sleep_in(const st7789_io_t *io, void *ctx)
{
    if (!io || !io->cmd || !io->delay_ms) return -EINVAL;
    return cmd_params(io, ctx, ST7789_SLPIN, NULL, 0, 5);
}

int st7789_seq_sleep_out(const st7789_io_t *io, void *ctx)
{
    if (!io || !io->cmd || !io->delay_ms) return -EINVAL;
    return cmd_params(io, ctx, ST7789_SLPOUT, NULL, 0, 120);
}

int st7789_seq_window(const st7789_io_t *io, void *ctx, const st7789_geom_t *g,
                      uint16_t x, uint16_t y, uint16_t w, uint16_t h)
{
    if (!io || !io->cmd || !io->data || !g || !w || !h) return -EINVAL;

    /* With MV set, CASET addresses the controller's row space and RASET its
     * column space, so the portrait offsets cross over. */
    uint16_t cs, rs;
    if (g->swap_xy) {
        cs = (uint16_t)(x + g->row_offset);
        rs = (uint16_t)(y + g->col_offset);
    } else {
        cs = (uint16_t)(x + g->col_offset);
        rs = (uint16_t)(y + g->row_offset);
    }

    uint16_t ce = (uint16_t)(cs + w - 1), re = (uint16_t)(rs + h - 1);

    uint8_t buf[4];
    buf[0] = (uint8_t)(cs >> 8); buf[1] = (uint8_t)(cs & 0xFF);
    buf[2] = (uint8_t)(ce >> 8); buf[3] = (uint8_t)(ce & 0xFF);
    RET_IF(cmd_params(io, ctx, ST7789_CASET, buf, sizeof buf, 0));

    buf[0] = (uint8_t)(rs >> 8); buf[1] = (uint8_t)(rs & 0xFF);
    buf[2] = (uint8_t)(re >> 8); buf[3] = (uint8_t)(re & 0xFF);
    RET_IF(cmd_params(io, ctx, ST7789_RASET, buf, sizeof buf, 0));

    return cmd_params(io, ctx, ST7789_RAMWR, NULL, 0, 0);
}

void st7789_swap565(uint16_t *dst, const uint16_t *src, size_t n)
{
    for (size_t i = 0; i < n; i++) {
        uint16_t p = src[i];
        dst[i] = (uint16_t)((p << 8) | (p >> 8));
    }
}
