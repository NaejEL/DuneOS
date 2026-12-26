#pragma once

/*
 * The part of gpioinfo, gpioget and gpioset that needs neither the kernel nor libdune: their
 * arguments, the requests they make and the text they print, so the host suite runs the shipped
 * code (tests/host/test_gpio_tools.c). Each command is one function.
 *
 * The syntax is libgpiod v2's. Named deviations: lines are numbers (they have no names), the
 * chip is a name, a number or a /dev path, `-c` is required, `-t0` is the only toggle period,
 * and the only long option is `--numeric` (the others are refused by name: each command must
 * fit the size its spec sets). A pin keeps its level and its pull after the command ends.
 */

#include <stdint.h>

#include <duneos/gpio_ioctl.h>

#define GPIOT_MAX_LINES 16

/* Everything the commands do outside their own memory. Handles are small ints, or -errno. */
typedef struct {
    int  (*open_chip)(void *ctx, const char *path);
    int  (*chip_info)(void *ctx, int chip, struct gpiochip_info *info);
    int  (*line_info)(void *ctx, int chip, unsigned offset, struct gpio_v2_line_info *info);
    int  (*request)(void *ctx, int chip, const uint32_t *offsets, unsigned n, uint64_t flags,
                    uint64_t values);
    int  (*get)(void *ctx, int line, uint64_t mask, uint64_t *bits);
    void (*hold)(void *ctx);                    /* returns when the command is stopped */
    void (*close)(void *ctx, int handle);
    void (*out)(void *ctx, const char *text);
    void (*err)(void *ctx, const char *text);
    void  *ctx;
} gpiot_io_t;

/* argv[0] is the command name. Return the exit status: 0, or 1 for any refusal or failure.
 * A refused line makes no request. */
int gpioinfo_main(int argc, char **argv, const gpiot_io_t *io);
int gpioget_main(int argc, char **argv, const gpiot_io_t *io);
int gpioset_main(int argc, char **argv, const gpiot_io_t *io);

/* "gpiochip0", "0" or "/dev/gpiochip0" as "/dev/gpiochipN". 0, or -EINVAL. */
int gpiot_chip_path(const char *chip, char out[24]);
