#ifndef DUNEOS_EXEC_PSRAM_H
#define DUNEOS_EXEC_PSRAM_H

/*
 * PSRAM-EXEC-01: the address and size arithmetic behind running app code from
 * PSRAM on the ESP32-S3. Pure, so the host suite compiles the shipped source.
 *
 * The S3 has one MMU linear space for both cache buses: a page reached on the
 * data bus at 0x3C000000 + x is reached on the instruction bus at
 * 0x42000000 + x (ESP-IDF soc/esp32s3/include/soc/ext_mem_defs.h, the
 * _Static_assert on the shared linear address). The PSRAM heap is mapped on the
 * data bus only, so the executable view of a heap block is that block's address
 * moved by the fixed offset below.
 */

#include <stddef.h>
#include <stdint.h>

#define EXEC_PSRAM_DBUS_LOW   0x3C000000u
#define EXEC_PSRAM_DBUS_HIGH  0x3E000000u
#define EXEC_PSRAM_IBUS_LOW   0x42000000u

/* Larger than any S3 cache line (16/32/64 B), so one figure serves the
 * instruction and the data cache: a block aligned and sized to it never shares
 * a line with a neighbouring allocation. */
#define EXEC_PSRAM_LINE       64u

/* 0 and *ibus set, or -EINVAL when [dbus, dbus + len) is not wholly inside the
 * data-bus external-memory window or len is 0. */
int exec_psram_ibus_addr(uint32_t dbus, size_t len, uint32_t *ibus);

/* Rounds size up to EXEC_PSRAM_LINE. -EINVAL for 0, -EOVERFLOW when the rounding
 * would wrap. */
int exec_psram_round_size(size_t size, size_t *rounded);

#endif
