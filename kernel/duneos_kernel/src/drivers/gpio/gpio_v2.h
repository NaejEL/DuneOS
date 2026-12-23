#pragma once

/*
 * The GPIO v2 line-request engine shared by the native chip and the I2C
 * expanders. A chip driver supplies the five operations below; the engine owns
 * the ioctl protocol of /dev/gpiochipN and of the line-request fds it creates,
 * and the one edge-event ring. No ESP-IDF include: host-testable.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "duneos/dev_driver.h"

#define GPIO_V2_REQ_MAX    8    /* live requests, system-wide */
#define GPIO_V2_REQ_LINES  16   /* lines in one request */
#define GPIO_V2_EV_RING    256  /* 8 B each; with GPIO_V2_EV_PER_REQ, enough for select() latency at I2C edge rates */
#define GPIO_V2_EV_PER_REQ 64   /* undelivered events one request may hold in the ring */

#define GPIO_V2_BIAS_NONE  0
#define GPIO_V2_BIAS_UP    1
#define GPIO_V2_BIAS_DOWN  2

#define GPIO_V2_EDGE_RISING   1u
#define GPIO_V2_EDGE_FALLING  2u

/* Every operation returns 0 (or the level, for get) or -errno. A NULL set_edge
 * means the chip has no edge events. */
typedef struct {
    int (*set_dir)(void *ctx, unsigned line, bool output);
    int (*set_bias)(void *ctx, unsigned line, int bias);
    int (*get)(void *ctx, unsigned line);
    int (*set)(void *ctx, unsigned line, int value);
    /* `edges` is a GPIO_V2_EDGE_* mask, 0 disarms. `isr` runs in interrupt
     * context with `arg`; it must be passed to the interrupt source as given. */
    int (*set_edge)(void *ctx, unsigned line, unsigned edges,
                    void (*isr)(void *arg), void *arg);
} gpio_v2_chip_ops_t;

typedef struct {
    const gpio_v2_chip_ops_t *ops;
    void                     *ctx;
    const char               *name;
    unsigned                  lines;
} gpio_v2_chip_t;

/* An ioctl on a chip fd: -errno, or 0 / a non-negative result. -ENOTTY for a
 * command that is not one of the chip's. */
int gpio_v2_chip_ioctl(const gpio_v2_chip_t *chip, unsigned cmd, void *arg);

/* The driver behind a line-request fd, for the ISR's select notify. */
extern const duneos_dev_driver_t gpio_v2_line_driver;
