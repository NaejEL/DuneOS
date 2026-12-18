#pragma once

#include "duneos/gpio_ioctl.h"

#include <errno.h>

/*
 * GPIOCHIP_SET_VALUES / GPIOCHIP_GET_VALUES: the validation and the per-line
 * loop of the bulk ioctl, with the line access injected so the shipped logic
 * runs on the host (tests/host/test_gpio_bulk.c). Header-only: no ESP-IDF, no
 * FreeRTOS.
 *
 * Return 0, or -errno: -EINVAL for a request no chip could serve (no line, more
 * lines than gpio_bulk_t carries), -EIO when a line access failed. Lines are
 * touched in array order; a failure stops at that line and leaves the earlier
 * ones applied, as a run of single-line ioctls would.
 */

typedef int (*gpio_bulk_set_fn)(int line, int value, void *ctx);
typedef int (*gpio_bulk_get_fn)(int line, void *ctx);

static inline int gpio_bulk_valid(const gpio_bulk_t *req)
{
    return req && req->count > 0 && req->count <= GPIO_BULK_MAX;
}

static inline int gpio_bulk_set(const gpio_bulk_t *req, gpio_bulk_set_fn set, void *ctx)
{
    if (!gpio_bulk_valid(req))
        return -EINVAL;
    for (unsigned i = 0; i < req->count; i++) {
        if (set(req->lines[i], (int)((req->values >> i) & 1u), ctx) < 0)
            return -EIO;
    }
    return 0;
}

static inline int gpio_bulk_get(gpio_bulk_t *req, gpio_bulk_get_fn get, void *ctx)
{
    if (!gpio_bulk_valid(req))
        return -EINVAL;
    uint32_t values = 0;
    for (unsigned i = 0; i < req->count; i++) {
        int level = get(req->lines[i], ctx);
        if (level < 0)
            return -EIO;
        values |= (uint32_t)(level != 0) << i;
    }
    req->values = values;
    return 0;
}
