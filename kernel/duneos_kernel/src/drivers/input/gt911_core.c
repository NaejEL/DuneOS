#include "gt911_core.h"

#include <errno.h>
#include <stdio.h>
#include <string.h>

#define RESET_LOW_MS    10
#define RESET_HOLD_MS   10
#define RESET_SETTLE_MS 60

static void address_select(const gt911_ops_t *ops, void *ctx, const gt911_cfg_t *cfg)
{
    /* INT's level while RST rises picks the address: low 0x5D, high 0x14. */
    int int_level = cfg->addr == GT911_ADDR_B ? 1 : 0;
    if (cfg->int_pin >= 0)
        ops->gpio_drive(ctx, cfg->int_pin, int_level);
    ops->gpio_drive(ctx, cfg->rst_pin, 0);
    ops->delay_ms(ctx, RESET_LOW_MS);
    ops->gpio_drive(ctx, cfg->rst_pin, 1);
    ops->delay_ms(ctx, RESET_HOLD_MS);
    if (cfg->int_pin >= 0)
        ops->gpio_release(ctx, cfg->int_pin);
    ops->delay_ms(ctx, RESET_SETTLE_MS);
}

static int read_identity(const gt911_ops_t *ops, void *ctx, uint8_t addr, gt911_info_t *info)
{
    uint8_t b[10];
    if (ops->i2c_read(ctx, addr, GT911_REG_PRODUCT, b, sizeof(b)) != 0)
        return -ENODEV;
    if (b[0] != '9' || b[1] != '1' || b[2] != '1')
        return -ENODEV;
    memcpy(info->product, b, 4);
    info->product[4] = '\0';
    info->fw    = (uint16_t)(b[4] | (b[5] << 8));
    info->raw_w = (uint16_t)(b[6] | (b[7] << 8));
    info->raw_h = (uint16_t)(b[8] | (b[9] << 8));
    info->addr  = addr;
    return 0;
}

int gt911_bringup(const gt911_ops_t *ops, void *ctx, const gt911_cfg_t *cfg,
                  gt911_info_t *info)
{
    char msg[128];
    memset(info, 0, sizeof(*info));

    info->reset_driven = cfg->rst_pin >= 0;
    if (info->reset_driven)
        address_select(ops, ctx, cfg);

    uint8_t other = cfg->addr == GT911_ADDR_A ? GT911_ADDR_B : GT911_ADDR_A;
    if (read_identity(ops, ctx, cfg->addr, info) != 0 &&
        read_identity(ops, ctx, other, info) != 0) {
        snprintf(msg, sizeof(msg),
                 "GT911: no answer at 0x%02x or 0x%02x (rst=%d int=%d), touch off",
                 cfg->addr, other, cfg->rst_pin, cfg->int_pin);
        ops->log(ctx, true, msg);
        return -ENODEV;
    }

    if (cfg->raw_w) info->raw_w = cfg->raw_w;
    if (cfg->raw_h) info->raw_h = cfg->raw_h;
    if (info->raw_w == 0 || info->raw_h == 0) {
        snprintf(msg, sizeof(msg),
                 "GT911 at 0x%02x reports an empty range, declare touch.x_max and y_max",
                 info->addr);
        ops->log(ctx, true, msg);
        return -EINVAL;
    }

    info->int_mode = cfg->int_pin >= 0;

    uint8_t zero = 0;
    ops->i2c_write(ctx, info->addr, GT911_REG_STATUS, &zero, 1);

    if (ops->start(ctx, info) != 0) {
        snprintf(msg, sizeof(msg), "GT911 at 0x%02x answered but could not be armed",
                 info->addr);
        ops->log(ctx, true, msg);
        return -ENODEV;
    }

    snprintf(msg, sizeof(msg),
             "GT911 addr=0x%02x id=%s fw=0x%04x range=%ux%u mode=%s reset=%s",
             info->addr, info->product, info->fw, info->raw_w, info->raw_h,
             info->int_mode ? "int" : "poll", info->reset_driven ? "driven" : "not driven");
    ops->log(ctx, false, msg);
    return 0;
}

int gt911_service(const gt911_ops_t *ops, void *ctx, uint8_t addr,
                  gt911_track_t *st, const gt911_xform_t *xf)
{
    uint8_t buf[GT911_READ_MAX];
    if (ops->i2c_read(ctx, addr, GT911_REG_STATUS, buf, GT911_READ_FIRST) != 0)
        return -EIO;

    size_t have = GT911_READ_FIRST;
    size_t need = gt911_frame_bytes(buf[0]);
    if ((buf[0] & 0x80) && need > have) {
        if (ops->i2c_read(ctx, addr, GT911_REG_STATUS, buf, (uint16_t)need) != 0)
            return -EIO;
        have = need;
    }

    input_event_t ev[GT911_FRAME_EVENTS];
    bool clear;
    int n = gt911_frame_decode(st, xf, buf, have, ev, &clear);
    for (int i = 0; i < n; i++)
        ops->push(ctx, &ev[i]);

    if (clear) {
        uint8_t zero = 0;
        if (ops->i2c_write(ctx, addr, GT911_REG_STATUS, &zero, 1) != 0)
            return -EIO;
    }
    return 0;
}

uint32_t gt911_backoff_next(uint32_t cur_ms)
{
    if (cur_ms < GT911_BACKOFF_MIN_MS)
        return GT911_BACKOFF_MIN_MS;
    cur_ms *= 2;
    return cur_ms > GT911_BACKOFF_MAX_MS ? GT911_BACKOFF_MAX_MS : cur_ms;
}
