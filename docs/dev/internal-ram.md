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

Three typed keys in `board.yaml` act on the ESP32-S3 only, and `duneos-bspgen.py` refuses them on any other target:

- `flash_mode: quad | octal`. ESP-IDF links a driver for octal Macronix flash into internal RAM on every ESP32-S3. `quad` leaves it out (`CONFIG_SPI_FLASH_SUPPORT_MXIC_OPI_CHIP` not set). Declare it only for a chip known to be quad: from the datasheet of the chip or module (an ESP32-S3FN8 and a module marked `N16R8` are quad, a module marked `N32R8V` is octal) or from its ID, read with `esptool flash-id`. `octal` keeps the driver and sets `CONFIG_ESPTOOLPY_OCT_FLASH`. With no `flash_mode` the driver stays too. A build directory made while the board declared `quad` is refused after the key is removed or changed, until its `sdkconfig` is deleted.

  An octal flash without its driver does not boot. The chip's eFuse says the flash is octal, the start-up code looks for a driver before the scheduler, finds none, prints `No detected Flash chip, please check the menuconfig to see if the chip is supported` on the ROM console and aborts, at every reset. Nothing of DuneOS runs, so a board with only a USB OTG console shows nothing at all; it is recovered by flashing a corrected kernel from the ROM download mode.
- `flash_driver: rom | idf`. `rom` runs the SPI flash driver from the chip's ROM instead of linking ESP-IDF's copy (`CONFIG_SPI_FLASH_ROM_IMPL`). It is accepted only on an `esp32s3` board with quad or dual flash, and only worth declaring once the flash chip's manufacturer ID is known to be one the ROM driver supports. Omitted means ESP-IDF's driver.
- `dcache_kb: 16 | 32 | 64`. The size of the data cache (`CONFIG_ESP32S3_DATA_CACHE_*KB`). On a board with no PSRAM the data cache serves only constant data read from flash, so 16 KiB returns 16 KiB of heap in a separate region at the price of more cache misses on that data. Omitted means ESP-IDF's default (32 KiB).

All three are per-board facts, not policies, so they live in `board.yaml` and not in `sdkconfig.defaults`; a raw `kconfig:` entry for the same symbols is refused.

## Reading the result

`python3 tools/dbt.py flash kernel --build-only` leaves `build-<board>/duneos.elf`. `.iram0.text` and `.dram0.dummy` drop together by the amount moved, and `_heap_start` moves down by the same amount. On the plain ESP32 the same IRAM-only range is the executable pool for apps, so a smaller `_iram_end` is a larger pool.

## The idle RAM of the ESP32-S3

On a board without PSRAM and with a 16 KiB or 32 KiB data cache the chip has RAM that ESP-IDF leaves almost unused: a 32 KiB bank at `0x3FCF0000`, and with a 16 KiB cache a further 16 KiB at `0x3C000000`. DuneOS uses them as follows (`heap_map.h`, chosen from the chip, `dcache_kb` and whether the board has PSRAM):

| Region | Present when | What DuneOS does with it |
| --- | --- | --- |
| 32 KiB bank, `0x3FCF0000` | data cache 16 or 32 KiB | the first row of the heap's table: served **first**, so the small permanent blocks WiFi leaves behind stay out of the main heap and its largest free block stays large |
| 16 KiB half-cache, `0x3C000000` | data cache 16 KiB (the CardPuter) | kept **out** of the allocator and used as a fixed pool of 8 chunks of 2048 B for `/tmp` files |

The 16 KiB region is read through the data cache. It can hold data that task code copies, nothing else: no stack, no DMA buffer, no interrupt data, nothing read while the flash is being written. That is why it is not a heap and has no capability: the only code that can obtain it is `/tmp`. A file takes pool chunks first, then heap chunks under the usual reserve, and gives each chunk back to where it came from; the pool adds up to 16320 B of `/tmp` capacity that costs the heap nothing.

Every boot prints one line, for example `heap map: 32 KB region 0x3fcf0000 served first, 16 KB pool 0x3c000000 16384 B`, or `heap map check failed: <reason>` when a probe allocation or the pool's read-back disagrees with what the code expects. A failed pool check leaves `/tmp` on the heap. Boards that take neither region (the T-Embed has PSRAM, so its bank is served after the main memory; the plain ESP32 and the ESP32-P4 have none) print nothing.

Consequences for free memory: the 16 KiB half-cache leaves the INTERNAL total, so `free` shows up to 16384 B less on the CardPuter; the 32 KiB bank was already counted, so on a board without PSRAM it changes the order the allocator serves and not the total. The build refuses any ESP-IDF version other than the one the region map was verified on. Light sleep would invalidate the data cache and wipe the pool: nothing enters it today, and a change that does must clear or retain the pool first.

## The heap

Every board has the same heap, DuneOS's own. On the Espressif chips it takes the place of ESP-IDF's `heap` component:

| Part | File | What it does |
| --- | --- | --- |
| One heap in one piece of memory | `lib/heap/dheap.c`, interface `duneos/dheap.h` | allocates, frees and resizes; no lock, no idea of what the memory is good for. App pools and the app arena use it directly |
| The memory of a chip | `lib/heap/dheap_regions.c`, `duneos/dheap_regions.h` | what each piece can do (bytes, DMA, code, PSRAM...), the order in which the pieces are used, one lock each |
| The table of a chip | `arch/<arch>/hal/heap_<chip>.h` | addresses, capabilities, order, and what the ROM keeps |
| ESP-IDF's side | `platform/esp_idf/heap/` | a component named `heap`, so that ESP-IDF's is not built. It answers the `heap_caps_*` functions the images link; a missing one is a link error |
| Without an SDK | `kernel/duneos_posix/src/osal_mem.c`, `arch/rp2350/kernel/heap_rp2350.c` | the kernel's own calls straight onto the regions |

- **The start-up stacks.** On the Espressif chips both cores start on stacks inside the ROM's memory. The first task gives that memory to the heap once both cores have left it (`heap_caps_enable_nonos_stack_heaps()`), and it becomes one piece with the memory below it. The RP2350's cores start on their interrupt stacks, which stay in use.
- **Not from an interrupt.** `malloc()`, `free()` and the others refuse there: they return `NULL` or do nothing, and the log names the caller.
- **Wrong frees.** An address that is not a block, a block freed already or one written past its end is refused, with a line `heap: free(0x...) refused: ..., called from ...` in the log. The heap stays whole.
- **Looking for such a bug.** `CONFIG_DUNEOS_HEAP_DEBUG=y` finds a write of one byte past a block when it is freed, and a write to freed memory when it is used again.
- **A new chip** adds its table under `arch/` and one branch in `platform/esp_idf/heap/heap_start.c`, without which the build stops; a platform without an SDK gives its `duneos_posix_heap_start()`.
