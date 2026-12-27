#pragma once

#include <stdint.h>

/*
 * Where a finished OUT transfer lies in memory, for the cache of the ESP32-P4. TinyUSB 0.20 moves
 * the pointer of an endpoint 0 transfer past its packet when it arms it, then asks for the lines
 * after that pointer: the bytes just received would be read from an old line, and the next
 * variable's line dropped. Such a transfer is one packet, in a buffer that starts on a line: it
 * begins on the line of its last byte. `ep0_end` is that pointer, `line` the length of a line.
 */
static inline const void *usb_out_start(const void *buf, const void *ep0_end, uintptr_t line)
{
    return buf && buf == ep0_end ? (const void *)(((uintptr_t)buf - 1u) & ~(line - 1u)) : buf;
}
