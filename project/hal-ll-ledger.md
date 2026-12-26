# Hardware layer ledger: what each ESP-IDF driver costs, and the order of the stages

Ledger of HAL-LL-01 ([spec](../specs/SPEC-hal-ll-01.md), [ADR 085](../docs/adr/085-hardware-layer-on-ll-headers.md)). It records, for the four bench boards, what the ESP-IDF `esp_driver_*`, `esp_hal_*` and `esp_adc` archives and each `hal_*.c` object put in the image, and orders the stages that remove them by the RAM they return, the M5Stack Core first.

Every figure is `| name | flash | DRAM | IRAM | source | date | commit |`, in bytes, with `source` either `map` (the linker map of the board's kernel, read by `python3 tools/dbt.py deps report --board <board>`) or `measured` (a run, or `size` on an object). A figure that was not taken reads `not measured`. `tools/dbt/tests/test_hal_ll_ledger.py` fails a figure with no source, date or commit.

The commit of a row is the commit the image was built from. The four boards were built from one commit on ESP-IDF 6.1.1, with either PWM backend. A figure marked `computed` is a sum of allocations read in the ESP-IDF 6.1.1 source, never a heap reading.

## Is the LEDC driver in the T-Embed and Core images?

No. The LEDC driver is not in the T-Embed and Core images, before LL-1 or after. `hal_pwm.c` is compiled for every board that declares `display.bl_pin` (`CONFIG_DUNEOS_DRV_BACKLIGHT`), and the kernel archive is linked whole, but the T-Embed's backlight is a `pulse` and the Core's a `switch`: nothing calls `duneos_hal_pwm_init`, and the link's section garbage collection drops it together with the driver. The images of the two backends are byte-identical on both boards, except the build time and the image digests. An earlier version of this ledger said the opposite, from the build files and not from a map.

## LL-1, before and after, per board

"Before" is the previous PWM backend (deleted by LL-5), "after" is the shipped image, both of commit 8e098668, 2026-12-24. IRAM, DRAM and flash are the sizes of the ELF's loaded sections; "heap start" is how far `_heap_start` moved, which is what the heap really gains (IRAM and DRAM are one memory on the ESP32-S3 and the ESP32-P4, and the linker aligns the border).

| Board | IRAM before / after | DRAM before / after | Heap start | Flash before / after | Flash change |
| --- | --- | --- | --- | --- | --- |
| CardPuter | 56576 / 56064 | 60880 / 60748 | 640 B lower | 1127930 / 1122362 | -5568 |
| T-Embed | 64256 / 64256 | 68512 / 68512 | unchanged | 1150338 / 1150338 | 0 |
| M5Stack Core | 57600 / 57600 | 54608 / 54608 | unchanged | 1034362 / 1034362 | 0 |
| Guition | 64896 / 64384 | 55618 / 55394 | 736 B lower | 951368 / 943022 | -8346 |

No board pays RAM. The boards with a PWM backlight also stop allocating the driver's context (`ledc_obj_t`, 104 B, `ledc.c:420`) and the lock beside it (84 B): 196 B of heap with the block headers, computed. The register read-back probe adds 1372 B of flash on the CardPuter and 1472 B on the Guition, and no RAM.

### AC12

| Criterion | CardPuter | Guition | State |
| --- | --- | --- | --- |
| `libesp_driver_ledc.a` in the map | 5413 B flash, 52 B DRAM, 104 B IRAM before; no member after | 6862 B flash, 52 B DRAM, 220 B IRAM before; no member after | met |
| static DRAM + IRAM lower | 644 B less in sections, 640 B more heap | 736 B less in sections, 736 B more heap | met |
| heap taken by `duneos_hal_pwm_init` not higher | 196 B before, 0 after (computed) | 196 B before, 0 after (computed) | met by the source; the board run confirms |
| median idle INTERNAL free over 3 boots | not measured | not measured | board run, `tests/board/hal-ll-pwm.yaml` |
| flash growth at most 1 KiB | 5568 B less | 8346 B less | met |

## LL-7 (GPIO), before and after, per board

"Before" is the parent commit 2ef6277d, "after" the LL-7 branch, both built on ESP-IDF 6.1.1 from clean worktrees, 2026-12-25. Bytes of the ELF's loaded sections.

| Board | IRAM before / after | DRAM data+bss before / after | Flash text+rodata before / after | Flash change | `_heap_start` (and `_iram_end` on the ESP32) |
| --- | --- | --- | --- | --- | --- |
| CardPuter | 57303 / 57223 | 61535 / 61519 | 1150562 / 1151594 | +1032 | -16 |
| T-Embed (build of 9a24c3c4) | 65483 / 65403 | 69275 / 69259 | 1176758 / 1177354 | +596 | -16 |
| M5Stack Core | 56683 / 56635 | 55079 / 55079 | 1050106 / 1052402 | +2296 | 0 (`_iram_end` -48: 48 B of IRAM remainder gained) |
| kincony-A16 (build of 9a24c3c4) | 55891 / 55843 | 53827 / 53827 | 1003606 / 1004542 | +936 | 0 (`_iram_end` -48) |
| Guition (build of 9a24c3c4) | 64742 / 64722 | 62022 / 62022 | 1014440 / 1015382 | +942 | 0 |

Static data is 16 B lower than the base on the two S3 boards (the lock and the table pointer are one 12 B object, and two read-only tables, `s_cjson_hooks` in the loader and `s_string_desc` in the USB driver, left `.data` for flash) and equal on the others. The run-time heap is unchanged by construction: the handler table is `GPIO_NUM_MAX` entries of 8 B, allocated on the first interrupt request exactly as ESP-IDF's service allocated it. The three entry points of ESP-IDF's interrupt service are wrapped onto the one table in every image. The comparison backend and the probe are in no image.

Flash grows by 0.6 to 2.3 KB, the Core most. By symbol on the Core: `config_pin` +446, `duneos_hal_gpio_release` +286, `service_ensure` +269, `rtc_deinit` +247, `isr_loop` +245, `output_enable`/`output_disable` +169/+164, the four pull helpers (`pullup_en`, `pullup_dis`, `pulldown_en`, `pulldown_dis`) +572 together, `rtcio_ll_function_select` +158, `pin_intr_enable_on_core` +153, against -108 to -297 for the ESP-IDF functions that left (`gpio_isr_loop`, `gpio_set_pull_mode`, `gpio_reset_pin`, `gpio_isr_handler_add`/`_remove`, `gpio_isr_register`, `gpio_install_isr_service`, `gpio_intr_service`: about -1800 B). The driver's `gpio.c` is still linked beside ours, for what stays on ESP-IDF's GPIO driver: `sleep_modes.c` (`gpio_pullup_en`, `gpio_hold_en` and the pull calls: it stays as long as ESP-IDF's sleep code does), `sdspi_host.c` (`gpio_config`, `gpio_set_level`, `gpio_get_level`, `gpio_intr_enable`), `spi_common.c` (`gpio_func_sel`, `gpio_iomux_*`, `gpio_matrix_*`), `i2c_common.c` and `i2c_master.c`, `rmt_tx.c`, `uart.c` and `phy_common.c` (`gpio_config`). The growth will not go away with the SPI and RMT stages alone: I2C, UART and the PHY layer are on the list too, and `sleep_modes.c` is ESP-IDF's own. Only when the last of those has left does `gpio.c` leave and the stage become a net saving. What could be cut now without weakening a check: the four pull helpers can become one routine taking the two bits, about 300 B on the ESP32 (the host tests pin the order of the pull writes, so a reordering is caught); this is not done in this stage.

## What the stages can win back on the M5Stack Core

ESP-IDF 6.1.1 costs the Core 2576 B of heap. LL-1 returns nothing there. **LL-5 (I2C), LL-6 (UART) and LL-4 (RMT) together return about 2584 B at idle, computed**, which is the whole cost with 8 B to spare, and about 3144 B while an app holds the LED bars. LL-5 and LL-6 alone return 2496 B. All three are needed to reach the figure, and the UART's part needs the console to leave ESP-IDF's driver (it can, see below).

| Stage | ESP-IDF driver today | A minimal DuneOS driver | Net gain |
| --- | --- | --- | --- |
| LL-5 I2C, one bus, two devices | 1708 | 328 | **1380** at idle |
| LL-6 UART, the console port | 1732 | 616 | **1116** at idle |
| LL-4 RMT, no strip open | 88 (a lock kept after the first close) | 0 | **88** at idle |
| LL-4 RMT, strip open | 804 | 156 | **648** while open |
| LL-2 ADC, LL-3 PCNT, LL-8 I2S | not used on the Core | - | 0 |
| LL-7 GPIO | stays while SPI, SDSPI and the display use it | - | 0 |

How the figures are made: each allocation call of the driver, followed from the HAL file; the structure sizes from the DWARF of the Core's kernel (commit 8e098668), and the I2C, UART and RMT context sizes checked against the constants in the disassembly. A block costs its size rounded up to 4 B, 12 B at least, plus a 4 B header (TLSF, no heap poisoning in this build). The idle state is the `m5stack-core-default` image: `uart_shell`, `battery_daemon` (0x75) and `bala_safe`, which reads the base's address (0x56) once and opens and closes the strip once.

What the sum cannot say: a block can take up to 12 B more when the remainder is too small to split; an interrupt vector descriptor (20 B) is counted as new for each driver though a freed one may be reused; the largest free block may grow by less than the total. The figure of the board, `MemFreeBytes` before and after each stage, replaces it.

### LL-5 I2C, block by block (Core)

| Block | Bytes | With header | Source |
| --- | --- | --- | --- |
| `i2c_master_bus_t` (636, of which 256 of command array and 252 of three static queues DuneOS never uses) + 20 transactions of 12 | 876 | 880 | `i2c_master.c:1062` |
| `i2c_bus_t` | 48 | 52 | `i2c_common.c:92` |
| bus semaphore, command semaphore | 2 x 84 | 176 | `i2c_master.c:1102-1106` |
| event queue, and its storage of 4 | 84 + 4 | 104 | `i2c_master.c:1109` |
| interrupt: handle 8, vector 20, shared descriptor 24 | 52 | 68 | `intr_alloc.c:201,670,739` |
| lock of the driver's platform, created at the first bus | 84 | 88 | `i2c_common.c:160`, `locks.c:75` |
| `hal_i2c.c`: its own mutex, its structure (128 of 144 are 16 device slots) | 84 + 144 | 236 | `hal_i2c.c` |
| each device address ever used: `i2c_master_dev_t` 32, list item 8 | 40 | 52 | `i2c_master.c:1188,1197` |
| **Total, two devices** | 1624 | **1708** | |

A DuneOS driver needs: one structure of about 48 B (port, speed, the two buffers and their positions, the address, the status; the address is an argument, so there is no device object), one mutex, one semaphore the interrupt gives, and the same shared interrupt. That is 52 + 88 + 88 + 68 = 296 B. The 28 B of driver statics leave as well.

### LL-6 UART, block by block (Core, UART0)

| Block | Bytes | With header | Source |
| --- | --- | --- | --- |
| `uart_obj_t` | 120 | 124 | `uart.c:uart_alloc_driver_obj` |
| receive staging buffer, 128 words of 4 for a 128-byte FIFO | 512 | 516 | same |
| ring buffer object, and its storage | 112 + 256 | 376 | `ringbuf.c:1537`, `hal_uart.c:18` |
| receive and transmit mutexes, FIFO, done and break semaphores | 5 x 84 | 440 | same |
| pattern-detection queue, 10 x 4, never used by DuneOS | 40 | 44 | `uart.c:739` |
| interrupt, not shared: handle 8, vector 20 | 28 | 40 | `intr_alloc.c:201,670` |
| lock of the port's context | 84 | 88 | `uart.c`, `uart_module_enable` |
| read lock of ESP-IDF's console file, created by `uart_vfs_dev_use_driver` | 84 | 88 | `uart_vfs.c` |
| `hal_uart.c`: its handle | 4 | 16 | `hal_uart.c` |
| **Total** | 1660 | **1732** | |

The write lock of ESP-IDF's console file (88 B) is in neither column: the kernel's log takes it with or without the driver.

A DuneOS driver needs: one structure of about 48 B, the 256 B receive ring filled by the interrupt straight from the FIFO, one mutex for writers, two semaphores (data received, FIFO has room), and the interrupt. That is 52 + 260 + 3 x 88 + 40 = 616 B. The ring keeps its size: what goes is the staging buffer, so receive buffering goes from 512 B (256 ring, 128 staging, 128 FIFO) to 384 B (256 ring, 128 FIFO). That is enough because every transfer protocol on the line is stop-and-wait (one XMODEM block of 133 B or one YMODEM block of 1029 B in flight, the sender silent while the receiver writes to the SD card), the reader drains the ring continuously, and a ring that fills stalls the receive events and resets the FIFO on overflow rather than losing the prompt; the flood test (more input than the ring with no reader) and the 4000-byte flood of the QEMU shell session check it.

**Can the console UART leave ESP-IDF's driver? Yes.** ESP-IDF's console file has two ways to reach the port. The default one writes the FIFO registers and needs no installed driver; only `hal_uart.c` switches it to the driver (`uart_vfs_dev_use_driver`). What LL-6 needs:

1. `hal_uart.c` no longer makes that call, so the kernel log and stdout go through the register path. It waits for room by polling, up to 11 ms for a 255 B line at 115200 baud (the FIFO holds the first 128 B), where the driver blocked. The alternative is to give `console_log.c` a sink on DuneOS's own driver.
2. Both writers share one FIFO. The register path writes one byte when it sees room for two, so DuneOS's writer keeps the same margin. Today a shell write is whole (the driver's mutex is held for the buffer) and only a log line can be cut; on the register path a log byte can also land inside a shell write. The sink of point 1 keeps both whole, so it is the better choice.
3. Nothing reads the port through ESP-IDF (`/dev/console`, `/dev/uart/0`, file descriptor 0 of a task with no shell): the register path would take bytes from DuneOS's interrupt. `select()` on those files, which needs the driver, returns an error. The passthrough must refuse a read there or serve it from DuneOS's ring.
4. The port is taken over running: no register reset, the output drained before the baud rate and clock source are set again, the interrupt mask cleared first. ESP-IDF's driver makes the same exception for the console port.
5. The panic text and the ROM's `printf` write the registers themselves and do not change.

It does not remove the archive: ESP-IDF's console component links `uart_vfs.c`, whose `select` and terminal functions call `uart.c`. Most of the 361 B of statics and part of the 14810 B of flash stay. Only a kernel with `CONFIG_ESP_CONSOLE_NONE` drops them, and it loses the panic text on the port: not proposed.

### LL-6 UART, result of the build (2026-12-25)

Kernel image and static sections, `hal_uart.c` on `uart_ll` against the same tree built with `DUNEOS_HAL_UART_BACKEND=idf` (ESP-IDF 6.1.1, no warning in either build). Heap is not in this table: the computed 1116 B at idle on the Core waits for the board.

| Board | image, bytes | `.dram0.data` + `.bss` | `.iram0.text` |
| --- | --- | --- | --- |
| M5Stack Core | -18784 | 0 | 0 |
| KinCony A16 | -18688 | -8 | 0 |
| CardPuter | -19648 | -336 | 0 |
| T-Embed | -19600 | -320 | 0 |
| Guition | -18384 | -600 | -264 |

The static RAM of the Core does not move because ESP-IDF's console file still links `uart.c` (point above).

### LL-4 RMT, block by block (Core, one strip open)

| Block | Bytes | With header | Source |
| --- | --- | --- | --- |
| `rmt_tx_channel_t` 124 + one transaction 28 | 152 | 156 | `rmt_tx.c:rmt_new_tx_channel` |
| three queues, each with a storage of 4 | 3 x 88 | 312 | `rmt_tx.c:rmt_tx_create_trans_queue` |
| `rmt_group_t` | 96 | 100 | `rmt_common.c:32` |
| interrupt: handle 8, vector 20, shared descriptor 24, group name 5 | 57 | 84 | `intr_alloc.c` |
| encoder 44, its overflow buffer of one symbol | 48 | 64 | `rmt_encoder_simple.c:195,207` |
| lock of the driver's platform, kept after the close | 84 | 88 | `rmt_common.c:30` |
| **Total** | 701 | **804** | |

A DuneOS driver needs one semaphore and the shared interrupt (88 + 68 = 156 B); its position in the frame fits in the static table `hal_ledstrip.c` already has. That table grows by about as much (4 slots of about 24 B) as the 89 B of driver statics that leave. Everything but the vector descriptor goes back at the close. `hal_ir.c` uses the same channels and moves in the same stage, on the CardPuter and the T-Embed.

### LL-2 ADC, result of the build (2026-12-26)

CardPuter against the previous driver: kernel image 1201184 to 1199232 B (-1952), `.dram0.bss` -32 B, IRAM equal. Heap about -200 B, computed. The T-Embed links none of it. With the `/sys/bus/iio` attributes the image is 1200432 B, static RAM unchanged.

## Order of the later stages, by RAM returned (Core first)

1. LL-5 I2C (1380 B), LL-6 UART (1116 B), then LL-4 RMT (88 B at idle, 648 B while a strip is open). The three wait for OSAL-05 stage D.
2. LL-2 ADC and LL-3 PCNT return RAM on the CardPuter and the T-Embed only; they may start before OSAL-05 is finished.
3. LL-7 GPIO is required (owner, 2026-12-25): the ESP-IDF driver takes FreeRTOS spinlocks. It returns no RAM until SPI, SDSPI and the display have left ESP-IDF too; LL-8 I2S last.

## Figures: CardPuter (ESP32-S3)

Static bytes of each archive and of each `hal_*.c` object in the shipped image (PWM on `ledc_ll`), read from the linker map by `python3 tools/dbt.py deps report --board <board>`; the same for the three other boards below. A row of zeros is an archive or object that puts no byte in that image.

| Name | flash | DRAM | IRAM | source | date | commit |
| --- | --- | --- | --- | --- | --- | --- |
| `libesp_adc.a` | 3984 | 18 | 0 | map | 2026-12-24 | 8e098668 |
| `libesp_driver_dma.a` | 7361 | 12 | 780 | map | 2026-12-24 | 8e098668 |
| `libesp_driver_gpio.a` | 8815 | 36 | 333 | map | 2026-12-24 | 8e098668 |
| `libesp_driver_i2c.a` | 13149 | 28 | 0 | map | 2026-12-24 | 8e098668 |
| `libesp_driver_i2s.a` | 10850 | 24 | 0 | map | 2026-12-24 | 8e098668 |
| `libesp_driver_ledc.a` | 0 | 0 | 0 | map | 2026-12-24 | 8e098668 |
| `libesp_driver_rmt.a` | 10568 | 89 | 0 | map | 2026-12-24 | 8e098668 |
| `libesp_driver_sdspi.a` | 4752 | 17 | 0 | map | 2026-12-24 | 8e098668 |
| `libesp_driver_spi.a` | 14469 | 159 | 0 | map | 2026-12-24 | 8e098668 |
| `libesp_driver_uart.a` | 12896 | 333 | 0 | map | 2026-12-24 | 8e098668 |
| `libesp_driver_usb_serial_jtag.a` | 2009 | 73 | 118 | map | 2026-12-24 | 8e098668 |
| `libesp_hal_ana_conv.a` | 3608 | 9 | 0 | map | 2026-12-24 | 8e098668 |
| `libesp_hal_clock.a` | 489 | 0 | 0 | map | 2026-12-24 | 8e098668 |
| `libesp_hal_dma.a` | 1997 | 12 | 281 | map | 2026-12-24 | 8e098668 |
| `libesp_hal_gpio.a` | 2314 | 0 | 0 | map | 2026-12-24 | 8e098668 |
| `libesp_hal_gpspi.a` | 3905 | 0 | 0 | map | 2026-12-24 | 8e098668 |
| `libesp_hal_i2c.a` | 1503 | 0 | 0 | map | 2026-12-24 | 8e098668 |
| `libesp_hal_i2s.a` | 2335 | 0 | 0 | map | 2026-12-24 | 8e098668 |
| `libesp_hal_ledc.a` | 36 | 0 | 0 | map | 2026-12-24 | 8e098668 |
| `libesp_hal_mspi.a` | 628 | 36 | 5361 | map | 2026-12-24 | 8e098668 |
| `libesp_hal_pmu.a` | 309 | 0 | 0 | map | 2026-12-24 | 8e098668 |
| `libesp_hal_rmt.a` | 449 | 0 | 0 | map | 2026-12-24 | 8e098668 |
| `libesp_hal_security.a` | 2243 | 0 | 0 | map | 2026-12-24 | 8e098668 |
| `libesp_hal_systimer.a` | 0 | 29 | 704 | map | 2026-12-24 | 8e098668 |
| `libesp_hal_uart.a` | 1130 | 0 | 0 | map | 2026-12-24 | 8e098668 |
| `libesp_hal_usb.a` | 547 | 0 | 0 | map | 2026-12-24 | 8e098668 |
| `hal_adc` | 328 | 0 | 0 | map | 2026-12-24 | 8e098668 |
| `hal_flash` | 136 | 0 | 0 | map | 2026-12-24 | 8e098668 |
| `hal_gpio` | 577 | 1 | 0 | map | 2026-12-24 | 8e098668 |
| `hal_heap_map` | 1448 | 9 | 0 | map | 2026-12-24 | 8e098668 |
| `hal_i2c` | 751 | 0 | 0 | map | 2026-12-24 | 8e098668 |
| `hal_i2s` | 1511 | 22 | 0 | map | 2026-12-24 | 8e098668 |
| `hal_ir` | 766 | 28 | 0 | map | 2026-12-24 | 8e098668 |
| `hal_ledstrip` | 892 | 80 | 0 | map | 2026-12-24 | 8e098668 |
| `hal_logic` | 589 | 12 | 0 | map | 2026-12-24 | 8e098668 |
| `hal_lwip_dhcps` | 1458 | 136 | 0 | map | 2026-12-24 | 8e098668 |
| `hal_lwip_glue` | 5 | 0 | 0 | map | 2026-12-24 | 8e098668 |
| `hal_pwm` | 1253 | 7 | 0 | map | 2026-12-24 | 8e098668 |
| `hal_random` | 15 | 0 | 0 | map | 2026-12-24 | 8e098668 |
| `hal_spi` | 405 | 0 | 0 | map | 2026-12-24 | 8e098668 |
| `hal_time` | 29 | 0 | 0 | map | 2026-12-24 | 8e098668 |
| `hal_uart` | 587 | 0 | 0 | map | 2026-12-24 | 8e098668 |
| `hal_wifi` | 3087 | 28 | 0 | map | 2026-12-24 | 8e098668 |

### Figures: CardPuter and Guition, the previous PWM backend (built before LL-5 deleted it)

| Name | flash | DRAM | IRAM | source | date | commit |
| --- | --- | --- | --- | --- | --- | --- |
| `libesp_driver_ledc.a, CardPuter` | 5413 | 52 | 104 | map | 2026-12-24 | 8e098668 |
| `libesp_hal_ledc.a, CardPuter` | 58 | 24 | 367 | map | 2026-12-24 | 8e098668 |
| `hal_pwm_idf, CardPuter` | 147 | 1 | 0 | map | 2026-12-24 | 8e098668 |
| `libesp_driver_ledc.a, Guition` | 6862 | 52 | 220 | map | 2026-12-24 | 8e098668 |
| `libesp_hal_ledc.a, Guition` | 54 | 0 | 368 | map | 2026-12-24 | 8e098668 |
| `hal_pwm_idf, Guition` | 166 | 1 | 0 | map | 2026-12-24 | 8e098668 |

## Figures: T-Embed (ESP32-S3)

| Name | flash | DRAM | IRAM | source | date | commit |
| --- | --- | --- | --- | --- | --- | --- |
| `libesp_adc.a` | 0 | 0 | 0 | map | 2026-12-24 | 8e098668 |
| `libesp_driver_dma.a` | 7487 | 12 | 901 | map | 2026-12-24 | 8e098668 |
| `libesp_driver_gpio.a` | 9699 | 36 | 333 | map | 2026-12-24 | 8e098668 |
| `libesp_driver_i2c.a` | 12821 | 28 | 0 | map | 2026-12-24 | 8e098668 |
| `libesp_driver_i2s.a` | 10946 | 24 | 0 | map | 2026-12-24 | 8e098668 |
| `libesp_driver_ledc.a` | 0 | 0 | 0 | map | 2026-12-24 | 8e098668 |
| `libesp_driver_pcnt.a` | 6046 | 12 | 275 | map | 2026-12-24 | 8e098668 |
| `libesp_driver_rmt.a` | 15524 | 89 | 1046 | map | 2026-12-24 | 8e098668 |
| `libesp_driver_sdspi.a` | 4748 | 17 | 0 | map | 2026-12-24 | 8e098668 |
| `libesp_driver_spi.a` | 14638 | 224 | 0 | map | 2026-12-24 | 8e098668 |
| `libesp_driver_uart.a` | 12888 | 333 | 0 | map | 2026-12-24 | 8e098668 |
| `libesp_driver_usb_serial_jtag.a` | 2009 | 73 | 118 | map | 2026-12-24 | 8e098668 |
| `libesp_hal_ana_conv.a` | 527 | 9 | 0 | map | 2026-12-24 | 8e098668 |
| `libesp_hal_clock.a` | 489 | 0 | 0 | map | 2026-12-24 | 8e098668 |
| `libesp_hal_dma.a` | 1997 | 12 | 281 | map | 2026-12-24 | 8e098668 |
| `libesp_hal_gpio.a` | 2306 | 0 | 0 | map | 2026-12-24 | 8e098668 |
| `libesp_hal_gpspi.a` | 3885 | 0 | 0 | map | 2026-12-24 | 8e098668 |
| `libesp_hal_i2c.a` | 1543 | 0 | 0 | map | 2026-12-24 | 8e098668 |
| `libesp_hal_i2s.a` | 2331 | 0 | 0 | map | 2026-12-24 | 8e098668 |
| `libesp_hal_ledc.a` | 0 | 0 | 0 | map | 2026-12-24 | 8e098668 |
| `libesp_hal_mspi.a` | 628 | 36 | 5361 | map | 2026-12-24 | 8e098668 |
| `libesp_hal_pcnt.a` | 110 | 0 | 0 | map | 2026-12-24 | 8e098668 |
| `libesp_hal_pmu.a` | 309 | 0 | 0 | map | 2026-12-24 | 8e098668 |
| `libesp_hal_rmt.a` | 593 | 0 | 0 | map | 2026-12-24 | 8e098668 |
| `libesp_hal_security.a` | 2243 | 0 | 0 | map | 2026-12-24 | 8e098668 |
| `libesp_hal_systimer.a` | 0 | 29 | 704 | map | 2026-12-24 | 8e098668 |
| `libesp_hal_uart.a` | 1082 | 0 | 0 | map | 2026-12-24 | 8e098668 |
| `libesp_hal_usb.a` | 527 | 0 | 0 | map | 2026-12-24 | 8e098668 |
| `hal_adc` | 0 | 0 | 0 | map | 2026-12-24 | 8e098668 |
| `hal_encoder` | 659 | 0 | 77 | map | 2026-12-24 | 8e098668 |
| `hal_flash` | 136 | 0 | 0 | map | 2026-12-24 | 8e098668 |
| `hal_gpio` | 587 | 1 | 0 | map | 2026-12-24 | 8e098668 |
| `hal_heap_map` | 1436 | 9 | 0 | map | 2026-12-24 | 8e098668 |
| `hal_i2c` | 751 | 0 | 0 | map | 2026-12-24 | 8e098668 |
| `hal_i2s` | 1511 | 22 | 0 | map | 2026-12-24 | 8e098668 |
| `hal_ir` | 1889 | 624 | 0 | map | 2026-12-24 | 8e098668 |
| `hal_ledstrip` | 892 | 80 | 0 | map | 2026-12-24 | 8e098668 |
| `hal_logic` | 0 | 0 | 0 | map | 2026-12-24 | 8e098668 |
| `hal_lwip_dhcps` | 1458 | 136 | 0 | map | 2026-12-24 | 8e098668 |
| `hal_lwip_glue` | 5 | 0 | 0 | map | 2026-12-24 | 8e098668 |
| `hal_pwm` | 0 | 0 | 0 | map | 2026-12-24 | 8e098668 |
| `hal_random` | 15 | 0 | 0 | map | 2026-12-24 | 8e098668 |
| `hal_spi` | 405 | 0 | 0 | map | 2026-12-24 | 8e098668 |
| `hal_time` | 29 | 0 | 0 | map | 2026-12-24 | 8e098668 |
| `hal_uart` | 568 | 0 | 0 | map | 2026-12-24 | 8e098668 |
| `hal_wifi` | 3087 | 28 | 0 | map | 2026-12-24 | 8e098668 |

## Figures: M5Stack Core (ESP32)

| Name | flash | DRAM | IRAM | source | date | commit |
| --- | --- | --- | --- | --- | --- | --- |
| `libesp_adc.a` | 0 | 0 | 0 | map | 2026-12-24 | 8e098668 |
| `libesp_driver_dma.a` | 0 | 0 | 0 | map | 2026-12-24 | 8e098668 |
| `libesp_driver_gpio.a` | 7632 | 36 | 409 | map | 2026-12-24 | 8e098668 |
| `libesp_driver_i2c.a` | 12042 | 28 | 0 | map | 2026-12-24 | 8e098668 |
| `libesp_driver_i2s.a` | 0 | 0 | 0 | map | 2026-12-24 | 8e098668 |
| `libesp_driver_ledc.a` | 0 | 0 | 0 | map | 2026-12-24 | 8e098668 |
| `libesp_driver_rmt.a` | 7471 | 89 | 0 | map | 2026-12-24 | 8e098668 |
| `libesp_driver_sdspi.a` | 4764 | 17 | 0 | map | 2026-12-24 | 8e098668 |
| `libesp_driver_spi.a` | 13121 | 196 | 0 | map | 2026-12-24 | 8e098668 |
| `libesp_driver_uart.a` | 14810 | 361 | 0 | map | 2026-12-24 | 8e098668 |
| `libesp_driver_usb_serial_jtag.a` | 0 | 0 | 0 | map | 2026-12-24 | 8e098668 |
| `libesp_hal_ana_conv.a` | 0 | 0 | 0 | map | 2026-12-24 | 8e098668 |
| `libesp_hal_clock.a` | 665 | 0 | 0 | map | 2026-12-24 | 8e098668 |
| `libesp_hal_dma.a` | 0 | 0 | 0 | map | 2026-12-24 | 8e098668 |
| `libesp_hal_gpio.a` | 2083 | 40 | 0 | map | 2026-12-24 | 8e098668 |
| `libesp_hal_gpspi.a` | 3282 | 0 | 0 | map | 2026-12-24 | 8e098668 |
| `libesp_hal_i2c.a` | 1068 | 0 | 0 | map | 2026-12-24 | 8e098668 |
| `libesp_hal_i2s.a` | 0 | 0 | 0 | map | 2026-12-24 | 8e098668 |
| `libesp_hal_ledc.a` | 0 | 0 | 0 | map | 2026-12-24 | 8e098668 |
| `libesp_hal_mspi.a` | 508 | 36 | 2349 | map | 2026-12-24 | 8e098668 |
| `libesp_hal_pmu.a` | 188 | 0 | 0 | map | 2026-12-24 | 8e098668 |
| `libesp_hal_rmt.a` | 379 | 0 | 0 | map | 2026-12-24 | 8e098668 |
| `libesp_hal_security.a` | 1061 | 0 | 0 | map | 2026-12-24 | 8e098668 |
| `libesp_hal_systimer.a` | 0 | 0 | 0 | map | 2026-12-24 | 8e098668 |
| `libesp_hal_uart.a` | 1694 | 0 | 0 | map | 2026-12-24 | 8e098668 |
| `libesp_hal_usb.a` | 0 | 0 | 0 | map | 2026-12-24 | 8e098668 |
| `libesp_hal_wdt.a` | 0 | 0 | 1534 | map | 2026-12-24 | 8e098668 |
| `hal_adc` | 0 | 0 | 0 | map | 2026-12-24 | 8e098668 |
| `hal_exec_ram` | 66 | 0 | 0 | map | 2026-12-24 | 8e098668 |
| `hal_flash` | 136 | 0 | 0 | map | 2026-12-24 | 8e098668 |
| `hal_gpio` | 455 | 1 | 0 | map | 2026-12-24 | 8e098668 |
| `hal_heap_map` | 20 | 0 | 0 | map | 2026-12-24 | 8e098668 |
| `hal_i2c` | 751 | 0 | 0 | map | 2026-12-24 | 8e098668 |
| `hal_i2s` | 0 | 0 | 0 | map | 2026-12-24 | 8e098668 |
| `hal_ir` | 0 | 0 | 0 | map | 2026-12-24 | 8e098668 |
| `hal_ledstrip` | 906 | 80 | 0 | map | 2026-12-24 | 8e098668 |
| `hal_logic` | 0 | 0 | 0 | map | 2026-12-24 | 8e098668 |
| `hal_lwip_dhcps` | 1454 | 136 | 0 | map | 2026-12-24 | 8e098668 |
| `hal_lwip_glue` | 5 | 0 | 0 | map | 2026-12-24 | 8e098668 |
| `hal_pwm` | 0 | 0 | 0 | map | 2026-12-24 | 8e098668 |
| `hal_random` | 15 | 0 | 0 | map | 2026-12-24 | 8e098668 |
| `hal_spi` | 405 | 0 | 0 | map | 2026-12-24 | 8e098668 |
| `hal_time` | 29 | 0 | 0 | map | 2026-12-24 | 8e098668 |
| `hal_uart` | 568 | 0 | 0 | map | 2026-12-24 | 8e098668 |
| `hal_wifi` | 2941 | 28 | 0 | map | 2026-12-24 | 8e098668 |

## Figures: Guition (ESP32-P4)

| Name | flash | DRAM | IRAM | source | date | commit |
| --- | --- | --- | --- | --- | --- | --- |
| `libesp_adc.a` | 0 | 0 | 0 | map | 2026-12-24 | 8e098668 |
| `libesp_driver_dma.a` | 19414 | 48 | 2972 | map | 2026-12-24 | 8e098668 |
| `libesp_driver_gpio.a` | 12672 | 36 | 316 | map | 2026-12-24 | 8e098668 |
| `libesp_driver_i2c.a` | 16215 | 40 | 0 | map | 2026-12-24 | 8e098668 |
| `libesp_driver_i2s.a` | 15514 | 48 | 0 | map | 2026-12-24 | 8e098668 |
| `libesp_driver_ledc.a` | 0 | 0 | 0 | map | 2026-12-24 | 8e098668 |
| `libesp_driver_ppa.a` | 13833 | 52 | 0 | map | 2026-12-24 | 8e098668 |
| `libesp_driver_rmt.a` | 0 | 0 | 0 | map | 2026-12-24 | 8e098668 |
| `libesp_driver_sd_intf.a` | 858 | 0 | 0 | map | 2026-12-24 | 8e098668 |
| `libesp_driver_sdmmc.a` | 19264 | 20 | 0 | map | 2026-12-24 | 8e098668 |
| `libesp_driver_sdspi.a` | 0 | 0 | 0 | map | 2026-12-24 | 8e098668 |
| `libesp_driver_spi.a` | 0 | 0 | 0 | map | 2026-12-24 | 8e098668 |
| `libesp_driver_uart.a` | 18878 | 617 | 0 | map | 2026-12-24 | 8e098668 |
| `libesp_driver_usb_serial_jtag.a` | 4666 | 73 | 88 | map | 2026-12-24 | 8e098668 |
| `libesp_hal_ana_conv.a` | 0 | 0 | 0 | map | 2026-12-24 | 8e098668 |
| `libesp_hal_clock.a` | 768 | 0 | 84 | map | 2026-12-24 | 8e098668 |
| `libesp_hal_dma.a` | 4854 | 24 | 938 | map | 2026-12-24 | 8e098668 |
| `libesp_hal_gpio.a` | 1711 | 0 | 0 | map | 2026-12-24 | 8e098668 |
| `libesp_hal_gpspi.a` | 0 | 0 | 0 | map | 2026-12-24 | 8e098668 |
| `libesp_hal_i2c.a` | 1076 | 0 | 0 | map | 2026-12-24 | 8e098668 |
| `libesp_hal_i2s.a` | 3234 | 0 | 0 | map | 2026-12-24 | 8e098668 |
| `libesp_hal_lcd.a` | 2685 | 0 | 0 | map | 2026-12-24 | 8e098668 |
| `libesp_hal_ledc.a` | 36 | 0 | 0 | map | 2026-12-24 | 8e098668 |
| `libesp_hal_mspi.a` | 720 | 36 | 4726 | map | 2026-12-24 | 8e098668 |
| `libesp_hal_pmu.a` | 428 | 0 | 150 | map | 2026-12-24 | 8e098668 |
| `libesp_hal_ppa.a` | 18 | 0 | 0 | map | 2026-12-24 | 8e098668 |
| `libesp_hal_regi2c.a` | 0 | 0 | 770 | map | 2026-12-24 | 8e098668 |
| `libesp_hal_rmt.a` | 0 | 0 | 0 | map | 2026-12-24 | 8e098668 |
| `libesp_hal_sd.a` | 218 | 0 | 0 | map | 2026-12-24 | 8e098668 |
| `libesp_hal_security.a` | 0 | 0 | 0 | map | 2026-12-24 | 8e098668 |
| `libesp_hal_systimer.a` | 0 | 0 | 34 | map | 2026-12-24 | 8e098668 |
| `libesp_hal_uart.a` | 1554 | 0 | 0 | map | 2026-12-24 | 8e098668 |
| `libesp_hal_usb.a` | 0 | 0 | 0 | map | 2026-12-24 | 8e098668 |
| `libesp_hal_wdt.a` | 0 | 0 | 294 | map | 2026-12-24 | 8e098668 |
| `hal_adc` | 0 | 0 | 0 | map | 2026-12-24 | 8e098668 |
| `hal_companion_hosted` | 378 | 0 | 0 | map | 2026-12-24 | 8e098668 |
| `hal_dsi_display` | 1936 | 48 | 0 | map | 2026-12-24 | 8e098668 |
| `hal_flash` | 192 | 0 | 0 | map | 2026-12-24 | 8e098668 |
| `hal_gpio` | 530 | 1 | 0 | map | 2026-12-24 | 8e098668 |
| `hal_heap_map` | 12 | 0 | 0 | map | 2026-12-24 | 8e098668 |
| `hal_i2c` | 834 | 0 | 0 | map | 2026-12-24 | 8e098668 |
| `hal_i2s` | 2354 | 28 | 0 | map | 2026-12-24 | 8e098668 |
| `hal_ir` | 0 | 0 | 0 | map | 2026-12-24 | 8e098668 |
| `hal_ledstrip` | 0 | 0 | 0 | map | 2026-12-24 | 8e098668 |
| `hal_logic` | 0 | 0 | 0 | map | 2026-12-24 | 8e098668 |
| `hal_lwip_dhcps` | 1874 | 136 | 0 | map | 2026-12-24 | 8e098668 |
| `hal_lwip_glue` | 2 | 0 | 0 | map | 2026-12-24 | 8e098668 |
| `hal_pwm` | 1451 | 7 | 0 | map | 2026-12-24 | 8e098668 |
| `hal_random` | 14 | 0 | 0 | map | 2026-12-24 | 8e098668 |
| `hal_spi` | 0 | 0 | 0 | map | 2026-12-24 | 8e098668 |
| `hal_time` | 18 | 0 | 0 | map | 2026-12-24 | 8e098668 |
| `hal_uart` | 640 | 0 | 0 | map | 2026-12-24 | 8e098668 |
| `hal_wifi` | 0 | 0 | 0 | map | 2026-12-24 | 8e098668 |
| `hal_wifi_hosted` | 2998 | 25 | 0 | map | 2026-12-24 | 8e098668 |

## Run-time heap of each ESP-IDF driver, per board

No board was read. The PWM, UART, I2C and RMT rows are `computed` as in the Core section above, with the structure sizes of each board's own kernel and the block headers included; the other rows need a board.

Procedure, the same for every slot: with two images of the same tree (the driver in, then the stage that removes it), boot, wait 8 s, run `cat /proc/meminfo` and read `MemFreeBytes` (INTERNAL heap) over three boots; the heap a driver takes at boot is the median difference. For a driver initialised only when a node is opened, read `MemFreeBytes` before the open, with the node open, and after the close (open it from an app that declares the node's permission bit). `tests/board/hal-ll-pwm.yaml` takes the three boot readings.

| Driver | Taken | CardPuter | T-Embed | M5Stack Core | Guition |
| --- | --- | --- | --- | --- | --- |
| LEDC (PWM), before LL-1 | at boot | computed: 196, 0 after LL-1 | not initialised (pulse backlight) | not initialised (switch backlight) | computed: 196, 0 after LL-1 |
| UART | at boot, or at the open of a shared port | computed: 1644 while `/dev/uart1` is open | computed: 1732 (UART0) | computed: 1732 (UART0) | computed: 1732 (UART0) + 1644 (UART1) |
| I2C | at boot, then 52 per device address used | computed: 1476 + 52 each | computed: 1476 + 52 each | computed: 1604 + 52 each | computed: 1480 + 52 each |
| RMT, one LED strip | while the strip is open; 88 stay after the first close | computed: 772 | computed: 772 | computed: 804 | not used |
| RMT, infrared and sub-GHz | while the node is open | not measured | not measured | not used | not used |
| SPI and SDSPI | at boot | measured with the static gain: 3388 B more free at the prompt without them | not measured | not measured | not on SPI |
| I2S | while `/dev/dsp` is open | not measured | not measured | not used | not measured |
| ADC | at boot | not measured | not used | not used | not used |
| PCNT | at boot | not used | not measured | not used | not used |

A port that is not the console does not create the read lock of ESP-IDF's console file, hence 1644 and not 1732.

## What only a board can fill

| Figure | How |
| --- | --- |
| Idle INTERNAL free of the CardPuter and the Guition, before and after LL-1 | `tests/board/hal-ll-pwm.yaml`, 3 boots per backend (`MemFreeBytes`) |
| Register read-back and pad sample of the two backends | `tests/board/hal-ll-pwm-probe.yaml` on the two probe kernels |
| Core, heap of each later stage | `MemFreeBytes` before and after the stage |

The T-Embed and the Core need no board run for LL-1: their images did not change. To rebuild a comparison image: `DUNEOS_HAL_I2C_BACKEND=idf` or `DUNEOS_HAL_PWM_PROBE=1` in front of `python3 tools/dbt.py flash kernel --build-only`; each build reads the two variables again, so one build directory serves all of them.

## LL-5 I2C: figures after (2026-12-25, branch of commit da0a4461)

The shipped kernels of the M5Stack Core and the CardPuter build with no warning, and so do the comparison builds (`DUNEOS_HAL_I2C_BACKEND=idf` with the probe, and the probe alone) on the Core. `esp_driver_i2c` contributes no member to any map: its archive (`libesp_driver_i2c.a`, 13149 B on the Core, 12821 B on the CardPuter, 12042 B on the T-Embed, 16215 B on the Guition, figures above) leaves the image, as do `libesp_hal_i2c.a` before (1503 B on the Core, 1543 B on the CardPuter) and the old `hal_i2c`. Flash after: Core 5247 B (`libesp_hal_i2c.a` 24 + `hal_i2c` 5223) against 15403 B before, 10156 B less; CardPuter 5188 B (24 + 5164) against 15115 B, 9927 B less. The engine is larger than the old 751 B wrapper because it carries the transfer state machine, the bus clear and the pad routing the driver carried. DRAM and IRAM: nothing static (the driver's 28 B of DRAM leaves). The heap figure stays the computed one (1708 B for the driver and its 16-slot table with two devices, about 296 B for the handle, mutex, semaphore and the interrupt), net 1412 B at idle on the Core; only a board run proves it (the row of `project/roadmap/board-runs-pending.md`). Not measured here: the T-Embed and Guition images (the gates built them; sizes not read), the heap on any board, the latency and CPU of a transfer on bala.

| Name | flash | DRAM | IRAM | source | date | commit |
| --- | --- | --- | --- | --- | --- | --- |
| `libesp_hal_i2c.a, Core, after` | 24 | 0 | 0 | map | 2026-12-25 | da0a4461 |
| `hal_i2c, Core, after` | 5223 | 0 | 0 | map | 2026-12-25 | da0a4461 |
| `libesp_hal_i2c.a, CardPuter, after` | 24 | 0 | 0 | map | 2026-12-25 | da0a4461 |
| `hal_i2c, CardPuter, after` | 5164 | 0 | 0 | map | 2026-12-25 | da0a4461 |

## SPI and SD card: figures after (2026-12-26, against commit 3f659dc6)

`esp_driver_spi`, `esp_driver_sdspi` and `sdmmc` give no code and no data to the CardPuter, T-Embed and Core images: the linker still opens `spi_common.c` for one name of `spi_flash`, then drops every section of it. No symbol of `spi_bus_*`, `spi_device_*`, `sdspi_*` or `sdmmc_*` is in the ELFs.

| Board | IRAM before / after | DRAM before / after | Heap start | Flash sections before / after | Image before / after |
| --- | --- | --- | --- | --- | --- |
| CardPuter | 57856 / 56832 | 61643 / 61355 | 1312 B lower | 1120318 / 1071086 | 1200256 / 1149808 |
| T-Embed | 66048 / 64768 | 69423 / 69067 | 1632 B lower | 1146834 / 1097838 | 1236064 / 1185648 |
| M5Stack Core | 57720 / 56020 | 55599 / 55231 | 368 B lower | 1029366 / 979598 | 1106208 / 1054496 |

| Name | flash | DRAM | IRAM | source | date | commit |
| --- | --- | --- | --- | --- | --- | --- |
| `libesp_driver_spi.a, CardPuter, before` | 14409 | 159 | 0 | map | 2026-12-26 | 3f659dc6 |
| `libesp_driver_sdspi.a, CardPuter, before` | 4752 | 17 | 0 | map | 2026-12-26 | 3f659dc6 |
| `libesp_hal_gpspi.a, CardPuter, before` | 3897 | 0 | 0 | map | 2026-12-26 | 3f659dc6 |
| `libesp_hal_gpspi.a, CardPuter, after` | 132 | 0 | 0 | map | 2026-12-26 | 0fe78d7a |
| `hal_spi, CardPuter, after` | 6245 | 12 | 0 | map | 2026-12-26 | 0fe78d7a |
| `libesp_driver_spi.a, T-Embed, before` | 14630 | 224 | 0 | map | 2026-12-26 | 3f659dc6 |
| `hal_spi, T-Embed, after` | 6249 | 12 | 0 | map | 2026-12-26 | 0fe78d7a |
| `libesp_driver_spi.a, Core, before` | 13125 | 196 | 0 | map | 2026-12-26 | 3f659dc6 |
| `hal_spi, Core, after` | 5453 | 13 | 0 | map | 2026-12-26 | 0fe78d7a |

On the Core the IRAM is not heap: its 1700 B are free IRAM. Heap, from the structures: a bus 108 B, a device 20 B, an open card 168 B, beside a mutex, a semaphore and an interrupt per bus, and on the S3 ESP-IDF's records of two GDMA channels. The bounce buffer, 512 B, only once a buffer the DMA does not reach has been used.

Speed, the same bench (`DUNEOS_IO_BENCH=1`) on the same CardPuter and card, 20 MHz for the card and 40 MHz for the panel's bus:

| Bench | ESP-IDF's drivers (3f659dc6) | ours (24a74818) |
| --- | --- | --- |
| card, 4096 B reads in a row | 670 KB/s, mean 5967 us, worst 8488 | 939 KB/s, 4258, 5999 |
| card, 512 B scattered | 201 KB/s, mean 2481 us, worst 2854 | 298 KB/s, 1673, 1881 |
| a frame of 64800 B, 4096 B at a time | 14455 us, 57 % of core 0 left | 13697 us, 85 % |
| the same, 640 B at a time | 18657 us, 56 % | 15923 us, 64 % |
| the same, 32 B at a time | 128425 us, 0 % | 44837 us, 0 % |
| `cp` of 1456128 B on the card | 44.7 s | 34.2 s |
| `cat` of it to `/dev/null` | 24.6 s | 13.7 s |
| free heap at the prompt (`MemFreeBytes`) | 159716 | 163104 |

The same on the M5Stack Core (59.6 GB card and 320x240 panel on one bus, commit c4cd8fa1):

| Bench | ESP-IDF's drivers (3f659dc6) | ours |
| --- | --- | --- |
| card, 4096 B reads in a row | 1032 KB/s, mean 3875 us, worst 4087 | 1393 KB/s, 2870, 3312 |
| card, 512 B scattered | 444 KB/s, mean 1125 us, worst 1295 | 876 KB/s, 570, 753 |
| a frame of 153600 B, 4096 B at a time | 32900 us, 0 % of core 0 left | 32482 us, 92 % |
| the same, 640 B at a time | 39255 us, 0 % | 38509 us, 68 % |
| the same, 32 B at a time | 198054 us, 0 % | 111636 us, 0 % |

One rule of the ESP32 comes from that board: a DMA channel selected while the controller sends from its own buffer fails every receive after it, until the DMA is reset. The channel is therefore selected for DMA transfers only.

### What the hardware can do and we do not use yet

Nothing here is built. The sizes are estimates in lines of C, tests not counted. "Room" is about our contracts, `hal_spi.h` and `sd_card.h`.

| SPI: the hardware can | ESP-IDF's driver | ours | to add | Room |
| --- | --- | --- | --- | --- |
| dual and quad data on both controllers of the ESP32, octal on SPI2 of the S3 | yes | one line each way | 150 | **no**: the bus has three pins, and `transfer` has no line count and no command, address or dummy phase. A second transfer call with those fields, and the extra pins in the bus configuration, whose zero would mean GPIO0 |
| command, address and dummy phases, half duplex | yes | no, the caller sends them as data | 80 | **no**, the same call |
| 3 wires (one data line both ways), LSB first, chip select active high | yes | no | 40 | yes: the 3 spare bytes of the device configuration become flags, zero meaning today's behaviour |
| chip select driven by the controller, with setup and hold clocks | yes | a GPIO, set by the bus owner | 60 | yes, the same bytes. A GPIO has no limit on the number of devices (3 on the ESP32, 6 on the S3's SPI2) and lets one select span several transfers |
| several transfers in flight, a callback at the end | yes, a queue per device | one at a time, the caller sleeps | 120 | **no**: a start and a wait call. The display would gain the most, by drawing while a frame leaves |
| descriptor chains the DMA follows with register changes between them (S3, SPI2) | yes, segmented transfers | no | 150 | with the queue |
| 80 MHz | yes, for transmit | yes, for transmit. A read stops at what the ESP32's pins allow | 0 | yes |
| reads at 40 MHz and more with a slow device | dummy clocks in half duplex, `input_delay_ns` | the ESP32's own delay only | 40 | the delay fits in the spare bytes, the dummy clocks need the new call |
| a DMA buffer in PSRAM (S3) | yes | copied through 512 B of internal memory | 80 | yes, nothing to change above |
| slave mode | yes, another driver | no | 350 | **no**, and it is to be another header: a slave waits, it does not own a bus |
| SPI1, shared with the flash | yes, with the flash driver's locks | refused | - | not wanted: every fetch from flash waits behind it |

| SD card: the hardware can | ESP-IDF's driver | ours | to add | Room |
| --- | --- | --- | --- | --- |
| 25 MHz in SPI mode, 50 MHz after CMD6 | 20 MHz by default, 40 MHz after CMD6 | the same rates. CMD6 is written and tested on the simulator, no board asks for more than 20 MHz | 0, a rate per board to try | yes |
| SD bus, 1 and 4 bits (ESP32, S3, P4) | yes | ESP-IDF's, Guition only | 700 for the controller, 150 in `sd_card.c` | **partly**: a 128-bit answer (CID, CSD) has no field, the card has no relative address, the host has no call for the bus width |
| UHS-I, SDR50 to SDR104, at 1.8 V (P4) | yes | no | 300 | **no**: the host needs calls for the voltage and for the choice of the sampling point |
| DDR50 | yes | no | 40 once UHS is there | no, the same calls |
| eMMC, 8 bits | yes | no | 250 | **no**: another identification and an 8-bit width; reading and writing are the same commands |
| SDIO (a radio on the SD bus) | yes | no | 400 | **no**, and it is to be another file: CMD52 and CMD53 on the same host |
| the card's own erase of a range before a long write (ACMD23) | no | no | 20 | yes |
| cards above 2 TB (SDUC) | no | no | 30 | the sector number is 64 bits in the calls, 32 in a command: one more command |

What ours does and ESP-IDF's did not: every wait has a bound and gives the CPU back, a cut command is recovered without the card being taken out, a failed read or write says which command and why, and a bus shared by a display and a card has one owner with a time limit.

### What is still ESP-IDF's, and what removes it

This stage is not the end: each line below is temporary.

| Still ESP-IDF's | Where | What removes it |
| --- | --- | --- |
| `esp_intr_alloc` | `ll_intr_alloc` in `ll_idf.h` | an interrupt allocator of our own |
| the clock-gate lock, the clock tree, the pad reservation | `ll_idf.h` | our own, once the last ESP-IDF driver and the WiFi PHY no longer take theirs |
| the claim of a GDMA channel (`gdma_new_ahb_channel`) | `ll_gdma_claim` and `ll_gdma_free` in `ll_idf.h`: a direction in, a channel number out | a GDMA allocator of our own behind the same two calls, with I2S on the registers and the WiFi crypto taking its channels from it |
| `spi_master` on the C3 and the P4 | `hal_spi_idf.c` | their GDMA, and the P4's cache write-back, in `ll_spi_xfer.h` |
| the SDMMC controller, ESP-IDF's card protocol and the LDO on the Guition | `sd_slot_sdmmc.c` | a `duneos_sd_host_t` for the controller, the identification of a card in SD mode in `sd_card.c`, a driver of the LDO |
| FatFS's port (`ff_diskio_*`, its locks) | `vfs_fat.c` | FatFS of our own in `third_party/` |
