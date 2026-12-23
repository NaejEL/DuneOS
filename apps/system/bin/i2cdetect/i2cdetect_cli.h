#pragma once

/*
 * i2cdetect's pure half: its flags and the grid, so the host suite runs the shipped code
 * (tests/host/test_i2cdetect_cli.c).
 *
 * `-y` is required: i2cdetect asks for a confirmation on a terminal, and a bin has no
 * terminal to ask on, so the question is the flag.
 */

#include <stddef.h>

#define I2CDETECT_EXIT_OK     0
#define I2CDETECT_EXIT_FAIL   1
#define I2CDETECT_EXIT_USAGE  1

#define I2CDETECT_ADDR_MIN 0x03
#define I2CDETECT_ADDR_MAX 0x77

#define I2CDETECT_USAGE "usage: i2cdetect [-y] [-l] BUS"

typedef struct {
    int yes;
    int list;
    int bus;
} i2cdetect_args_t;

/* argv[0] is "i2cdetect". Returns 0, or the offending flag character; `*why` then names the
 * other failures (a missing or bad bus, a missing -y) and is NULL for a bad flag. */
int i2cdetect_parse(int argc, char **argv, i2cdetect_args_t *a, const char **why);

/* The grid. `present(ctx, addr)` answers a probe; addresses outside 0x03..0x77 print blank.
 * `say` gets each line. */
void i2cdetect_grid(int (*present)(void *ctx, int addr), void *ctx,
                    void (*say)(const char *line, void *ctx));
