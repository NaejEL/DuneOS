#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/*
 * hal_usj.h — the chip's USB Serial/JTAG port as bytes (arch/xtensa_esp32s3/hal/hal_usj.c). The
 * port enumerates and carries JTAG with no help; this is its serial half, once the kernel's
 * console or the shell of USB mode B needs it.
 */

/* Interrupt, receive ring and locks. 0, also when it is open already; -ENOMEM, -ENOSPC. */
int  duneos_hal_usj_open(void);
bool duneos_hal_usj_is_open(void);

/* The bytes received so far, at most n. Never waits. */
int  duneos_hal_usj_take(void *buf, size_t n);
bool duneos_hal_usj_readable(void);

/*
 * One line of the log or one write of a shell, never cut by another, each '\n' sent as "\r\n".
 * n, with the bytes dropped that no host reads: a wait ends 50 ms after the last byte a host took,
 * and the following writes do not wait until it reads again. -EIO when another writer holds the
 * port for a second, -ENODEV before the open.
 */
int  duneos_hal_usj_write(const void *buf, size_t n);

/* The same for a port nobody opened: byte by byte, for the few lines of a start. The host is given
 * the same 50 ms once. */
void duneos_hal_usj_write_closed(const void *buf, size_t n);
