#include "duneos/dev_driver.h"
#include "duneos/driver_init.h"
#include "duneos/hal_gpio.h"
#include "duneos/gpio_ioctl.h"
#include "board_config.h"
#include "../backlight/backlight.h"
#include "gpio_v2.h"

#include <errno.h>
#include <stdint.h>

static int native_set_dir(void *ctx, unsigned line, bool output)
{
    (void)ctx;
    if (backlight_owns_pin((int)line)) return 0;
    return duneos_hal_gpio_set_dir((int)line, output ? DUNEOS_GPIO_DIR_OUTPUT
                                                     : DUNEOS_GPIO_DIR_INPUT) < 0 ? -EIO : 0;
}

static int native_set_bias(void *ctx, unsigned line, int bias)
{
    (void)ctx;
    duneos_gpio_pull_t p = bias == GPIO_V2_BIAS_UP   ? DUNEOS_GPIO_PULL_UP
                         : bias == GPIO_V2_BIAS_DOWN ? DUNEOS_GPIO_PULL_DOWN
                                                     : DUNEOS_GPIO_PULL_NONE;
    return duneos_hal_gpio_set_pull((int)line, p) < 0 ? -EIO : 0;
}

static int native_get(void *ctx, unsigned line)
{
    (void)ctx;
    int v = duneos_hal_gpio_get_level((int)line);
    return v < 0 ? -EIO : (v > 0);
}

static int native_set(void *ctx, unsigned line, int value)
{
    (void)ctx;
    if (backlight_owns_pin((int)line)) {
        backlight_lit(value != 0);
        return 0;
    }
    return duneos_hal_gpio_set_level((int)line, value) < 0 ? -EIO : 0;
}

static int native_set_edge(void *ctx, unsigned line, unsigned edges,
                           void (*isr)(void *arg), void *arg)
{
    (void)ctx;
    duneos_gpio_intr_type_t t =
        edges == (GPIO_V2_EDGE_RISING | GPIO_V2_EDGE_FALLING) ? DUNEOS_GPIO_INTR_ANYEDGE
        : edges == GPIO_V2_EDGE_RISING                        ? DUNEOS_GPIO_INTR_POSEDGE
        : edges == GPIO_V2_EDGE_FALLING                       ? DUNEOS_GPIO_INTR_NEGEDGE
                                                              : DUNEOS_GPIO_INTR_DISABLE;
    return duneos_hal_gpio_set_intr((int)line, t, isr, arg) < 0 ? -EIO : 0;
}

static const gpio_v2_chip_ops_t s_ops = {
    .set_dir  = native_set_dir,
    .set_bias = native_set_bias,
    .get      = native_get,
    .set      = native_set,
    .set_edge = native_set_edge,
};

static int gpio_ioctl_cb(duneos_devfd_t *fd, int cmd, void *arg)
{
    (void)fd;
    gpio_v2_chip_t chip = {
        .ops   = &s_ops,
        .ctx   = NULL,
        .name  = "gpiochip0",
        .lines = (unsigned)duneos_hal_gpio_count(),
    };
    int rc = gpio_v2_chip_ioctl(&chip, (unsigned)cmd, arg);
    if (rc < 0) { errno = -rc; return -1; }
    return rc;
}

static const duneos_dev_driver_t s_drv_gpio = {
    .name  = "gpiochip0",
    .ioctl = gpio_ioctl_cb,
};

void drv_gpio_register(void)
{
    duneos_dev_register(&s_drv_gpio);
}

DUNEOS_DRIVER_REGISTER(2, drv_gpio_register);
