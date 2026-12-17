#pragma once

/*
 * The pure half of the termios interface on /dev/uart* and /dev/ttyUSB0: the
 * mapping between struct termios and the HAL's line settings, and the TCGETS
 * family's ioctl dispatch over a port's stored termios. No ESP-IDF, no
 * FreeRTOS — compiled into the kernel and into tests/host/test_termios.c.
 * Every function returns 0 or a negative errno.
 */

#include "duneos/hal_uart.h"
#include "duneos/termios.h"

#include <stdbool.h>
#include <stddef.h>

/* EINVAL for CMSPAR, a speed of 0 or one with no rate, input and output speeds
 * that disagree, and anything else the line cannot express. */
int duneos_termios_to_line(const struct termios *t, duneos_hal_uart_line_t *line);

/* A raw termios for `line`: CREAD|CLOCAL, no c_iflag/c_oflag/c_lflag bits,
 * VMIN 0 and VTIME 1, the speed as a B* code or BOTHER with c_ispeed and
 * c_ospeed. */
void duneos_termios_from_line(const duneos_hal_uart_line_t *line, struct termios *t);

typedef struct {
    int  (*apply)(void *ctx, const duneos_hal_uart_line_t *line);  /* NULL: no wire */
    int  (*flush_rx)(void *ctx);                                   /* NULL: nothing */
    int  (*drain)(void *ctx);                                      /* NULL: nothing */
    bool (*arg_readable)(const void *ptr, size_t len);             /* NULL: accept */
    bool (*arg_writable)(const void *ptr, size_t len);             /* NULL: accept */
} duneos_termios_ops_t;

/* TCGETS, TCSETS, TCSETSW, TCSETSF, TCFLSH and TCSBRK over `state`, the port's
 * termios. ENOTTY for any other command. */
int duneos_termios_ioctl(struct termios *state, const duneos_termios_ops_t *ops,
                         void *ctx, int cmd, void *arg);
