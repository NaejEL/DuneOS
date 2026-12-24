#pragma once

#include <stddef.h>
#include <stdint.h>
#include <termios.h>

/*
 * The part of `stty` that needs neither the kernel nor libdune: the operands, what each
 * does to a termios, and the Linux text of one (tests/host/test_stty_cli.c).
 */

#define STTY_USAGE "usage: stty [-F DEVICE] [SPEED | raw | sane | -a]"

typedef enum { STTY_SHOW, STTY_ALL, STTY_SPEED, STTY_RAW, STTY_SANE } stty_op_t;

typedef struct {
    stty_op_t   op;
    const char *device;   /* -F, or NULL */
    uint32_t    speed;    /* STTY_SPEED: the rate in baud */
} stty_cmd_t;

/* 0, or -1 with the diagnostic (without the "stty: " prefix) in `err`. */
int  stty_parse(int argc, char **argv, stty_cmd_t *c, char *err, size_t errn);

/* 0, or -1 with `err` set (a rate the line cannot express). */
int  stty_apply(struct termios *t, const stty_cmd_t *c, char *err, size_t errn);

/* The line's rate in baud. */
uint32_t stty_rate(const struct termios *t);

/* `speed N baud; line = 0;` (all == 0) or the full -a listing. Returns the length. */
int  stty_format(const struct termios *t, int all, char *out, size_t n);
