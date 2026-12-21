#include "i2c_recover.h"

#include <errno.h>

int i2c_recover(const i2c_recover_ops_t *o)
{
    o->sda(o->ctx, 1);
    o->scl(o->ctx, 1);
    o->delay_us(o->ctx, I2C_RECOVER_HALF_US);
    for (int clocks = 0; clocks < I2C_RECOVER_CLOCKS && !o->sda_read(o->ctx); clocks++) {
        o->scl(o->ctx, 0);
        o->delay_us(o->ctx, I2C_RECOVER_HALF_US);
        o->scl(o->ctx, 1);
        o->delay_us(o->ctx, I2C_RECOVER_HALF_US);
    }
    int stuck = !o->sda_read(o->ctx);

    o->scl(o->ctx, 0);
    o->sda(o->ctx, 0);
    o->delay_us(o->ctx, I2C_RECOVER_HALF_US);
    o->scl(o->ctx, 1);
    o->delay_us(o->ctx, I2C_RECOVER_HALF_US);
    o->sda(o->ctx, 1);
    o->delay_us(o->ctx, I2C_RECOVER_HALF_US);
    return stuck ? -EIO : 0;
}
