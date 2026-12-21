#pragma once

/*
 * Bus recovery for a slave that holds SDA low: up to nine clocks on SCL until it lets go, then a
 * STOP. The pins are driven through ops, so the sequence is the same on the target and on the host.
 * The requested delay is at most 9 * 10 us of clock plus a 15 us STOP at 100 kHz.
 */

#define I2C_RECOVER_CLOCKS  9
#define I2C_RECOVER_HALF_US 5u

typedef struct {
    void *ctx;
    void (*scl)(void *ctx, int level);       /* 1 releases the line, 0 pulls it low */
    void (*sda)(void *ctx, int level);
    int  (*sda_read)(void *ctx);
    void (*delay_us)(void *ctx, unsigned us);
} i2c_recover_ops_t;

/* 0 when SDA is free after the sequence, -EIO when the slave still holds it (the STOP is tried anyway). */
int i2c_recover(const i2c_recover_ops_t *ops);
