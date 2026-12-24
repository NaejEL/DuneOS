#pragma once

/*
 * The console of a transfer: the device the shell exported as TTY, in raw mode for the
 * whole transfer and given back as it was. Every read returns within 100 ms (the
 * driver's rule), so a timeout is counted in 100 ms steps.
 */

#include <termios.h>

#include "duneos/xymodem.h"

#define XYM_TTY_SETTLE_US 300000   /* the shell's last 100 ms read has ended by then */

typedef struct {
    int            fd;
    struct termios saved;
} xym_tty_t;

/* 0, -ENOTTY when no TTY is exported (a telnet session), or -errno. */
int  xym_tty_open(xym_tty_t *t, const char *device);
void xym_tty_close(xym_tty_t *t);
xym_line_t xym_tty_line(xym_tty_t *t);
