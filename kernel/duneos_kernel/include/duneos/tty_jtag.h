#pragma once

/*
 * The USB Serial/JTAG port as the terminal of a shell (ADR 087). The port has no termios of its
 * own: the one kept here is stored and reported, with no effect on the wire. ESP-IDF's console
 * file keeps serving every call until a shell claims the port; once it has, the platform's
 * passthrough sends the reads, ioctls and waits on that port's handles here. Each function
 * returns a count or a negative errno, -ENXIO meaning "not yours: use the file".
 */

#include <stddef.h>
#include <stdint.h>

int duneos_tty_jtag_ioctl(int cmd, void *arg);

/* A read waits for a byte and ends with -EINTR when a stop is asked (a console read has always
 * blocked), or with a byte, or -EIO for a job. */
int duneos_tty_jtag_read(void *buf, size_t n);

/* select() on the port: 1 a byte is there, 0 timed out. */
int duneos_tty_jtag_wait(uint32_t ms);
