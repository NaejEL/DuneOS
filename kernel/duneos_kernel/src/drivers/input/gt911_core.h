#pragma once

/*
 * GT911 bring-up and one service pass, over an ops table (ADR 073).
 *
 * Pure: the driver supplies the bus, the pins, the clock and the logger, and
 * tests/host supplies stubs, so the reset sequence, the dual-address probe and
 * the rule "the only register written is the buffer status" run as shipped.
 */

#include <stdbool.h>
#include <stdint.h>

#include "gt911_frame.h"

#define GT911_ADDR_A  0x5D
#define GT911_ADDR_B  0x14

#define GT911_REG_PRODUCT  0x8140

typedef struct {
    uint8_t  addr;       /* declared 7-bit address */
    int      rst_pin;    /* < 0: not driven */
    int      int_pin;    /* < 0: poll */
    uint16_t poll_ms;
    uint16_t raw_w;      /* 0: read the range from the controller */
    uint16_t raw_h;
} gt911_cfg_t;

typedef struct {
    uint8_t  addr;       /* the one that answered */
    char     product[5];
    uint16_t fw;
    uint16_t raw_w;
    uint16_t raw_h;
    bool     int_mode;
    bool     reset_driven;
} gt911_info_t;

typedef struct {
    int  (*i2c_read)(void *ctx, uint8_t addr, uint16_t reg, uint8_t *buf, uint16_t len);
    int  (*i2c_write)(void *ctx, uint8_t addr, uint16_t reg, const uint8_t *buf, uint16_t len);
    int  (*gpio_drive)(void *ctx, int pin, int level);
    int  (*gpio_release)(void *ctx, int pin);
    void (*delay_ms)(void *ctx, uint32_t ms);
    /* Arms the INT edge or the poll loop. Called only after a probe succeeded. */
    int  (*start)(void *ctx, const gt911_info_t *info);
    void (*push)(void *ctx, const input_event_t *ev);
    void (*log)(void *ctx, bool warn, const char *msg);
} gt911_ops_t;

/* 0 once the controller answered and `start` armed it, else -ENODEV or
 * -EINVAL after exactly one warning, with nothing armed. */
int gt911_bringup(const gt911_ops_t *ops, void *ctx, const gt911_cfg_t *cfg,
                  gt911_info_t *info);

/* Reads the pending frame, pushes its events, clears the buffer status.
 * 0 on success (including "nothing pending"), -EIO on a bus error. */
int gt911_service(const gt911_ops_t *ops, void *ctx, uint8_t addr,
                  gt911_track_t *st, const gt911_xform_t *xf);

#define GT911_BACKOFF_MIN_MS 50u
#define GT911_BACKOFF_MAX_MS 1000u

/* The delay before the next retry after a bus error: 0 (no error yet) gives the
 * minimum, then it doubles up to the maximum, so a dead bus is never spun on. */
uint32_t gt911_backoff_next(uint32_t cur_ms);
