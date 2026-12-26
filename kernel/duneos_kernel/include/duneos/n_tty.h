#pragma once

/*
 * The pure half of the terminal line discipline (ADR 087): the input queue of one terminal and
 * what is done to a byte on its way in, driven by the terminal's struct termios. No driver,
 * no RTOS, no SDK header: tests/host/test_n_tty.c compiles the shipped n_tty.c.
 *
 * Applied today: ISIG with VINTR and NOFLSH, and ICRNL. The queue is not locked; its caller
 * holds the terminal's lock around every call.
 */

#include "duneos/termios.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define N_TTY_QSIZE 256

/* Returned by n_tty_feed: a byte equal to VINTR was taken out of the stream. */
#define N_TTY_INTR 1u

typedef struct {
    uint8_t  q[N_TTY_QSIZE];
    uint16_t head;
    uint16_t len;
} n_tty_t;

void   n_tty_init(n_tty_t *q);
size_t n_tty_len(const n_tty_t *q);
size_t n_tty_room(const n_tty_t *q);

/* Takes `n` bytes from the line into the queue. `signals` says whether VINTR is looked for at
 * all (a terminal's owner at its prompt reads Ctrl-C as data); it also needs ISIG in `t`.
 * A VINTR byte never reaches the queue; without NOFLSH it drops what was queued before it.
 * A full queue drops the excess when signals are examined, so a later VINTR is still seen;
 * otherwise it stops there and *used is the number of bytes taken, the rest left for the
 * caller's own flow control. Returns N_TTY_INTR or 0. */
unsigned n_tty_feed(n_tty_t *q, const struct termios *t, bool signals,
                    const uint8_t *in, size_t n, size_t *used);

/* Moves up to `n` queued bytes, oldest first, to `out`. */
size_t n_tty_read(n_tty_t *q, uint8_t *out, size_t n);

void n_tty_flush(n_tty_t *q);
