# Internal RAM on the ESP32-S3

On an ESP32-S3 the instruction RAM and the data RAM are the same SRAM. With the 16 KiB instruction cache the first 16 KiB of IRAM is IRAM only; everything above it is shared with data, and the linker takes the same span away from the data side (`.dram0.dummy` in the map). Each byte of code placed in IRAM past that point is one byte less for the heap. Moving code to flash gives the bytes back: `_heap_start` moves down by the amount moved, and the heap grows by it.

Code that has to run while the flash cache is off (during a flash write) must stay in IRAM. Everything else can run from flash.

## What DuneOS moves out of IRAM

`sdkconfig.defaults` carries these options for every ESP-IDF board:

| Option | What it moves | Why it is safe |
| --- | --- | --- |
| `CONFIG_RINGBUF_PLACE_ISR_FUNCTIONS_INTO_FLASH` | the ring buffer's interrupt-side functions | no interrupt registered with `ESP_INTR_FLAG_IRAM` sends to a ring buffer |
| `CONFIG_I2C_MASTER_ISR_HANDLER_IN_IRAM=n` | the I2C master interrupt handler | the I2C driver asks for an IRAM interrupt only when `CONFIG_I2C_ISR_IRAM_SAFE` is set, which it is not |
| `CONFIG_GDMA_ISR_HANDLER_IN_IRAM=n` (and `CONFIG_SPI_SLAVE_ISR_IN_IRAM=n`) | the GDMA interrupt handler | a GDMA channel gets an IRAM interrupt only when its driver is built cache-safe (SPI master, I2S, RMT transmit: none is); the unused SPI slave option would select it back on |
| `CONFIG_LIBC_LOCKS_PLACE_IN_IRAM=n` | the libc lock functions | no IRAM interrupt takes a libc lock; the LEDC fade interrupt does not |

Consequence: none of these functions can run during a flash write or from an interrupt handler kept in IRAM. A handler that calls them would crash only while a flash write is in progress. `tools/dbt/tests/test_ram04_iram.py` fails when a function marked `IRAM_ATTR` in the kernel, the arch code or the platform code calls any of them, and `tools/dbt/tests/test_ram02_static_ram.py` fails when anything registers an IRAM interrupt or an IRAM function reaches the heap.

## Per-board keys

Two typed keys in `board.yaml` act on the ESP32-S3 only, and `duneos-bspgen.py` refuses them on any other target:

- `flash_driver: rom | idf`. `rom` runs the SPI flash driver from the chip's ROM instead of linking ESP-IDF's copy (`CONFIG_SPI_FLASH_ROM_IMPL`). It is accepted only on an `esp32s3` board with quad or dual flash, and only worth declaring once the flash chip's manufacturer ID is known to be one the ROM driver supports. Omitted means ESP-IDF's driver.
- `dcache_kb: 16 | 32 | 64`. The size of the data cache (`CONFIG_ESP32S3_DATA_CACHE_*KB`). On a board with no PSRAM the data cache serves only constant data read from flash, so 16 KiB returns 16 KiB of heap in a separate region at the price of more cache misses on that data. Omitted means ESP-IDF's default (32 KiB).

Both are per-board measurements, not policies, so they live in `board.yaml` and not in `sdkconfig.defaults`; a raw `kconfig:` entry for the same symbols is refused.

## Reading the result

`python3 tools/dbt.py flash kernel --build-only` leaves `build-<board>/duneos.elf`. `.iram0.text` and `.dram0.dummy` drop together by the amount moved, and `_heap_start` moves down by the same amount. On the plain ESP32 the same IRAM-only range is the executable pool for apps, so a smaller `_iram_end` is a larger pool.
