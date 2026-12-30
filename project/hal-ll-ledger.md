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
| UART | at boot, or at the open of a shared port | computed: 1644 while `/dev/ttyS1` is open | computed: 1732 (UART0) | computed: 1732 (UART0) | computed: 1732 (UART0) + 1644 (UART1) |
| I2C | at boot, then 52 per device address used | computed: 1476 + 52 each | computed: 1476 + 52 each | computed: 1604 + 52 each | computed: 1480 + 52 each |
| RMT, one LED strip | while the strip is open; 88 stay after the first close | computed: 772 | computed: 772 | computed: 804 | not used |
| RMT, infrared and sub-GHz | while the node is open | not measured | not measured | not used | not used |
| SPI and SDSPI | at boot | measured with the static gain: 3388 B more free at the prompt without them | not measured | not measured | not on SPI |
| I2S | while `/dev/dsp` is open | measured: 2712 mono, 4632 stereo; 2096 and 4012 after | measured: 2116 mono after | not used | measured: 2696 mono; 2260 after |
| ADC | at boot | not measured | not used | not used | not used |
| PCNT | at boot | not used | not measured | not used | not used |

A port that is not the console does not create the read lock of ESP-IDF's console file, hence 1644 and not 1732.

## PCNT, RMT, DMA and I2S, before and after, per board

"Before" is the branch at 22385af3 with ESP-IDF's drivers (the comparison backends), "after" the shipped image at e08f7847, both on ESP-IDF 6.1.1, 2026-12-27. Bytes of the ELF's loaded sections; the kernel image is `duneos.bin`.

| Board | IRAM | DRAM data+bss | Flash text+rodata | Kernel image | `_heap_start` |
| --- | --- | --- | --- | --- | --- |
| CardPuter | 57671 / 56415 (-1256) | 61643 / 61263 (-380) | 1120574 / 1084354 (-36220) | 1200256 / 1162448 (-37808) | -1664 |
| T-Embed | 65851 / 63095 (-2756) | 69423 / 68539 (-884) | 1147090 / 1100214 (-46876) | 1236064 / 1186096 (-49968) | -3696 |
| M5Stack Core | 57719 / 57719 (+0) | 55599 / 55455 (-144) | 1029622 / 1022142 (-7480) | 1106208 / 1098640 (-7568) | -144 |
| Guition | 64698 / 62636 (-2062) | 61862 / 61538 (-324) | 990690 / 957346 (-33344) | 1069584 / 1033888 (-35696) | -2336 |

The four drivers of ESP-IDF have no member left in any of these maps, but for `dma2d.c` and `dw_gdma.c` of `esp_driver_dma` on the ESP32-P4, which are the display's.

### What the boards showed (2026-12-27, headless, no sound)

| Check | CardPuter | T-Embed | M5Stack Core | Guition |
| --- | --- | --- | --- | --- |
| Registers against ESP-IDF's driver | PCNT and I2S equal; RMT equal but for one bit of `tx_lim`, below | not compared, same chip | RMT equal | I2S equal but for the 44.1 kHz divider, closer here (0.64 ppm against 0.84) |
| Encoder: 200 detents each way, 500 to 20 us an edge | exact | exact | - | - |
| Encoder: 50 detents with the interrupts held off | 50 (2) | 50 | - | - |
| Strip: one frame, best to worst | 357 to 457 us (385 to 595), wire 330 | 571 to 711 us, wire 540 | 426 to 565 us (470 to 885), wire 388 | - |
| Infrared, heard on its own pad | 899 runs, none wrong; 190 carrier cycles of 190 | the same, and 7 runs of 7 through the air | - | - |
| Playback, 8000 to 48000 Hz | 5 rates exact | 5 rates exact | - | 5 rates exact (up to 0.8 % slow in this measure) |
| Recording, 16000 and 48000 Hz | - | - | - | exact |
| Drain of 62.5 ms of sound | 149 ms (239) | 149 ms | - | 149 ms (223) |

ESP-IDF's figure is in brackets. The bit of `tx_lim` (0x00200000, seen on the carrier step) is `loop_stop_en`: it stops a hardware loop, which neither driver counts.

## Interrupt lines, clock gates and pads

CardPuter, shipped image, against the same tree before it (e08f7847): IRAM -944 B, static RAM -48 B, flash -7956 B, the heap starts 1072 B lower; an interrupt holds 24 B of heap for 40. ESP-IDF's `intr_alloc.c`, `periph_ctrl.c` and `io_mux.c` and its whole GPIO driver are out of the image.

### What the boards showed (2026-12-27, headless, commit 8a1f07d3; ESP-IDF's owners in brackets)

| Check | M5Stack Core | Guition | CardPuter (commit d387eb704, ours only) |
| --- | --- | --- | --- |
| 1000 alarms, from the alarm to the handler | 2.3 us, 2.55 at worst (1.95, 3.55) | 1.4 us, 6.4 at worst (1.25, 6.8) | 2.0 us, 2.25 at worst |
| Two handlers on one line | every alarm of both | the same | the same |
| Off and on from the other core | the neighbour loses nothing | the same | the same |
| Freed from the other core, the handler half way: 20 times | none ran after it, 403 us at most for a handler of 400 (502 to 557: a task has to run there) | none, 404 us (442) | none, 407 us |
| 200 reads of 4 KB, the flash cache off | 1617 alarms in 161.8 ms, longest gap 108 us for a period of 100 (118) | 1171 in 117.2 ms, 108 us (107) | 1177 in 117.8 ms, 110 us |
| Internal RAM for one line | 24 B, kept for the next user of the line (40) | the same | the same; the first pass kept 1076 B in all where the others kept 48, the second none: not explained, the probe now counts each step |
| Clock and reset registers, at the start and with the radio on | the same with both owners | the same at both moments | the same at both moments; not compared with ESP-IDF's |
| Shipped services after it | smoke 3 of 3, SD copy, WiFi | smoke 3 of 3, the display, WiFi through the companion | pending |

The first line is what the change costs: 0.35 us an interrupt on the ESP32, 56 cycles at 160 MHz, and 0.15 us on the ESP32-P4. It is one call level more between the vector and the handler, on Xtensa a register window with it, and the mark that says the line is running. With that mark a handler is freed from the other core with no task there, and nobody may skip it, even on a line with one handler. After this measure the mark went from six memory barriers to three and the code from 38 to 32 instructions; not measured again. The mark costs nothing once the dispatcher is DuneOS's own: the scheduler's (ADR 089) already goes through one C function for each line, which can write it.

### The ESP32-P4's display, both backends (2026-12-27, Guition, headless, commit db270f6a, ESP-IDF's supply driver in both)

| Check | Ours | ESP-IDF |
| --- | --- | --- |
| Registers of the DSI host and of the bridge | the same but two status words | - |
| Picture rate, at rest | 60.05 Hz | 60.07 Hz |
| The same over the ten seconds of a file written to the flash | 60.50 Hz | 56.50 Hz: about 40 frames lost |
| Errors on the link, by the host and by the panel (RDNUMED) | 0 | 0 |
| 60 swaps of buffers | 60 frames, 17.0 ms at most | 60 frames, 16.6 ms |
| 48 rotations, six sizes, against the CPU's | 0 wrong pixels, 2.76 ms for 256x256 | 0, 2.78 ms |
| Clocks of the accelerator and of the 2D DMA, picture not rotated | off | on |
| A read of the analog bus | 20.1 us, 27.3 with the other core on it, none wrong | 20.0, 27.1 |

### The analog side, the RTC interrupt and the display, before and after, per board

"Before" is da945ea7, "after" 0317b29b, shipped images on ESP-IDF 6.1.1, 2026-12-27. Bytes.

| Board | IRAM | DRAM data+bss | Flash text+rodata | Kernel image |
| --- | --- | --- | --- | --- |
| M5Stack Core | 48731 / 48751 (+20) | 51664 / 51680 (+16) | 738892 / 739024 (+132) | 804032 / 804176 (+144) |
| CardPuter | 46583 / 46535 (-48) | 54956 / 54924 (-32) | 769504 / 768860 (-644) | 833776 / 833072 (-704) |
| Guition | 48024 / 45474 (-2550) | 54988 / 54800 (-188) | 735776 / 707804 (-27972) | 796912 / 762496 (-34416) |

### The analog bus and the RTC interrupt (2026-12-27, headless, commit 3dee0de1; ESP-IDF's owners in brackets)

| Check | M5Stack Core | CardPuter |
| --- | --- | --- |
| One read of the bus, ns | 4534 (4329), 0 wrong | 6074 (5921), 0 wrong |
| The same with the other core on it, ns | 7117 (6869), 0 wrong | 10039 (9949), 0 wrong |
| Alarm to handler, mean, ns | 2200 (1950) | 2000 (1800) |
| Free from the other core, longest, us | 399 (477) | 403 (504) |
| Flash read with interrupts, longest gap in internal RAM; in flash, us | 112; 843 (111; 831) | 108; 622 (107; 644) |
| Clock gates, SAR power, bus words, at the start and 6 s later | the same | the same |
| Chip temperature | none | 24 C (23) |
| Internal RAM kept after the first round; the second, B | 48; 0 (48; 0) | 1076; 0 (1076; 0) |
| RTC alarm | 20 of 20, no call more (the same) | 20 of 20, no call more (the same) |

Of the CardPuter's 1076 B, 48 are the two lines the probe opens, as on the Core. The other 1028 come once, with either owner but not in the same step, so from something that runs beside the probe and not from the interrupt code; what it is was not looked for.

The ESP32's RTC alarm must be turned off by its handler: its enable bit stays set (R/W in the reference manual, WO in the ESP32-S3's) and the time stays past the alarm, so the event is raised again after each clear. Measured with either owner of the interrupt: about 2700 calls for 20 alarms with the bit left on, one every 12.4 us; 20 with the bit cleared. No shipped image has a user of this alarm: the brown-out handler, the one user of the interrupt, resets the chip and never returns.

## ESP-IDF's DMA names

On the ESP32-S3 the link sends every `gdma_*()` name of ESP-IDF to nothing: a caller is a link error. The last two that used them, the SPI driver and the AES of mbedTLS, have left the image, and the answers `ll_gdma.c` gave them went with them.

Three calls of ESP-IDF stay in these four drivers besides the ones every LL file shares (`ll_idf.h`: clock gates, clock tree, interrupts, pad reservation): `gpio_matrix_output()` in `ll_pad.h`, `esp_sleep_enable_gpio_wakeup()` in `hal_encoder.c`, and `esp_cache_msync()` once per audio buffer on the ESP32-P4.

## What the hardware offers, what ESP-IDF's driver offered, what ours does

Nothing here is built before a board or an app asks for it. "Size" is a rough count of lines of C, tests aside.

### Interrupt lines (`ll_intr.c`)

| Feature | Hardware | ESP-IDF | Ours | Missing, size |
| --- | --- | --- | --- | --- |
| Lines | 32 a core: on Xtensa each has its level and its kind; on the P4 any level | all but the reserved | the same, chosen the same way | - |
| Levels 1 to 3, handlers in C | yes | yes | yes (level 1 only on DuneOS's scheduler, by its design) | - |
| Levels 4 and up, handlers in assembler | yes | yes | refused; ESP-IDF's watchdogs take theirs by number | 20, when one of ours needs it |
| The CPU's own sources (timers, software) | Xtensa | yes | refused | 30 |
| Shared lines, status bits, named groups | - | yes, handlers under one lock for both cores | yes, no lock | a group by the handle of another: 10 |
| Enable, disable, free from any core | matrix | enable and disable; free through a task on the other core | yes, no task | - |
| Taking a line on another core | per core | no | no | 40, a call made there |

### Pads (`hal_gpio.c`, `hal_gpio_names.c`, `ll_pad.h`)

| Feature | Hardware | ESP-IDF | Ours | Missing, size |
| --- | --- | --- | --- | --- |
| Direction, open drain, pulls, level, interrupts | yes | yes | yes | open drain is open to ESP-IDF's names only: a flag in `hal_gpio.h`, 10 |
| Matrix and direct routes | yes | yes | yes | - |
| Drive strength | 4 steps | yes | the P4, for its SD host | a call in `hal_gpio.h`, 10 |
| Pad state held through a sleep | yes | yes | for the sleep code | - |
| Glitch filters | S3, P4 | yes | no | 60; the encoder has the pulse counter's |
| Several pads at once, in one instruction | S3, P4 (dedicated GPIO) | yes | no | 120; a bus made in software |
| Interrupts per core | ESP32 | one core for all | one core for all | - |

### Clock and reset gates (`ll_gates.c`)

| Feature | Hardware | ESP-IDF | Ours | Missing, size |
| --- | --- | --- | --- | --- |
| One bit per block, clock and reset | yes | one lock, a count for shared blocks | the same | - |
| Radio gates | ESP32, S3 | yes | yes | the coexistence ones: nobody calls them |
| Memories of a block powered down | per block | by the drivers | by the drivers | - |
| Clocks off by themselves in sleep | P4, partly S3 | sleep code | no | with the sleep work |

### Analog bus, SAR power, ADC units (`ll_analog.c`)

The border with the scheduler branch: the analog side and the RTC interrupts are this file's and `ll_rtc_intr.c`'s; the clock tree, RTC time and sleep are the scheduler branch's.

| Feature | Hardware | ESP-IDF | Ours | Missing, size |
| --- | --- | --- | --- | --- |
| Registers of the PLLs, the SAR, the brown-out detector | a serial bus, one user at a time | one lock, usable before the scheduler and with the flash off | the same | - |
| Clock of that bus | gate on the P4 | counted | the same count (`ll_gates.c`) | - |
| Power of the converter | the state machine, on, off | one count for the ADC and the PHY's power detector | the same; after a sleep it comes back on for who still holds it (ESP-IDF: state machine) | the ESP32-C3's two switches: 30, when a C3 board has a radio or an ADC; until then a link error |
| One owner per ADC unit | - | a mutex, on the heap | one byte | a user that waits for a unit (sampling by DMA): 5 |
| ADC2 and the radio | ESP32: none; S3, P4: an arbiter | the ESP32's WiFi keeps ADC2 | the same | - |
| Offset codes | efuse, else measured | yes | yes; the P4's per channel for each unit (ESP-IDF keeps one table for both, the last one read wins) | - |
| Temperature of the chip | S3, P4 (C3 with the ADC) | driver, thresholds, events | the S3, for the PHY only | a reading in `/sys/class/hwmon`: 60 |

What the closed libraries import of all this, by name (6.1.1):

| Library | ESP32 | ESP32-S3 |
| --- | --- | --- |
| libphy | `set_xpd_sar` | `phy_i2c_enter_critical`, `phy_i2c_exit_critical`, `phy_set_pwdet_power`, `phy_set_tsens_power` |
| libnet80211 | `adc2_wifi_acquire`, `adc2_wifi_release` | the same two |
| libpp, libcoexist, libcore, libmesh | nothing | nothing |

libphy's names are ESP-IDF's `phy_override.c`, which calls the names answered here. libnet80211's two are weak and empty in the object that calls them, so a `--wrap` never sees the call: `ll_analog.c` defines them by their exact name. An ESP32 image with no ADC used to keep the empty ones.

### The RTC block's interrupt (`ll_rtc_intr.c`)

| Feature | Hardware | ESP-IDF | Ours | Missing, size |
| --- | --- | --- | --- | --- |
| One line for the brown-out detector, the RTC watchdog, touch, ULP, the 32 kHz crystal's watchdog | ESP32, S3, C3; the P4 has a line each | a list of handlers | the same | - |
| A handler that leaves while it runs | - | its record is freed under it | waited for | - |
| Events whose handlers are in the flash, during a write | mask | cut | cut | - |

### Supply outputs of the ESP32-P4 (`ll_ldo.c`, not in the shipped image)

ESP-IDF's driver keeps the outputs: a wrong level on the flash's or the PSRAM's destroys the board. `DUNEOS_HAL_LDO_BACKEND=ll` builds ours; it becomes the default only after its run.

Who asks, in this order at a start of the Guition (ESP-IDF 6.1.1), and what is written:

| Output | Who, when | Request | ESP-IDF writes | Ours writes |
| --- | --- | --- | --- | --- |
| 2, the PSRAM and its PLL | `esp_clk_tree_mpll_acquire()`, from the PSRAM's start in `cpu_start.c`, before the heap | 1800 mV, fixed | 9 register writes | the same 9, once; never changed, never turned off |
| 1, the flash | `esp_flash_app_init()`, `init_flash`, before the scheduler | 3300 mV, owned by the hardware | 10, one of them to the supply of the active mode | the same 10, once; never changed, never turned off |
| 3, the display's link | `duneos_hal_dsi_open()` | 2500 mV | 9 | the same 9 |
| 4, the SD card | `sd_pwr_ctrl_new_on_chip_ldo()`, then the card's speed | 3300 mV, adjustable, then 3300 or 1800 | 9, then 3 a change | the same |

| Feature | Hardware | ESP-IDF | Ours | Missing, size |
| --- | --- | --- | --- | --- |
| 4 outputs, 500 to 2700 mV or the input | yes | yes; outside this range a warning, and it is written | refused outside it | - |
| Several users of one output at one voltage, or one that changes it | - | yes | the same rule | - |
| The flash's and the PSRAM's | - | like the others | above | - |
| Delays at power-on and off, bypass | yes | registers only | no | 5 each |

As the Guition's boot loader leaves them (read on 2026-12-27; control and analog word of each):

| Output | Found | Set by ESP-IDF | Meaning of the words |
| --- | --- | --- | --- |
| 1, flash | 40200100 b1000000, the chip's reset values | 40204100 b7800000 | found: on, target 1.2 V by a gain of 1.5 = 1.8 V, rail bit clear. Set: rail bit, the 3.3 V input. In both the owner bit is clear, so the rail bit comes from an eFuse and not from this word; its reset value, 0, is described (for revision 3 of the chip) as a constant 1, the 3.3 V input. If the board has it, the flash runs at 3.3 V before and after, and the words do nothing |
| 2, PSRAM | 40200000 a0000000, off | 40200180 47800000 | 1.8 V, from the chip's own calibration |
| 3, display | 40200000 a0000000, off | 40200180 97000000 | 2.5 V |
| 4, SD | 40200000 a0000000, off | 40204180 e6800000 | rail, 3.3 V |

So "leave the memories' outputs alone" is not the safe form: the PSRAM would have no supply, and the flash would keep words this board has never run on with DuneOS. The safe form is what runs today, write for write.

Compared on the PC, ESP-IDF's own source and ours over the same registers, every write logged in its order: 800 requests for outputs 1 and 2 from any registers and calibration, 1024 for output 2 (every value of its calibration), 105696 for outputs 3 and 4 (every voltage, six sets of registers and calibrations), 44040 changes and releases of output 4, no difference. From the words found on the Guition, with its calibration, both end at the four pairs the board showed. Requests that must write nothing: none did. Every calibration the eFuses can hold for outputs 3 and 4 (2^20 each) at every voltage, 4.6 thousand million requests: the final words are the same.

The Guition's flash, what is known (2026-12-27):

- The part answers 68 40 18: a Boya of 128 Mbit. The data sheets of the BY25Q128AS (rev. 2.1) and of the BY25Q128ES (rev. 2.11) both give this answer and a supply of 2.7 to 3.6 V. Boya's 1.8 V parts of this size answer 68 60 18, and the BY25Q128FS, 2.7 to 3.6 V, 68 41 18 (flashrom's list; the 1.8 V data sheets were not found). So 3.3 V is its level and 1.8 V is not.
- The four eFuse fields that choose the rail bit read 0. For revision 3 of the chip that is a constant 1, the 3.3 V input; this chip is revision 1.3, for which the field is not described. The board agrees with it: the boot ROM and the boot loader read this flash with words that would mean 1.8 V, below what the part accepts, and that works at every start.

What is not known: the level at the flash's pin, never measured (it is inside the module), and whether the module feeds the flash from output 1 at all. In each of these cases the flash has 3.3 V before our code runs, and the words written to output 1 are ESP-IDF's.

Before a first run of `ll_ldo.c`: the owner's word; the comparison above repeated on the very commit that is flashed; the supply probe in the image, whose `after` words must be the four pairs of the table; the flash and PSRAM read back by the display and chip probes. Both drivers wait 200 us after they turn the PSRAM's output on; the time between two writes is the one thing no PC test covers.

### MIPI-DSI display (`hal_dsi_display.c`, ESP32-P4)

| Feature | Hardware | ESP-IDF | Ours | Missing, size |
| --- | --- | --- | --- | --- |
| Lanes, rate | 1 or 2, 80 to 1500 Mbit/s each | yes | yes | - |
| Commands to the panel | short and long, slow or fast lanes | slow, waits with no limit | slow, every wait has a limit | fast, for a panel drawn by commands: 40 |
| Reads from the panel | yes | yes | yes | - |
| Video | bursts, pulses or events; 4 virtual channels | all | what this panel takes: pulses, channel 0 | a field in `duneos_hal_dsi_cfg_t`: 5 each |
| Pixels | RGB565, 666, 888, YUV422 in; conversion on the way out | all | RGB565 in and out | the bridge converts by itself: a field, 10 |
| Frame buffers | in PSRAM, any number | up to 3 | 1 or 2 | a third: 5 |
| Copy of a rectangle by the 2D DMA | yes | yes | the CPU writes the buffer | with the first user of the 2D DMA's memory copy: 60 |
| Next frame | the DMA stops at the end of a frame and is started again in the blanking | interrupt code cut during a flash write: the picture tears or jumps | in internal RAM: the flash may be written. A task that waits for a swap looks every millisecond | a ring of two descriptors, no hurry at all: 40, to be tried on a board |
| Too little memory bandwidth | an interrupt | printed each time, from the interrupt | counted, said once by the next draw | - |
| Test pattern of the host | bars, checkers | yes | no | 10 |
| Very low power state, tearing signal | yes | registers only; no | no | with PWR-03, 30 |
| Vertical sync interrupt | revision 3 of the chip | yes | end of the DMA's frame, as ESP-IDF on revision 1 | 10, when a board has a revision 3 |

### Pixel accelerator (`ll_ppa.c`, ESP32-P4)

| Feature | Hardware | ESP-IDF | Ours | Missing, size |
| --- | --- | --- | --- | --- |
| Rotation by quarter turns | yes | yes | yes | - |
| Scale, 1/16 to 255 times in steps of 1/16, each axis | yes | yes | in the operation's structure and in the engine; the framebuffer asks for 1 | a caller |
| Mirror, each axis | yes | yes | the same | a caller |
| Formats in and out | ARGB8888, RGB888, RGB565, YUV420; from revision 3 YUV422 and gray | all, YUV444 by the 2D DMA | the structure has both fields; RGB565, RGB888, ARGB8888 | the YUV ranges and standards: 30 |
| Swap of bytes or of red and blue, alpha replaced | yes | yes | no | three fields, 15 |
| Blending two pictures, alpha or color key, A8 and A4 for text | a second engine, two inputs | yes | no | 150: its two inputs and its output have their 2D-DMA channels kept free, the interrupt, the wait and the cache steps are written for both engines |
| Filling a rectangle | the blending engine, no input | yes | no | 40, after it |
| Several operations waiting | - | a queue, a semaphore each, callbacks | one at a time, the caller waits | 60, for an app that draws while the engine works |
| An operation that never ends (a wrong parameter) | the engine stops | waits forever | 100 ms, engine and channels reset, an error | - |
| The erratum of small last blocks (DIG-734) | revision 1 | worked around | the same rule | - |

### The two DMA of the ESP32-P4's pictures (`ll_dma2d.h`, and the channel in `hal_dsi_display.c`)

| Feature | Hardware | ESP-IDF | Ours | Missing, size |
| --- | --- | --- | --- | --- |
| 2D DMA, 3 channels out and 2 in (revision 1) | rectangles, macro-blocks, color conversion on some | a pool, transactions queued | the engine that rotates has one of each; two out and one in are kept for the blending | a JPEG coder needs the ones with reordering, shared with the blending: a lock, 20 |
| AXI DMA (DW-GDMA), 4 channels | memory, DSI, CSI; lists, priorities | all | one channel, memory to the DSI bridge | the camera's input: a second channel, 80 |

### Pulse counter (`hal_encoder.c`)

| Feature | Hardware | ESP-IDF | Ours | Missing, size |
| --- | --- | --- | --- | --- |
| Quadrature, 4 edges a cycle | 2 channels a unit | yes | yes, two units, no count lost in a late interrupt (of 50 detents turned meanwhile, ESP-IDF's reports 2) | - |
| Units | 4 (S3, P4), 8 (ESP32) | all | 2, for one encoder | a second encoder: a unit base in the handle, 30 |
| Glitch filter | 1023 ticks of 12.5 ns | yes | yes, from `board.yaml` | - |
| Watch points | 2 thresholds, zero, 2 limits | any value | the detent multiples | - |
| Counting pulses (flow meter, tachometer, frequency) | yes | yes | no | a `hal_counter.h` of its own, 150 |
| Step events and clear input | P4 | yes | no | 40, in that same contract |

`hal_encoder.h` gives a handle and takes the pins, so a second encoder fits. It counts detents only: pulses need another contract, not a wider one.

### RMT (`ll_rmt.c`, under `hal_ir.c` and `hal_ledstrip.c`)

| Feature | Hardware | ESP-IDF | Ours | Missing, size |
| --- | --- | --- | --- | --- |
| Transmit of any length | 4 channels (S3, P4), 8 (ESP32) | yes, objects and queues | yes, symbols made in the interrupt, fewer blocks taken when they run out (ESP-IDF fails) | - |
| Receive of any length | 4 channels (S3, P4) | yes | yes | the ESP32 receives one memory of 64 symbols and no more: 60 |
| Carrier on transmit | yes | yes | yes | - |
| Carrier removed on receive | S3, P4 | yes | no: the boards' receivers demodulate | 25 |
| DMA | one transmitter and one receiver (S3, P4) | yes | no | 200; worth it for long strips: the interrupt must answer in 30 us today (24 WS2812 bits) |
| Loops counted by the hardware | S3, P4 | yes | no | 40 |
| Transmitters started together | S3, P4 | yes | no | 40; parallel strips |
| Queue of frames | - | yes | no, a sender waits for its frame | 60 |
| Inverted output, open drain | pad matrix | yes | no | 10 |

`hal_ir.h` and `hal_ledstrip.h` leave room for DMA, which is hidden from their callers. They do not for a frame sent without waiting, nor for strips started together: each needs a new call.

### General DMA (`ll_gdma.c`)

| Feature | Hardware | ESP-IDF | Ours | Missing, size |
| --- | --- | --- | --- | --- |
| Channels | 5 pairs (S3), 3 AHB and 3 AXI pairs (P4) | all | the S3's, the P4's AHB | the P4's AXI: 80 |
| Memory to memory | yes | `esp_async_memcpy` | no | 150; a copy of PSRAM without the CPU |
| Priority, weights | 6 levels; weights on the P4 rev 3 | yes | no, all equal | 10; what the sound needs if the display starves it |
| Bursts, external memory | yes | yes | the calls exist; the I2S uses internal RAM, no burst | - |
| Descriptor chains | yes | `gdma_link` | each driver writes its own (the I2S a ring) | 80 for a shared one, when a second driver needs it |
| CRC, event matrix | P4 | yes | no | 60 each |

`ll_gdma_take(tx)` gives one direction. A memory copy needs both halves of one pair: `pair_take()` can do it, and ours would be one more function.

### I2S (`hal_i2s.c`)

| Feature | Hardware | ESP-IDF | Ours | Missing, size |
| --- | --- | --- | --- | --- |
| Ports | 2 (S3, ESP32), 3 (P4) | all | port 0 | 20 |
| Play, 16 bits, mono and stereo | yes | yes | yes, late buffers all blanked (ESP-IDF replays) | - |
| Record through a codec | yes | yes | yes, one direction at a time | both at once: 120 and a second ring |
| 24 and 32 bits | yes | yes | no | 30, and `soundcard.h` has to name the formats |
| PDM microphone (the CardPuter's and the T-Embed's) | port 0, up to 4 lines, filter to PCM | yes | no | 120; first in line, both boards declare one |
| PDM output | port 0 | yes | no | 80 |
| TDM, up to 16 slots | S3, P4 | yes | no | 80 |
| Slave clock, external clock | yes | yes | no | 40 |
| Audio clock (APLL) | ESP32, P4 | yes | no: the divider is within 243 ppm of any rate, exact at the usual ones, 0.64 ppm at 44.1 kHz on the P4 | 40 |
| Parallel screen, camera, internal ADC and DAC | ESP32 only | other drivers | no | the M5Stack Core's speaker is on the internal DAC: 150 with its own DMA |
| The ESP32's port at all | its own DMA | yes | no, a build error | 150; the T-Watch's amplifier needs it |

`hal_i2s.h` takes a rate and one or two channels. 24 bits, TDM and playing while recording do not fit its configuration: a sample width, a slot count and a direction have to enter `duneos_hal_i2s_config_t`, which is internal to the kernel. The microphone fits as one more way to open.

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
| CardPuter | 57856 / 56832 | 61643 / 61355 | 1312 B lower | 1120318 / 1071830 | 1200256 / 1150544 |
| T-Embed | 66048 / 64768 | 69423 / 69067 | 1632 B lower | 1146834 / 1098214 | 1236064 / 1186032 |
| M5Stack Core | 57720 / 56020 | 55599 / 55231 | 368 B lower | 1029366 / 980206 | 1106208 / 1055104 |

| Name | flash | DRAM | IRAM | source | date | commit |
| --- | --- | --- | --- | --- | --- | --- |
| `libesp_driver_spi.a, CardPuter, before` | 14409 | 159 | 0 | map | 2026-12-26 | 3f659dc6 |
| `libesp_driver_sdspi.a, CardPuter, before` | 4752 | 17 | 0 | map | 2026-12-26 | 3f659dc6 |
| `libesp_hal_gpspi.a, CardPuter, before` | 3897 | 0 | 0 | map | 2026-12-26 | 3f659dc6 |
| `libesp_hal_gpspi.a, CardPuter, after` | 132 | 0 | 0 | map | 2026-12-27 | ffc0e0f9 |
| `hal_spi, CardPuter, after` | 6288 | 12 | 0 | map | 2026-12-27 | ffc0e0f9 |
| `libesp_driver_spi.a, T-Embed, before` | 14630 | 224 | 0 | map | 2026-12-26 | 3f659dc6 |
| `hal_spi, T-Embed, after` | 6292 | 12 | 0 | map | 2026-12-27 | ffc0e0f9 |
| `libesp_driver_spi.a, Core, before` | 13125 | 196 | 0 | map | 2026-12-26 | 3f659dc6 |
| `hal_spi, Core, after` | 5746 | 13 | 0 | map | 2026-12-27 | ffc0e0f9 |

On the Core the IRAM is not heap: its 1700 B are free IRAM. Heap, from the structures: a bus 108 B, a device 20 B, an open card 168 B, beside a mutex, a semaphore and an interrupt per bus. The bounce buffer, 512 B, only once a buffer the DMA does not reach has been used.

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
| `cp` of big.bin on the card, `cat` of it to `/dev/null` | 14.1 s, 9.1 s | 9.07 s, 6.77 s |

And on the T-Embed (1.8 GB card, a panel of 320x170 and the CC1101 on one bus, commit ffc0e0f9); ESP-IDF's driver was not benched there, only timed: `cp` of big.bin 22.3 s, now 16.7 to 18.1; `cat` of it 8.4 to 8.7 s, now 4.7 to 5.0:

| Bench | ours |
| --- | --- |
| card, 4096 B reads in a row | 1220 KB/s, mean 3278 us, worst 3851 |
| card, 512 B scattered | 508 KB/s, 982, 1488 |
| a frame of 108800 B, 4096 B at a time | 23040 us, 93 % of core 0 left |
| the same, 640 B at a time | 26727 us, 67 % |
| the same, 32 B at a time | 75580 us, 0 % |

One rule of the ESP32 comes from the M5Stack Core: a DMA channel selected while the controller sends from its own buffer fails every receive after it, until the DMA is reset. The channel is therefore selected for DMA transfers only.

### What is still ESP-IDF's, and what removes it

This stage is not the end: each line below is temporary.

| Still ESP-IDF's | Where | What removes it |
| --- | --- | --- |
| `esp_intr_alloc` | `ll_intr_alloc` in `ll_idf.h` | an interrupt allocator of our own |
| the clock-gate lock, the clock tree, the pad reservation | `ll_idf.h` | our own, once the last ESP-IDF driver and the WiFi PHY no longer take theirs |
| `spi_master` on the C3 and the P4 | `hal_spi_idf.c` | their GDMA, and the P4's cache write-back, in `ll_spi_xfer.h` |
| the SDMMC controller, ESP-IDF's card protocol and the LDO on the Guition | `sd_slot_sdmmc.c` | a `duneos_sd_host_t` for the controller, the identification of a card in SD mode in `sd_card.c`, a driver of the LDO |
| FatFS's port (`ff_diskio_*`, its locks) | `vfs_fat.c` | FatFS of our own in `third_party/` |
| the flash driver of the ESP32-P4 (`spi_flash`, `esp_partition`) | `hal_flash_idf.c` | open: a transport on its own MSPI, two MMU tables; then `esp_cache_msync`, which has real work there, its internal RAM being cached |
| the flash driver of the ESP32-C3 | `hal_flash_idf.c` | **open, not started**: written when a C3 board is on the bench, since nothing could prove it before |
| the stop of the other core around a flash command, on FreeRTOS | `ll_flash_stop()` in `ll_flash.h` | our scheduler's, `rtos_flash_stop()` |

## What ours lacks, and does better

Read on 2026-12-26 from the code at 6ccba02d, the public headers and `soc_caps.h` of ESP-IDF 6.1.1, the reference manuals (ESP32 5.9, ESP32-S3 1.8, ESP32-P4 1.0) and the RP2350 datasheet. Nothing was run on a board. Sizes are estimates in lines of C, tests apart. "Room" is the smallest change to a contract that has no place for the function; without it, the contract is enough.

### I2C

The RP2350 port has no I2C yet. Its hardware: 2 controllers, 1 Mbit/s, slave, DMA, 10-bit addresses as a master.

| Function | Hardware | ESP-IDF | Ours | Missing, who wants it, room |
| --- | --- | --- | --- | --- |
| Write, read, write then read, probe | all | yes | yes, `/dev/i2c-0` | none |
| Any list of messages with repeated STARTs | all | two write buffers, or a command list | write then read only. Any other `I2C_RDWR` list is cut by a STOP, and another task can slip in between, though `i2c_ioctl.h` promises neither | 120: chips that need one transaction. Room: `duneos_hal_i2c_transfer(h, msgs, n)` in `hal_i2c.h` |
| Time a device may hold SCL low | ESP32 13 ms, S3 and P4 far more | per device | 2 ms, fixed; then `EIO` | 25: slow sensors. Room: a call in `hal_i2c.h`; Linux has `I2C_TIMEOUT` |
| 10-bit addresses | all | yes | no, and `I2C_M_TEN` is ignored instead of refused | 40; the refusal is 3 lines. Room: a flag beside the address |
| Second bus | 2 on each chip | yes | the HAL takes a port; only the T-Watch's touch driver uses it, no `/dev/i2c-1` | 80, 330 B of heap per bus declared: two devices with one address. Room: `i2c_bus.c` and `drv_i2c.c` know bus 0 alone |
| Slave | all; S3 and P4 can hold the clock | yes | no | 350, 300 B: the board as a sensor of a Raspberry Pi. Room: a new header, a new node |
| Transfers without waiting | all, by interrupt | yes, "experimental" | no; the calling thread sleeps, the CPU is free | not needed: a thread does it |
| Fast mode plus, 1 Mbit/s | RP2350 only; the three ESP manuals stop at 400 kbit/s | no | `freq_hz` is free | comes with the RP2350's driver |
| SMBus, PEC | software | no | `sdk/i2c`, PEC included | alert: a GPIO edge and a read at 0x0C, an app can do it today |
| Low-power I2C | S3 (ULP), P4 | yes | no | with the ULP |

**Better:** no registration per device; a bus held low says `ETIMEDOUT` in the kernel, not "invalid response"; 328 B of heap against 1708 (computed, Core).

### GPIO

| Function | Hardware | ESP-IDF | Ours | Missing, who wants it, room |
| --- | --- | --- | --- | --- |
| In, out, pulls, edges | all | yes | yes, Linux's `/dev/gpiochip0` | none |
| Interrupt by level | all | yes | HAL yes, app no, as Linux | none |
| Open drain | ESP chips; RP2350 by switching the output enable | yes | no: `ENOTSUP`, and the HAL turns it off | 25: 1-Wire, DHT22, shared reset or alert lines. Room: a third value of `duneos_gpio_dir_t`, and `set_dir` in `gpio_v2.h` takes it |
| Debounce | software | no | `board.yaml` buttons only; `ENOTSUP` for an app | 60, 64 B: any button or reed switch. Linux's attribute is already in the header |
| Glitch filter | S3, P4: under two clocks; P4: 8 more with a chosen window | yes | no | 40: long wires. Too short for a button. Room: a HAL call |
| Several lines at the same instant | all, by mask | only through dedicated GPIO | one line after the other | 40: parallel displays, stepper coils. Room: `duneos_hal_gpio_write(mask, bits)` and one entry in `gpio_v2_chip_ops_t` |
| Drive strength | ESP 4 steps (S3: 5 to 40 mA), RP2350 4 steps and slew rate | yes | no; reset value | 30: long LED strips, less noise. Linux has no call for it: `board.yaml` |
| Level held through a sleep or a reset | ESP chips | yes | no | 40: a relay or a supply that must not drop. Goes with PWR-03. Room: `hal_gpio.h` |
| Wake from deep sleep | ESP32 18 pins, S3 22, P4 16 | several pins | one pin, from `board.yaml`, and a timer | 40: a motion sensor that wakes the board. Room: `duneos_hal_sleep_arm_pin()` clears the pin before it |
| Dedicated GPIO, CPU instructions | S3, P4: 8 in, 8 out per core; RP2350 its own | yes | no | 150: bit-banging above 1 MHz; RMT, SPI, PIO do it better |
| Event matrix (ETM) | P4 | yes | no | 200: a pin that starts a capture with no CPU |

**Better:** one interface for native pins and I2C expanders, `select()` on edges stamped in the interrupt, lines owned by the request and given back when the app dies, no RAM until the first interrupt.

### UART

| Function | Hardware | ESP-IDF | Ours | Missing, who wants it, room |
| --- | --- | --- | --- | --- |
| 5 to 8 bits, parity, stop bits, free rate | all | yes | yes, termios | none |
| Wait for data with `select()`, read what is there | software | yes | no: `/dev/uart*` always looks readable; `VMIN`, `VTIME` and `O_NONBLOCK` do nothing. On the ESP chips a read returns when the buffer is full or after 100 ms of silence, on the RP2350 with the first bytes | 60: every GPS, radar, modem; `radar` keeps a thread for it. Room: a notify function in `duneos_hal_uart_config_t`, called by the interrupt |
| Lost bytes and bad characters | flags on all | events | the FIFO is emptied in silence | 40, 16 B: anyone who debugs a link. Room: a counters call; Linux has `TIOCGICOUNT` |
| Receive buffer | - | chosen | 256 B, 22 ms at 115200; `rx_buf_size` exists, `drv_uart.c` passes 0, the RP2350 ignores it | 10, the RAM asked for. Room: `board.yaml` |
| RTS/CTS | all | yes | `CRTSCTS` refused: no pins | 40: GSM modems, Bluetooth modules. Room: two pins in `duneos_hal_uart_config_t` and `board.yaml` |
| RS-485 half duplex | ESP chips: DTR drives the transceiver by itself (ESP32: says ESP-IDF's guide, not its manual); RP2350 by software | yes; RTS from an interrupt, and DTR | no. The Guition's port works, its transceiver turns alone | 50: Modbus meters, relays, pumps. Room: a `de` pin, a mode in `duneos_hal_uart_line_t`; Linux has `TIOCSRS485` |
| Break | all | yes | `TCSBRK` 0 is refused: `termios_dev.c` says no port can, the hardware does | 25: DMX512 lights, LIN. Room: `duneos_hal_uart_break(h, bits)` |
| Inverted lines | ESP chips in the UART, RP2350 in the pad | yes | no | 15: S.BUS radio receivers, some meters. Room: a flag in the configuration; `board.yaml`, Linux has no call |
| Ports beyond 0 and 1 | ESP32, S3: 3; P4: 5; RP2350: 2 | yes | HAL yes, `drv_uart.c` names two | 40: a third serial device |
| DMA | all; ESP-IDF has none for the ESP32 | S3, P4 | no; one interrupt per 64 bytes | 250, 1 to 4 KB: logs above 1 Mbaud. Behind the same calls |
| Rate found by itself | ESP chips | yes | no | 80: "what speaks on this pin?" |
| Wake on data | ESP chips, light sleep | yes | no | 60, with PWR-02 |
| XON/XOFF, character pattern, IrDA | ESP chips (IrDA to 115200) | yes | no | 40 each |
| Low-power UART | P4 | yes | no | with the ULP |

**Better:** the interrupt comes with 1.4 ms of room at 460800 baud, not 0.17; a log line and a shell line never mix; Linux's termios; 616 B of heap against 1732 (computed, Core).

### PWM

Ours is one output, for the backlight. No app reaches it, but through the brightness. The RP2350 port has none.

| Function | Hardware | ESP-IDF | Ours | Missing, who wants it, room |
| --- | --- | --- | --- | --- |
| Outputs, frequencies | ESP32 16 and 8, S3 and P4 8 and 4; RP2350 two per slice, 8 or 12 slices | all | 1 and 1 | 300, 16 B per output: servos, motors, buzzer, LEDs. Room: `hal_pwm.h` has no handle: `open(gpio, period, polarity)`, `apply(h, period, duty)`, `close(h)` |
| Resolution | S3 14 bits, ESP32 and P4 20, RP2350 16 | chosen | 10 bits, fixed: 19.5 us at 50 Hz, about 2 degrees of a servo | in the 300: the best the frequency allows |
| Phase, inversion | all | yes | no | 20: LEDs that do not switch together |
| Fade by hardware | ESP chips; P4 along a curve of 16 pieces | yes | no | 100: smooth LEDs and backlight with no CPU. Room: `fade(h, duty, ms)` |
| High-speed half of the ESP32 | ESP32: a new frequency waits for the end of the cycle by itself | yes | no; low-speed half only | in the 300, as 8 more outputs |
| Counted pulses | S3, P4 | yes | no | 40: stepper motors; RMT and MCPWM do it better |
| Running in light sleep | ESP chips | yes | no | 30, with PWR-02 |

**Better:** no heap; a wait for the ESP32's last duty that ends after 10 ms instead of never.

### ADC

| Function | Hardware | ESP-IDF | Ours | Missing, who wants it, room |
| --- | --- | --- | --- | --- |
| One sample, raw and in millivolts | all; the RP2350 has no factory calibration | yes | ESP chips, `/sys/bus/iio`; the P4 on ESP-IDF's driver; the RP2350 not at all | P4: 60, LL-2's second half. RP2350: 80, temperature included |
| Input range (attenuation) | ESP chips, 4 ranges | yes | HAL yes; `drv_iio_adc.c` always takes the widest | 30: small signals, shunts, thermistors. Room: Linux's `in_voltageC_scale` and its `_available` list |
| Mean of several samples | software | no | no | 15: every ADC here is noisy. Linux's `oversampling_ratio` |
| Pins offered | S3 20 channels, ESP32 18, P4 14 | all | the battery's and those of `pin_groups` | bspgen only: `board.yaml` names other free pins |
| Speed of one reading | - | the channel stays open | each read of a pin of a group opens the channel and builds its calibration again | 20, 30 B per channel, to keep it open |
| Sampling at a fixed rate, DMA | ESP32 2 MHz, S3 and P4 83 kHz, RP2350 500 kHz | yes | no | 400, 4 KB while open: scope, sound, current. Room: a second header (start, read, stop) and Linux's `/dev/iio:deviceN` |
| Filters, thresholds | S3, P4 | S3 only: switched off for the P4 in 6.1.1 | no | 80 after the previous row: an alarm with no CPU |
| ADC that wakes the board | ESP32, S3 by the ULP; P4 alone, on a level or a change | ULP | no | with PWR-03 |

**Better:** any number of readers, each with its range; a dead ADC gives `ETIMEDOUT` after 1 ms, not a frozen board; a voltage is one `cat`.

### SPI

Read on 2026-12-27, from the code of the branch that put SPI and the SD card on the registers. The RP2350 has its own `hal_spi_kernel.c`.

| Function | Hardware | ESP-IDF | Ours | Missing, who wants it, room |
| --- | --- | --- | --- | --- |
| Full duplex, modes 0 to 3, several devices on a bus, a chip select held over several transfers | all | yes; to hold the select takes a wait with no limit | yes, `/dev/spidev`; the bus is held with a time limit, in the kernel only | none for the kernel; RP2350: 25 lines to hold the bus |
| Command, address and dummy phases, half duplex | ESP chips | yes | no; the caller sends them as data, which is enough for one line | with the next row |
| 2, 4 and 8 data lines | ESP32, SPI3 of the S3: 4; SPI2 of the S3: 8; RP2350: by PIO | yes | one line each way | 150: QSPI panels, external flash and PSRAM. Room: the bus has three pins, `transfer` no line count and no phases: one more call with them, and pins whose zero does not mean GPIO0 |
| Several transfers in flight | all, by DMA | a queue per device | one, the caller sleeps | 120: draw while a frame leaves. Room: a start and a wait in `hal_spi.h` |
| Register changes chained by the DMA | SPI2 of the S3, P4 | yes | no | 150, after the previous row |
| 3 wires, LSB first, select active high | ESP chips | yes | no: `EINVAL`, as `spidev.h` says | 40: small panels, some sensors. The device configuration has 3 spare bytes |
| Select driven by the controller, setup and hold clocks | ESP chips | yes | a GPIO, so as many devices as pins | 60: a slow chip that needs a pause after its select. Same spare bytes |
| 16-bit words, high byte first | ESP32, RP2350 | by the caller | RP2350 | 20 on the ESP32; the S3 has no such register |
| Fast reads from a slow device | ESP chips: a later sampling point, dummy clocks | yes | the ESP32's delay for its own pins | 40: 40 MHz reads. Same spare bytes; the dummy clocks go with the phases |
| DMA straight from PSRAM | S3, P4 | yes | copied through 512 B | 80: framebuffers in PSRAM. Behind the same calls |
| Slave | all | another driver | no | 350: the board as a peripheral of another. Room: a new header, a slave does not own a bus |
| SPI1, the flash's own | ESP chips | yes, under the flash's lock | refused | not wanted: every fetch from flash waits behind it |

**Better:** a transfer that does not end gives `ETIMEDOUT` and a clean controller; short transfers skip the DMA, so a frame sent 32 B at a time takes 35 % of the time on the CardPuter and 56 % on the Core; a bus shared by a panel and a card has one owner at a time.

### SD card

| Function | Hardware | ESP-IDF | Ours | Missing, who wants it, room |
| --- | --- | --- | --- | --- |
| Read, write, erase, eject and put back, on SPI | all | yes | yes | none |
| 50 MHz after CMD6 | the card, and the pins of the board | 40 MHz | written, tested on a simulated card; no board asks for more than 20 MHz | 0: a rate per board to try. A field of `board.yaml` exists |
| SD bus of 1 and 4 lines | ESP32, S3, P4; RP2350 by PIO | yes | the Guition only, on ESP-IDF's driver | 850: 4 to 8 times the speed on the Guition and the two RP2350 boards. Room: `duneos_sd_cmd_t` has no field for a 128-bit answer, `duneos_sd_card_t` none for the card's address, `duneos_sd_host_t` no call for the width |
| UHS-I at 1.8 V: SDR50, SDR104, DDR50 | P4 | yes | no | 340, after the previous row: video, long captures. Room: two calls in the host, voltage and sampling point |
| eMMC, 8 lines | ESP32, S3, P4 | yes | no | 250: a board with soldered storage. Reading and writing are the same commands, the identification is another |
| SDIO | ESP32, S3, P4 | yes | no | 400: a radio on the SD bus. Room: a new file on the same host |
| Blocks erased ahead of a long write (ACMD23) | the card | no | no | 20: steadier captures. Behind the same calls |
| Cards above 2 TB | the card | no | no | 30: the calls carry 64 bits, a command 32 |

**Better:** every wait has a limit and gives the CPU back; a command cut in the middle is recovered without taking the card out; a failure says which command and what the card answered; half the flash.

### Flash

The ESP32-S3 and the ESP32, `hal_flash.c`; read on 2026-12-27.

| Function | Hardware | ESP-IDF | Ours | Missing, who wants it, room |
| --- | --- | --- | --- | --- |
| Reads and writes of any length, at any place | all | yes | yes, writes in the data partitions only | none |
| Reads that stop no core | all, through the caches | `mmap`, by hand | yes: every partition on the S3, the system partition on the ESP32 | the ESP32's window is 4 MiB; the rest is read by commands |
| Commands on 2 or 4 lines | all | reads | reads by commands on the ESP32, on as many lines as the caches use, once the partition table reads the same that way; one line on the S3 | not wanted: the S3 reads through its caches |
| A long operation left for a read, then resumed | S3, C3, P4, and few chips | an option | no | 150: no stop of 45 ms at each sector, for sound and USB. A chip that says it can |
| Protected ranges, status registers | the chip | yes | read, never written: a protected chip answers `EROFS` | not wanted: the one command that can lock a board for good |
| Above 16 MB, four address bytes | S3, P4 | S3 and P4 | no: `EPERM` | 40: a board with more. A field of the command |
| Eight data lines | S3, P4 | yes | no | 200: a board with such a chip |
| Encrypted flash | all | yes | no | with a boot chain of our own |
| Another flash on a general SPI bus | all | yes | no | 80: `nor_chip.h` takes any transport. Room: a second instance |
| Unique number of the chip | the chip | yes | no | not wanted: nobody asks |

**A write to the system partition on the ESP32** (`cp` or `rb` into `/bin`, or a deploy to the flash of a running board) empties the caches of both cores, code included: this chip cannot forget one range. It costs a stop more for each write LittleFS makes there, then what both cores fetch again, 32 KiB each at worst. `/data` and `nvs` have no window for that reason, and a write to them empties nothing. On the S3 only the lines written are forgotten.

**Better:** a write is checked against the list of data partitions just before the command, so no bug above it reaches the bootloader or the kernel; a read through the caches stops nobody, when ESP-IDF's stops both cores for up to 16 KiB; a chip that stays busy is reset, then the board restarts, instead of a wait with no end.

### In what order

**Soon: a tinkerer meets it**

1. UART, `select()` and reads that return what is there: every serial module, and the two chip families disagree today.
2. PWM, several outputs at full resolution: servos, motors, buzzer; the spider robot waits for it.
3. GPIO, open drain and debounce: the DS18B20, the DHT22 and any button.
4. ADC, range and mean: the first analogue sensor gives noise without them.
5. UART, RS-485 and RTS/CTS pins: Modbus and modems, cheap adapters.
6. I2C, message lists, `I2C_TIMEOUT`, unknown flags refused: the header promises more than the code does.
7. UART, lost bytes counted, buffer size from `board.yaml`: a loss is invisible today.
8. UART, break: 25 lines for DMX512 and LIN.

**Plan it**

- GPIO: several lines at the same instant; better than ESP-IDF for 40 lines.
- GPIO: hold, and several wake pins; ADC and UART wake-up; low-power I2C and UART: one subject with PWR-02, PWR-03 and the ULP.
- ADC: fixed rate with DMA, then filters and thresholds: already step 1 of "Acquisition and instruments"; ours could offer the P4 what ESP-IDF does not.
- I2C: second bus, when a board has the pins; slave, when an app wants it.
- PWM: fade by hardware, after the outputs.
- UART: third port, inverted lines, rate found by itself, DMA: each opens a family of uses, none blocks one.
- GPIO: drive strength, glitch filter: a board needs them, not an app.
- RP2350: I2C, PWM, ADC, with its port.
- SD bus of 4 lines, on the P4 and by PIO on the RP2350, then UHS-I: the largest gain in speed left, and what removes ESP-IDF's last SD code.
- SPI: transfers in flight, then 4 lines: the display gains first.

**Leave it**

- I2C 10-bit addresses: almost no device; refusing them is enough.
- I2C without waiting: a thread does it, and ESP-IDF calls its own experimental.
- Dedicated GPIO, ETM: RMT, SPI, PIO and the masks above cover the need.
- UART XON/XOFF, patterns, IrDA: rare, or done by the app.
- PWM counted pulses: MCPWM or RMT, when a stepper comes.
- SPI slave, eMMC, SDIO, cards above 2 TB: no board and no app asks.

### For the owner to choose

1. **PWM's face.** ADR 021 (2026-06) wants `/dev/pwmchip0` because there was no `/sys`; there is one now, and Linux's is `/sys/class/pwm/pwmchip0`. Proposed: `/sys`, with the outputs named in `board.yaml`. Against it: period and duty are two writes, not one.
2. **ADC capture's name.** `project/roadmap/apps.md` says `/dev/adc*`; the readings are already in `/sys/bus/iio`, whose capture node is `/dev/iio:deviceN`. Proposed: Linux's.
3. **New `board.yaml` fields:** `uart:` `rts_pin`, `cts_pin`, `de_pin`, `rx_buffer`; `pwm:` a list of outputs; free ADC pins.
4. **New Linux ioctls:** `TIOCSRS485`, `TIOCGICOUNT`, `FIONREAD` on a UART, `I2C_TIMEOUT`.

## USB: figures after (2026-12-26, against commit 3f659dc6)

`esp_tinyusb`, `espressif/tinyusb`, `usb_phy` and `esp_hal_usb`'s compiled files give no section to the CardPuter, T-Embed and Guition images. The heap is not in the table: the event queue and the mutexes moved from static memory to it, about 400 B, computed.

| Board | Static RAM (`.data`, `.bss`) | Flash sections | Image before / after | Commit |
| --- | --- | --- | --- | --- |
| CardPuter | -1088 B | -13900 B | 1200256 / 1186016 | b21be5c2 |
| T-Embed | -1072 B | -14036 B | 1236064 / 1221696 | b21be5c2 |
| Guition | -1408 B | -19032 B | 1069584 / 1049760 | 93323b1d |

MTP on the CardPuter, a 5 MB file at b21be5c2: 207 KB/s written, 121 KB/s read; on the Guition at 93323b1d about 380 KB/s both ways. Neither was measured before the change.

### USB: what the controllers can do, what ESP-IDF's components offered, what ours does

Offered means `esp_tinyusb` 2.2.0 and `usb_phy`. "TinyUSB" in the last column means the class is in `third_party/tinyusb` and only needs its descriptor, a switch in `tusb_config.h` and a DuneOS front. Sizes are estimates in lines of C, tests apart.

The full-speed controller has 5 IN endpoints, the control one included, on both chips. The shell (2) and MTP (2) use them all: **any other class with an IN endpoint replaces MTP, it does not come beside it**. The ESP32-P4's high-speed controller has 8.

| Function | Offered | Ours | Missing, and room for it |
| --- | --- | --- | --- |
| Serial port (CDC-ACM) | 1 or 2 ports | 1, `/dev/ttyGS0` | a second port replaces MTP: 80 lines, the state of `drv_usb_cdc.c` becomes one per port |
| Back-pressure on what the PC sends | no | no: past 512 bytes unread, bytes are dropped | leave the packet in the endpoint until there is room: 30 lines. Worth doing first |
| Break, modem lines, serial state to the PC | callbacks | the rate and DTR, for the reset touch | 40 lines, through termios |
| USB drive (MSC) | SD and flash, two at once, formatting | SD, one, with finite waits; off on every board | flash: not wanted, it is LittleFS |
| MTP | no | yes | a task of its own, so that a slow card does not silence the shell: 150 lines |
| Keyboard, mouse, gamepad (HID) | yes | no | TinyUSB; 150 lines with `/dev/hidg0`, as Linux |
| MIDI | yes | no | TinyUSB; 100 lines |
| Network (NCM; ECM, RNDIS) | yes | no | TinyUSB; 250 lines for a `usb0` interface, and about 10 KB of RAM |
| Vendor class, WebUSB | vendor class | no | TinyUSB; 120 lines, and a BOS descriptor in `usb_desc.c` |
| DFU, DFU runtime | yes | no; the 1200-baud touch and `reboot download` do its work | runtime: 40 lines, no endpoint |
| Bluetooth controller (BTH) | yes | no | needs a Bluetooth stack first |
| Audio, video | no | no | TinyUSB; 400 lines each. The isochronous endpoint takes most of the 1024-byte FIFO |
| Isochronous transfers, double buffers | no class used them | no | the TinyUSB driver has them; nothing to add before audio |
| Classes chosen at run time | descriptors given at start | fixed by the build | `usb_desc.c` is a constant table: 100 lines to build it at start; it is what choosing HID or MTP at boot needs |
| Suspend and resume | callbacks | seen by TinyUSB: output is dropped while suspended; nothing sleeps | 40 lines, and a link with the wake locks |
| Remote wake-up | `tinyusb_remote_wakeup()` | announced to the PC, as before, never used | one call to `tud_remote_wakeup()`, 15 lines |
| VBUS detection | on a GPIO, for a self-powered device | no: the session is always valid | 30 lines, and a pin in `board.yaml` |
| Stop and restart without a reboot | uninstall | no | `duneos_hal_usb_otg_stop()` exists; 60 lines to end the task and the classes |
| External PHY, OTG pins, low speed | yes | no | 50 lines; no board has one |
| ESP32-P4 high-speed port, 480 Mbit/s | yes | no | its PHY and its clock, 512-byte packets, a second set of descriptors: 250 lines. No bench board uses it |
| Two controllers at once (P4) | yes | no | see below |
| Host mode | not here: ESP-IDF's separate `usb` component | no | TinyUSB has a host for this controller: 300 lines for the port, then each class (keyboard, drive, serial) 100 to 200. Needs 5 V on the connector |
| A start that fails or crashes | no | mode B, crash guard | none |

What does not leave room today:

- `duneos/hal_usb.h` knows one controller, and only as a device. A second port or host mode needs a port number and a role in `duneos_hal_usb_otg_start()`, `_intr()` and `_stop()`: three signatures, one caller each.
- `usb_desc.c` places one function after the serial port, and `tusb_config.h` counts 5 endpoints and 4 interfaces.
- `usbd_app_driver_get_cb()` hands TinyUSB the MTP class alone; a second class of our own makes it an array.

TinyUSB's own classes, the OS layer (`tusb_osal.h`) and the P4's cache handling need no change.

### USB-Serial/JTAG: what the port can do, what ESP-IDF offered, what ours does

Only the Guition's USB mode B opens the port today. Its image is 1049760 B at 93323b1d and 1041008 B at f10e976b, its static RAM 64 B larger; the 256-byte ring is taken from the heap at the open.

| Function | ESP-IDF 6.1.1 | Ours (`duneos/hal_usj.h`) | Missing, and room for it |
| --- | --- | --- | --- |
| Bytes both ways | two rings, sizes chosen by the caller | a receive ring of 256 B, the write fills the FIFO itself | a transmit ring, so that a writer does not wait: 60 lines |
| The PC sends faster than the shell reads | the bytes are dropped | the PC waits | none |
| No PC reads | every write waits its timeout | 50 ms once, then no wait until it reads again | none |
| Is a PC there | `usb_serial_jtag_is_connected()`, from the frame interrupt | no | 15 lines, one function more |
| Wait until everything is sent | yes | no | 15 lines, one function more |
| Blocking read, `select()` | yes | `duneos_hal_usj_readable()`, polled by the terminal | a wake-up from the interrupt: 30 lines |
| Close, memory given back | uninstall | no, open until the restart | 20 lines |
| Kept alive in light sleep | a lock, where the chip can | no | 20 lines, with the wake locks |
| JTAG, the reset by DTR and RTS | hardware | hardware | none |
| `/dev/console` and its registration | yes | still ESP-IDF's files, their reads and writes served by ours | leaves with `esp_vfs` |

## Console, log and FAT: what ESP-IDF's components offered, what ours do (2026-12-27)

Commit 85071863 against b8908a86, from the ELFs. `libfatfs`, `libvfs`, `libesp_stdio`, `libesp_driver_uart`, `libesp_driver_usb_serial_jtag` and `libesp_ringbuf` give no section to any of the four images.

| Board | Image before / after | Start of the heap | IRAM code before / after |
| --- | --- | --- | --- |
| CardPuter | 1136416 / 1123600 | 1056 B lower | 55607 / 55051 |
| T-Embed | 1171872 / 1158928 | 1040 B lower | 63675 / 63151 |
| Guition | 1039216 / 1019856 | 1104 B lower | 64420 / 63780 |
| KinCony A16 (no SD card) | 1056480 / 1042096 | 848 B lower | 55899 / 55435 |

Sizes in the table below are estimates in lines of C, tests apart.

| Function | ESP-IDF 6.1.1 | Ours | Missing, and room for it |
| --- | --- | --- | --- |
| Console on a UART, on USB Serial/JTAG, or none | yes | yes | none |
| The same text on two ports at once | up to 10 "sinks" | the console, and the USB port beside it | none wanted |
| Console on the ROM's USB port (`usb_cdc`) | yes, but not beside TinyUSB | no, refused at compile time | no board uses it |
| `poll()` on the console mixed with sockets and devices | `select()` over everything | `select()` on the console alone, as before | a `poll` member and a wake-up from the two ports: 60 lines |
| Terminal settings (`tcsetattr`) on the console | an option, off | through the terminal of the shell on it | none |
| Console over JTAG (semihosting) | yes | no | not wanted |
| Log levels, by tag | any number of tags, a cache and a list on the heap | the default level and 4 tags, no heap | a larger table |
| Log while two tasks write | the second waits for a mutex, 10 ms at most, then the line is lost | the second writes a line of 47 characters | none |
| Colours, wall-clock times, binary log | options, off | no | not wanted |
| Errors and warnings of ESP-IDF in `dmesg` | no | yes | info lines: only those of the start |
| FAT12, FAT16, FAT32, long names | yes | yes | none |
| exFAT (cards over 32 GB as sold) | an option, off | no | `FF_FS_EXFAT 1`: a few KB of flash. Cards over 32 GB do not mount without it, unless reformatted |
| Names in UTF-8 | an option, off: code page 437 | code page 437 | `FF_LFN_UNICODE 2`; names with accents already on a card change |
| Fast seek, volume label, `ftruncate` | options, or offered by its `vfs_fat.c` | no | `ftruncate`: 15 lines; the others are options of FatFs |
| Sectors of 4096 bytes, wear levelling on flash | yes | no | not wanted: internal flash is LittleFS |
| Trim: telling the card which sectors are free | yes, on SDMMC | no | needs an erase in `duneos_sd_medium_t`: 40 lines |

## Ethernet: figures of the build (2026-12-26, KinCony A16)

| Build | image, bytes | `.flash.text` + `.rodata` | `.dram0.data` + `.bss` | `.iram0.text` |
| --- | --- | --- | --- | --- |
| 8c9e06b4: `esp_eth` and `esp_netif` | 1056096 | 980226 | 54291 | 55899 |
| ede3a079: `esp_eth` under the interface registry | 1046080 | 970206 | 54099 | 55899 |
| 995d6c57: `hal_eth.c` on `emac_ll.h` | 998912 | 923446 | 54015 | 55643 |

Heap while the port runs, computed: 12672 B of buffers and descriptors (995d6c57: 8064 B), a 3072 B stack and about 700 B of task, semaphores and mutexes, against 10880 B, a 4096 B receive task, its link timer and objects, and ESP-IDF's event loop (4096 B of stack on this board) when WiFi has not started it. `ifconfig eth0 down` gives the buffers back.

Measured on the board, `MemFreeBytes` at rest with the link up: 125852 with `esp_eth` and `esp_netif`, 126244 on the registry, 135916 with `hal_eth.c` of 995d6c57 (142252 with `eth0` down). The larger receive ring takes 4608 B of it: 131308 with 40ea0398, and 129380 after two, six and ten downs and ups alike.

One connection, then four, downloading from a public server 24 ms away (KB/s; the server varies from run to run):

| Build | receive ring | TCP window | one | four | lost frames |
| --- | --- | --- | --- | --- | --- |
| `esp_eth` on the registry (ede3a079) | 10 x 512 B | 2880 | 68 | 136 | not counted |
| 995d6c57 | 16 x 256 B | 2880 | 83 | 109 | 196, some counted twice |
| 7ee23f29 | 16 x 256 B | 5760 | 58 | 124 | 915, some counted twice |
| 40ea0398, window commit reverted | 32 x 256 B | 2880 | 65, 66 | 158 | 0 |
| 40ea0398 | 32 x 256 B | 5760 | 146, 152 | 171 | 0, then 2 |

### Ethernet: what the hardware can do, what ESP-IDF offered, what ours does (2026-12-26)

Sizes are estimates in lines of C, tests apart. Nothing here is planned before a board or an app asks for it, but for the first three rows.

| Function (ESP32's EMAC unless named) | ESP-IDF 6.1.1 | Ours | Missing, and room for it |
| --- | --- | --- | --- |
| 100 and 10 Mbit/s, full and half duplex, by negotiation | yes | yes; only 100 full has run on a board, the others on the PC against a fake PHY | a run on a 10 Mbit/s or half-duplex port |
| Pause frames (802.3x) | `ETH_SOFT_FLOW_CONTROL`, off by default | no, and not advertised | 40 lines: a `pause` field in `eth_phy_link_t`, two advertisement bits, `emac_ll_pause_frame_enable` at a low and a high mark of the ring. It would stop the last losses with no RAM, if the switch obeys |
| Frames lost counted | no | yes, in `ifconfig` | bad checksums are dropped unseen by the FIFO, in both |
| Receive checksums (IP, TCP, UDP, ICMP) | yes | yes | none |
| Transmit checksums inserted by the MAC | by descriptor flags, a raw command | no, lwIP computes them | 10 lines in the ring, plus lwIP's per-interface switch; needs transmit store and forward |
| Multicast | exact filters, 8 addresses, or all | all received, IPv4 groups kept by the driver | exact filters: 30 lines and lwIP's `igmp_mac_filter`; `wanted()` must change the day IPv6 comes |
| Promiscuous mode, another MAC address | yes | no | 10 lines each in `hal_eth.c`; `duneos/hal_eth.h` has no call for them |
| Forced speed or duplex, loopback, PHY registers from an app | yes | no | 40 lines in `eth_phy.c`; same remark on the seam |
| PHY address found by a scan, PHY reset pin | yes | no: the address comes from `board.yaml` | 15 lines; the pin needs a `board.yaml` field |
| KSZ80xx, RTL8201, IP101 | chip identifier, vendor speed register | standard registers, never run on such a chip | an `eth_phy_chip_t` of 20 lines each if one needs it |
| Clock from outside on GPIO0 | yes | yes, never run on a board | a board |
| Clock out on GPIO16, GPIO17 | yes | yes, GPIO17 run | none |
| Clock out on GPIO0 | yes, through `esp_clock_output` | refused at compile time | 20 lines; no reason to: the erratum holds for it too |
| MII (18 wires) | yes | no | 60 lines, pads and clocks; no board known |
| Controller switched off by software, memory given back | driver uninstall | `ifconfig eth0 down`: buffers freed, PHY powered down, clock kept | stopping the PLL: 5 lines |
| Wake on a magic packet | registers only, no function | no | 60 lines and a sleep mode that keeps the EMAC and its clock running |
| Energy-efficient Ethernet | no | no | registers are there; the LAN8720A cannot do it |
| IEEE 1588 timestamps | ESP32-P4 and S31 only; the ESP32 has none | no | the descriptor keeps the four words they use |
| Jumbo frames | no | no, frames end at 1518 bytes | not wanted: RAM |
| Code in IRAM during a flash write | `ETH_IRAM_OPTIMIZATION`, interrupt in IRAM always | no, frames wait in the ring, then are lost and sent again | not wanted: no interrupt in IRAM |
| ESP32-P4: same MAC, 10 and 100 | yes | no | pads, clock from the MPLL, and in `ll_emac_ring.h` descriptors of 64 bytes and cache write-back: it has no room for these today, about 60 lines |
| ESP32-S31: 1000 Mbit/s over RGMII | yes | no | as the P4, plus registers 9 and 10 in `eth_phy.c` (30 lines); `eth_phy_link_t` can already say 1000 |
| Ethernet over SPI, several ports | yes | one port, `duneos/hal_eth.h` | a second backend implements the same header; two ports in one image would need an instance argument in it |

## Cryptography and eFuse: figures of the build (2026-12-27)

"Before" is main at 7de3918d with ESP-IDF's `mbedtls`, `wpa_supplicant` and `efuse`; "after" has their replacements (`hal_crypto.c`, `hal_efuse.c`, `platform/esp_idf/wpa_supplicant`): 3814049c, and da882707 on the Core. Both sides carry the same WiFi time probe.

| Board | Kernel image before / after | Flash | Data and bss | IRAM |
| --- | --- | --- | --- | --- |
| M5Stack Core | 1107408 / 995472 | -110931 | -400 | 0 |
| T-Embed | 1237552 / 1123280 | -112738 | -853 | -144 |
| CardPuter | 1201808 / 1087568 | -112537 | -989 | -144 |

| Name | flash | DRAM | IRAM | source | date | commit |
| --- | --- | --- | --- | --- | --- | --- |
| `libtfpsacrypto.a, CardPuter, before` | 105793 | 572 | 80 | map | 2026-12-27 | 7de3918d |
| `libwpa_supplicant.a, CardPuter, before` | 79557 | 1715 | 0 | map | 2026-12-27 | 7de3918d |
| `libefuse.a, CardPuter, before` | 2668 | 416 | 10 | map | 2026-12-27 | 7de3918d |
| `libwpa_supplicant.a with its cryptography, CardPuter, after` | 80335 | 1731 | 0 | map | 2026-12-27 | 3814049c |
| `crypto_p256.c, in the line above` | 8545 | 0 | 0 | map | 2026-12-27 | 3814049c |
| `hal_crypto.c, CardPuter, after` | 1157 | 24 | 0 | map | 2026-12-27 | 3814049c |
| `hal_efuse.c, CardPuter, after` | 347 | 0 | 10 | map | 2026-12-27 | 3814049c |
| `libefuse.a, CardPuter, after: the field tables` | 1796 | 0 | 10 | map | 2026-12-27 | 3814049c |

Joining a WPA2 network with the M5Stack Core: 945.5 to 949.3 ms before (four rounds, a fifth took 1099.4), 953.5 and 955.2 ms after (two rounds). The key made from the passphrase takes 265.7 ms, then 283.6. Free heap at rest: 90828 B, then 93848.

With the CardPuter: 40.6 to 42.0 ms before, 31.2 to 32.9 after, five rounds each, with neither a search for the network nor a key to make in either image. Free heap at rest: 154084 B, then 157060. WPA3 has not been timed on a board.

### Cryptography: what the hardware can do, what ESP-IDF offered, what ours does

| Function | Hardware | ESP-IDF | Ours | Missing, who wants it, room |
| --- | --- | --- | --- | --- |
| SHA-1, SHA-256 | all; the ESP32's engine cannot take a state back | yes, with DMA, software beside it on the ESP32 | the engine, block by block, without DMA; software on the ESP32 | long files by DMA: 80 lines, behind `duneos_hal_sha_blocks` |
| SHA-384, SHA-512 | ESP32, S3, P4 | yes | no | 30 lines, and a wider state in `hal_crypto.h`; TLS and SSH |
| AES, keys of 128 and 256 bits | all | yes | one block at a time | none for WiFi, whose data frames the radio encrypts itself |
| AES, 192 bits | ESP32 | yes | no | not wanted: no other chip has it |
| AES modes: CBC, CTR, GCM, CCM, XTS | DMA on S3, C3, P4; GCM on the P4 | yes | hostap's software over our block (CBC, CTR, CMAC, CCM, GCM, SIV, key wrap), for the WiFi supplicant only; no XTS | by DMA: 200 lines, for TLS and SSH. Room: a call with a length and a mode |
| P-256: multiplication, addition | P4 | the P4's engine, else software helped by the big number engine | `p256-m` in constant time, on the CPU | the P4's engine: 150 lines, behind `crypto_p256.c` |
| Other curves: P-384, P-521, 25519, Brainpool | P-384 on the P4 | yes, software | no | a second library: SAE-PK below, TLS, SSH |
| Big numbers, RSA to 4096 bits (3072 on the C3) | all | yes | no | 200 lines for the engine; TLS certificates |
| HMAC and RSA signature with a key sealed in the eFuse | S3, C3, P4 | yes | no | needs a key burnt in the chip, which DuneOS never does |
| ECDSA engine, sealed keys | P4 | yes | no | same |

**Better:** no lock, interrupt or DMA channel, so two cores work side by side and a task killed in the middle leaves nothing taken; the keys are erased from the engine and from memory after use; the build refuses P-256 code with a branch on a secret.

### WiFi security: what the supplicant did, what it does

| Function | Before | Ours | Missing, who wants it, room |
| --- | --- | --- | --- |
| WPA, WPA2 and WPA3 personal, station and access point; protected management frames | yes | yes | none |
| Open network with encryption (OWE), station | yes | yes, never run against a real access point | such an access point |
| SAE-PK, access point key on P-256 | yes | yes, never run against a real access point | such an access point |
| **SAE-PK, key on P-384 or P-521** | yes | **no: the access point is refused. The one loss** | the second curve library above |
| WPA-Enterprise (EAP), for schools and companies | configured, but no caller, so not in the image | no, **planned with TLS** | hostap's `eap_peer`, 41 to 57 KB of object code, and a TLS library behind hostap's `tls.h`: about 100 KB of flash and 40 KB of heap a session (estimates). The files are named in `platform/esp_idf/wpa_supplicant/CMakeLists.txt` |
| WPS | no caller, not in the image | no | about 27 KB of object code and the arithmetic of DH group 5 |
| Fast roaming (802.11r) | off | no | 5 KB and 224 B of RAM: `wpa_ft.c` |
| OWE as an access point, WPA3 192 bits, DPP, 802.11k and v | off | no; the build refuses the options | nobody asked |

### eFuse

| Function | Hardware | ESP-IDF | Ours | Missing, who wants it, room |
| --- | --- | --- | --- | --- |
| Read a field, the chip's package, whether the flash is encrypted, the error flags | all | yes | yes | none |
| Read a whole block, a key's purpose, the secure version | all | yes | no | 40 lines; nobody asks |
| Write a field, a key, a protection | all | yes | **never**: the function does not exist, and a caller of it does not link | not wanted: a write cannot be undone |

### The WiFi companion: what esp_hosted offered, what ours does (2026-12-27)

`src/drivers/net/hosted` against esp_hosted 2.11.7 and esp_wifi_remote 1.6.5, for an ESP32-C6 with their firmware 2.3.2 to 2.11.7. Read from the sources; the board figures are open.

| Feature | esp_hosted | Ours |
| --- | --- | --- |
| Station: scan, join, signal, address | yes | yes |
| Access point | yes | yes, on the simulated companion only so far |
| Station and access point at once | yes | yes, the same |
| Raw 802.11 frames | no | no: no version of the firmware has them |
| Power save of the radio | yes | the request exists, nobody asks for it |
| Bluetooth over the same link | yes (HCI) | no; its frames are dropped. Room: `on_frame()` in `hosted.c` |
| WPA3, OWE | yes | what the firmware chooses by itself; no setting |
| Enterprise networks, WPS, country, wake-up time, neighbour reports | yes | no |
| Firmware update | yes, at any moment | yes, only once an update was begun |
| Several frames in one read | yes | yes |
| Several frames in one write | no | no |
| Frame checksum | yes | no: SDIO has its own on every block, and the firmware leaves it off |
| Power save of the host (deep sleep, wake by the companion) | yes | no |
| SPI, UART, SPI half duplex | yes | no: SDIO alone. Room: `hosted_port_t` |
| A companion that restarts by itself | the WiFi is lost until the next start | noticed by its counters, told as a lost connection, set up again by the next scan or connection |
| A companion that stays silent | a restart of the board, or nothing, by choice | a growing pause between resets |
| A failed transfer | the driver restarts the link | its frames are lost, the link stays; three in a row end it |
| Tasks and stacks | six and 28672 B, and the event loop's 2304 B | two and 6656 B; the second goes with ESP-IDF's controller driver |
| Aggregated frames (A-MPDU) on the companion | off, and the P4's small buffers sent to it | the same values, to compare one thing at a time; the C6 has the memory for more |

### The SDMMC controller: what ESP-IDF's driver offered, what ours does (2026-12-27)

`hal_sdmmc.c`, `sd_native.c` and `sdio_card.c` against `esp_driver_sdmmc` and `sdmmc` of ESP-IDF 6.1.1, on the ESP32-P4. In no image yet; checked on a simulated controller.

| Feature | ESP-IDF | Ours |
| --- | --- | --- |
| Two slots, a card and a chip | yes; whoever asks first, and the common clock divider changes with the slot | yes; a slot waits for one transfer of the other at most, and no clock register changes |
| 1 and 4 lines, 400 kHz to 40 MHz | yes | yes |
| 50 MHz | no (40) | no. Room: `LL_SDMMC_HOST_DIV`, once measured |
| 8 lines, eMMC | yes | no: no board has one. Room: `duneos_sdmmc_slot_t` |
| 1.8 V signalling: SDR50, DDR50, SDR104 | yes | no: the supply of the card's lines is not ours to change on the Guition. CMD11 is never sent |
| Sampling phase and delay lines | yes, a setting | the default phase, as every board uses |
| Transfers from PSRAM | yes | yes |
| A buffer that is not whole cache lines | refused above 512 B, or copied through a buffer made for it | copied, 4 KB at a time |
| Length of one transfer | any | 32 KB |
| Card detect and write protect pins | yes | no: no board wires them. Room: `duneos_sdmmc_slot_t` |
| A card that stores | the controller's lock is held between two status commands only | the same; other commands pass while it stores |
| An error met while storing | the answer to the automatic CMD12 is dropped; the next status command has lost it | read, and the write is tried again |
| Commands a slot may send | all | a list per slot, checked last before the wire |
| Interrupt of an SDIO card | a call that waits, so a task | a callback from the interrupt, once per request |
| SDIO: several functions, the card's own description (CIS), any block size | yes | one function at a time, no CIS, blocks of 512 B |
| Power domains, light sleep | yes | no. Room: `controller_up()` |
