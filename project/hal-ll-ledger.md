# Hardware layer ledger: what each ESP-IDF driver costs, and the order of the stages

Ledger of HAL-LL-01 ([spec](../specs/SPEC-hal-ll-01.md), [ADR 085](../docs/adr/085-hardware-layer-on-ll-headers.md)). It records, for the four bench boards, what the ESP-IDF `esp_driver_*`, `esp_hal_*` and `esp_adc` archives and each `hal_*.c` object put in the image, and orders the stages that remove them by the RAM they return, the M5Stack Core first.

Every figure is `| name | flash | DRAM | IRAM | source | date | commit |`, in bytes, with `source` either `map` (the linker map of the board's kernel, read by `python3 tools/dbt.py deps report --board <board>`) or `measured` (a run, or `size` on an object). A figure that was not taken reads `not measured`. `tools/dbt/tests/test_hal_ll_ledger.py` fails a figure with no source, date or commit.

The commit of a row is the commit the image was built from. The figures of this cycle are of the CardPuter, built by the builder on ESP-IDF 6.1.1; the other three boards' kernels are built by the orchestrator (see "What the orchestrator fills in").

## Is the LEDC driver in the T-Embed and Core images?

The LEDC driver is in the T-Embed and Core images before LL-1, though nothing calls it there. `hal_pwm.c` is compiled under `CONFIG_DUNEOS_DRV_BACKLIGHT`, which `tools/duneos-bspgen.py` sets for every board that declares `display.bl_pin` (`duneos-bspgen.py`, "CONFIG_DUNEOS_DRV_BACKLIGHT=y"), whatever the backlight mode. The T-Embed's backlight is a `pulse` (AW9364) and the Core's a `switch`, so `duneos_hal_pwm_init` is never called, but the kernel archive is linked whole (`WHOLE_ARCHIVE`, `kernel/duneos_kernel/CMakeLists.txt`), so `hal_pwm.o` and the driver it calls came along. This is by construction, not read from a T-Embed or Core map (those are not built in this cycle). After LL-1, `esp_driver_ledc` is no longer a requirement of the kernel: no board's image carries the LEDC driver, and the CardPuter's map confirms it (`libesp_driver_ledc.a` is a link input with no member in the image).

## LL-1 against the criteria of AC12 (CardPuter)

| Criterion | Before (LEDC driver, same tree) | After (`ledc_ll`) | State |
| --- | --- | --- | --- |
| `libesp_driver_ledc.a` in the map | upper bound 19184 B of text, 8 B data, 48 B bss before the link | no member in the image | met, from the CardPuter map |
| static DRAM + IRAM of the image | not measured: build with `DUNEOS_HAL_PWM_BACKEND=idf` | `size` of the shipped ELF: data 214539, bss 2249666 (text 1002466 includes IRAM and flash code) | the comparison is the orchestrator's |
| heap taken by `duneos_hal_pwm_init` | one `heap_caps_calloc` of the driver's per-speed-mode context (`ledc.c:420`), size not measured | none: `hal_pwm.c` allocates nothing | the "not higher" half holds by construction; the figure is the orchestrator's |
| median idle INTERNAL free over 3 boots | not measured | not measured | board run, `tests/board/hal-ll-pwm.yaml` |
| flash growth | not measured | `hal_pwm` 1193 B of flash, 7 B of DRAM, plus the thin layer's inline code | the comparison is the orchestrator's (at most 1 KiB) |

## What the stages can win back on the M5Stack Core

ESP-IDF 6.1.1 costs the Core 2576 B of heap, which the port is expected to win back. Nothing below is measured on the Core: it is an estimate from the code, labelled as such, to be replaced by a heap figure taken before and after each stage on the board.

| Stage | What leaves on the Core | Estimate | Basis |
| --- | --- | --- | --- |
| LL-1 PWM (delivered) | the LEDC driver, which nothing calls on the Core | static only, about 56 B of DRAM at most plus what the link keeps of its 19 KB of text; no heap (never initialised) | `size` of `libesp_driver_ledc.a` |
| LL-6 UART | the driver's context, a 256 B ring buffer (`hal_uart.c` default) and 5 semaphores, per port | about 1 KiB if the console port can leave ESP-IDF's driver; the Core's UART0 console may keep it | `uart.c:1953-1978`, `hal_uart.c:18`; estimated |
| LL-4 RMT | channel contexts, interrupt refill queue and semaphores of the strip channel | about 0.5 to 1 KiB | `hal_ledstrip.c`; estimated |
| LL-5 I2C | the bus context, 2 semaphores and 1 queue (`i2c_master.c:1086-1093`) | about 0.5 KiB per bus | estimated |
| LL-2 ADC, LL-3 PCNT | nothing: the Core uses neither | 0 | boards table of the spec |
| LL-7 GPIO | nothing while SPI, SDSPI and the display use the driver | 0 | spec section 3 |
| LL-8 I2S | contexts only | not applicable, the Core has no I2S user | spec |

The three stages that touch the Core (LL-4, LL-5, LL-6) add up to about 2 to 3 KiB on this estimate, the order of the 2576 B, and only if the console UART can leave the driver. LL-1 returns a few tens of bytes of static RAM on the Core and none of the heap. That is the plain answer: the 2576 B are not won by this cycle.

## Order of the later stages, by RAM returned (Core first)

1. LL-6 UART, then LL-4 RMT, then LL-5 I2C (the three that return heap on the Core); LL-4 to LL-6 wait for OSAL-05 stage D.
2. LL-2 ADC and LL-3 PCNT return RAM on the CardPuter and the T-Embed only; they may start before OSAL-05 is finished.
3. LL-7 GPIO only if this ledger shows the ESP-IDF GPIO driver can leave an image (it cannot while SPI, SDSPI and the display use it); LL-8 I2S last.

## Figures: CardPuter (ESP32-S3, image with the PWM on `ledc_ll`)

Static bytes of each archive and of each `hal_*.c` object, read from the linker map of `build-m5stack-cardputer/duneos.map` by `python3 tools/dbt.py deps report --board m5stack-cardputer`. `libesp_driver_ledc.a` puts no byte in this image.

| Name | flash | DRAM | IRAM | source | date | commit |
| --- | --- | --- | --- | --- | --- | --- |
| `libesp_driver_ledc.a` | 0 | 0 | 0 | map | 2026-12-24 | 70c0fdb3 |
| `libesp_adc.a` | 3984 | 18 | 0 | map | 2026-12-24 | 70c0fdb3 |
| `libesp_driver_dma.a` | 7361 | 12 | 780 | map | 2026-12-24 | 70c0fdb3 |
| `libesp_driver_gpio.a` | 8815 | 36 | 333 | map | 2026-12-24 | 70c0fdb3 |
| `libesp_driver_i2c.a` | 13149 | 28 | 0 | map | 2026-12-24 | 70c0fdb3 |
| `libesp_driver_i2s.a` | 10850 | 24 | 0 | map | 2026-12-24 | 70c0fdb3 |
| `libesp_driver_rmt.a` | 10564 | 89 | 0 | map | 2026-12-24 | 70c0fdb3 |
| `libesp_driver_sdspi.a` | 4752 | 17 | 0 | map | 2026-12-24 | 70c0fdb3 |
| `libesp_driver_spi.a` | 14469 | 159 | 0 | map | 2026-12-24 | 70c0fdb3 |
| `libesp_driver_uart.a` | 12896 | 333 | 0 | map | 2026-12-24 | 70c0fdb3 |
| `libesp_driver_usb_serial_jtag.a` | 2009 | 73 | 118 | map | 2026-12-24 | 70c0fdb3 |
| `libesp_hal_ana_conv.a` | 3608 | 9 | 0 | map | 2026-12-24 | 70c0fdb3 |
| `libesp_hal_clock.a` | 489 | 0 | 0 | map | 2026-12-24 | 70c0fdb3 |
| `libesp_hal_dma.a` | 1997 | 12 | 281 | map | 2026-12-24 | 70c0fdb3 |
| `libesp_hal_gpio.a` | 2314 | 0 | 0 | map | 2026-12-24 | 70c0fdb3 |
| `libesp_hal_gpspi.a` | 3905 | 0 | 0 | map | 2026-12-24 | 70c0fdb3 |
| `libesp_hal_i2c.a` | 1503 | 0 | 0 | map | 2026-12-24 | 70c0fdb3 |
| `libesp_hal_i2s.a` | 2335 | 0 | 0 | map | 2026-12-24 | 70c0fdb3 |
| `libesp_hal_ledc.a` | 36 | 0 | 0 | map | 2026-12-24 | 70c0fdb3 |
| `libesp_hal_mspi.a` | 628 | 36 | 5361 | map | 2026-12-24 | 70c0fdb3 |
| `libesp_hal_pmu.a` | 309 | 0 | 0 | map | 2026-12-24 | 70c0fdb3 |
| `libesp_hal_rmt.a` | 449 | 0 | 0 | map | 2026-12-24 | 70c0fdb3 |
| `libesp_hal_security.a` | 2243 | 0 | 0 | map | 2026-12-24 | 70c0fdb3 |
| `libesp_hal_systimer.a` | 0 | 29 | 704 | map | 2026-12-24 | 70c0fdb3 |
| `libesp_hal_uart.a` | 1130 | 0 | 0 | map | 2026-12-24 | 70c0fdb3 |
| `libesp_hal_usb.a` | 547 | 0 | 0 | map | 2026-12-24 | 70c0fdb3 |
| `hal_adc` | 328 | 0 | 0 | map | 2026-12-24 | 70c0fdb3 |
| `hal_flash` | 136 | 0 | 0 | map | 2026-12-24 | 70c0fdb3 |
| `hal_gpio` | 577 | 1 | 0 | map | 2026-12-24 | 70c0fdb3 |
| `hal_heap_map` | 1448 | 9 | 0 | map | 2026-12-24 | 70c0fdb3 |
| `hal_i2c` | 751 | 0 | 0 | map | 2026-12-24 | 70c0fdb3 |
| `hal_i2s` | 1511 | 22 | 0 | map | 2026-12-24 | 70c0fdb3 |
| `hal_ir` | 766 | 28 | 0 | map | 2026-12-24 | 70c0fdb3 |
| `hal_ledstrip` | 892 | 80 | 0 | map | 2026-12-24 | 70c0fdb3 |
| `hal_logic` | 589 | 12 | 0 | map | 2026-12-24 | 70c0fdb3 |
| `hal_lwip_dhcps` | 1458 | 136 | 0 | map | 2026-12-24 | 70c0fdb3 |
| `hal_lwip_glue` | 5 | 0 | 0 | map | 2026-12-24 | 70c0fdb3 |
| `hal_pwm` | 1193 | 7 | 0 | map | 2026-12-24 | 70c0fdb3 |
| `hal_random` | 15 | 0 | 0 | map | 2026-12-24 | 70c0fdb3 |
| `hal_spi` | 405 | 0 | 0 | map | 2026-12-24 | 70c0fdb3 |
| `hal_time` | 29 | 0 | 0 | map | 2026-12-24 | 70c0fdb3 |
| `hal_uart` | 587 | 0 | 0 | map | 2026-12-24 | 70c0fdb3 |
| `hal_wifi` | 3087 | 28 | 0 | map | 2026-12-24 | 70c0fdb3 |

### Figures: CardPuter, the LEDC driver before LL-1 (upper bound)

The previous backend's archive, summed before the link drops what is unused: `size` of `libesp_driver_ledc.a` built by this tree (text 19184, data 8, bss 48). The image figure of the base is the orchestrator's (the comparison build, see below). The 375 B of IRAM of `ledc_hal_iram` quoted by `specs/SPEC-ram-04-s3-iram-and-dcache.md` is not in this image any more: `libesp_hal_ledc.a(ledc_hal_iram)` is dropped by the link (`libesp_hal_ledc.a` is 36 B).

| Name | flash | DRAM | IRAM | source | date | commit |
| --- | --- | --- | --- | --- | --- | --- |
| `libesp_driver_ledc.a (archive text+data+bss, before link)` | 19184 | 56 | not measured | measured | 2026-12-24 | 70c0fdb3 |

## Figures: T-Embed (ESP32-S3)

Not built in this cycle: the kernel of this board, and its map, are the orchestrator's (command in the table of the commands below).

| Name | flash | DRAM | IRAM | source | date | commit |
| --- | --- | --- | --- | --- | --- | --- |
| `libesp_driver_ledc.a` | not measured | not measured | not measured | - | - | - |
| `libesp_adc.a` | not measured | not measured | not measured | - | - | - |
| `libesp_driver_dma.a` | not measured | not measured | not measured | - | - | - |
| `libesp_driver_gpio.a` | not measured | not measured | not measured | - | - | - |
| `libesp_driver_i2c.a` | not measured | not measured | not measured | - | - | - |
| `libesp_driver_i2s.a` | not measured | not measured | not measured | - | - | - |
| `libesp_driver_rmt.a` | not measured | not measured | not measured | - | - | - |
| `libesp_driver_sdspi.a` | not measured | not measured | not measured | - | - | - |
| `libesp_driver_spi.a` | not measured | not measured | not measured | - | - | - |
| `libesp_driver_uart.a` | not measured | not measured | not measured | - | - | - |
| `libesp_driver_usb_serial_jtag.a` | not measured | not measured | not measured | - | - | - |
| `libesp_hal_ana_conv.a` | not measured | not measured | not measured | - | - | - |
| `libesp_hal_clock.a` | not measured | not measured | not measured | - | - | - |
| `libesp_hal_dma.a` | not measured | not measured | not measured | - | - | - |
| `libesp_hal_gpio.a` | not measured | not measured | not measured | - | - | - |
| `libesp_hal_gpspi.a` | not measured | not measured | not measured | - | - | - |
| `libesp_hal_i2c.a` | not measured | not measured | not measured | - | - | - |
| `libesp_hal_i2s.a` | not measured | not measured | not measured | - | - | - |
| `libesp_hal_ledc.a` | not measured | not measured | not measured | - | - | - |
| `libesp_hal_mspi.a` | not measured | not measured | not measured | - | - | - |
| `libesp_hal_pmu.a` | not measured | not measured | not measured | - | - | - |
| `libesp_hal_rmt.a` | not measured | not measured | not measured | - | - | - |
| `libesp_hal_security.a` | not measured | not measured | not measured | - | - | - |
| `libesp_hal_systimer.a` | not measured | not measured | not measured | - | - | - |
| `libesp_hal_uart.a` | not measured | not measured | not measured | - | - | - |
| `libesp_hal_usb.a` | not measured | not measured | not measured | - | - | - |
| `hal_adc` | not measured | not measured | not measured | - | - | - |
| `hal_flash` | not measured | not measured | not measured | - | - | - |
| `hal_gpio` | not measured | not measured | not measured | - | - | - |
| `hal_heap_map` | not measured | not measured | not measured | - | - | - |
| `hal_i2c` | not measured | not measured | not measured | - | - | - |
| `hal_i2s` | not measured | not measured | not measured | - | - | - |
| `hal_ir` | not measured | not measured | not measured | - | - | - |
| `hal_ledstrip` | not measured | not measured | not measured | - | - | - |
| `hal_logic` | not measured | not measured | not measured | - | - | - |
| `hal_lwip_dhcps` | not measured | not measured | not measured | - | - | - |
| `hal_lwip_glue` | not measured | not measured | not measured | - | - | - |
| `hal_pwm` | not measured | not measured | not measured | - | - | - |
| `hal_random` | not measured | not measured | not measured | - | - | - |
| `hal_spi` | not measured | not measured | not measured | - | - | - |
| `hal_time` | not measured | not measured | not measured | - | - | - |
| `hal_uart` | not measured | not measured | not measured | - | - | - |
| `hal_wifi` | not measured | not measured | not measured | - | - | - |

## Figures: M5Stack Core (ESP32)

Not built in this cycle: the kernel of this board, and its map, are the orchestrator's (command in the table of the commands below).

| Name | flash | DRAM | IRAM | source | date | commit |
| --- | --- | --- | --- | --- | --- | --- |
| `libesp_driver_ledc.a` | not measured | not measured | not measured | - | - | - |
| `libesp_adc.a` | not measured | not measured | not measured | - | - | - |
| `libesp_driver_dma.a` | not measured | not measured | not measured | - | - | - |
| `libesp_driver_gpio.a` | not measured | not measured | not measured | - | - | - |
| `libesp_driver_i2c.a` | not measured | not measured | not measured | - | - | - |
| `libesp_driver_i2s.a` | not measured | not measured | not measured | - | - | - |
| `libesp_driver_rmt.a` | not measured | not measured | not measured | - | - | - |
| `libesp_driver_sdspi.a` | not measured | not measured | not measured | - | - | - |
| `libesp_driver_spi.a` | not measured | not measured | not measured | - | - | - |
| `libesp_driver_uart.a` | not measured | not measured | not measured | - | - | - |
| `libesp_driver_usb_serial_jtag.a` | not measured | not measured | not measured | - | - | - |
| `libesp_hal_ana_conv.a` | not measured | not measured | not measured | - | - | - |
| `libesp_hal_clock.a` | not measured | not measured | not measured | - | - | - |
| `libesp_hal_dma.a` | not measured | not measured | not measured | - | - | - |
| `libesp_hal_gpio.a` | not measured | not measured | not measured | - | - | - |
| `libesp_hal_gpspi.a` | not measured | not measured | not measured | - | - | - |
| `libesp_hal_i2c.a` | not measured | not measured | not measured | - | - | - |
| `libesp_hal_i2s.a` | not measured | not measured | not measured | - | - | - |
| `libesp_hal_ledc.a` | not measured | not measured | not measured | - | - | - |
| `libesp_hal_mspi.a` | not measured | not measured | not measured | - | - | - |
| `libesp_hal_pmu.a` | not measured | not measured | not measured | - | - | - |
| `libesp_hal_rmt.a` | not measured | not measured | not measured | - | - | - |
| `libesp_hal_security.a` | not measured | not measured | not measured | - | - | - |
| `libesp_hal_systimer.a` | not measured | not measured | not measured | - | - | - |
| `libesp_hal_uart.a` | not measured | not measured | not measured | - | - | - |
| `libesp_hal_usb.a` | not measured | not measured | not measured | - | - | - |
| `hal_adc` | not measured | not measured | not measured | - | - | - |
| `hal_flash` | not measured | not measured | not measured | - | - | - |
| `hal_gpio` | not measured | not measured | not measured | - | - | - |
| `hal_heap_map` | not measured | not measured | not measured | - | - | - |
| `hal_i2c` | not measured | not measured | not measured | - | - | - |
| `hal_i2s` | not measured | not measured | not measured | - | - | - |
| `hal_ir` | not measured | not measured | not measured | - | - | - |
| `hal_ledstrip` | not measured | not measured | not measured | - | - | - |
| `hal_logic` | not measured | not measured | not measured | - | - | - |
| `hal_lwip_dhcps` | not measured | not measured | not measured | - | - | - |
| `hal_lwip_glue` | not measured | not measured | not measured | - | - | - |
| `hal_pwm` | not measured | not measured | not measured | - | - | - |
| `hal_random` | not measured | not measured | not measured | - | - | - |
| `hal_spi` | not measured | not measured | not measured | - | - | - |
| `hal_time` | not measured | not measured | not measured | - | - | - |
| `hal_uart` | not measured | not measured | not measured | - | - | - |
| `hal_wifi` | not measured | not measured | not measured | - | - | - |

## Figures: Guition (ESP32-P4)

Not built in this cycle: the kernel of this board, and its map, are the orchestrator's (command in the table of the commands below).

| Name | flash | DRAM | IRAM | source | date | commit |
| --- | --- | --- | --- | --- | --- | --- |
| `libesp_driver_ledc.a` | not measured | not measured | not measured | - | - | - |
| `libesp_adc.a` | not measured | not measured | not measured | - | - | - |
| `libesp_driver_dma.a` | not measured | not measured | not measured | - | - | - |
| `libesp_driver_gpio.a` | not measured | not measured | not measured | - | - | - |
| `libesp_driver_i2c.a` | not measured | not measured | not measured | - | - | - |
| `libesp_driver_i2s.a` | not measured | not measured | not measured | - | - | - |
| `libesp_driver_rmt.a` | not measured | not measured | not measured | - | - | - |
| `libesp_driver_sdspi.a` | not measured | not measured | not measured | - | - | - |
| `libesp_driver_spi.a` | not measured | not measured | not measured | - | - | - |
| `libesp_driver_uart.a` | not measured | not measured | not measured | - | - | - |
| `libesp_driver_usb_serial_jtag.a` | not measured | not measured | not measured | - | - | - |
| `libesp_hal_ana_conv.a` | not measured | not measured | not measured | - | - | - |
| `libesp_hal_clock.a` | not measured | not measured | not measured | - | - | - |
| `libesp_hal_dma.a` | not measured | not measured | not measured | - | - | - |
| `libesp_hal_gpio.a` | not measured | not measured | not measured | - | - | - |
| `libesp_hal_gpspi.a` | not measured | not measured | not measured | - | - | - |
| `libesp_hal_i2c.a` | not measured | not measured | not measured | - | - | - |
| `libesp_hal_i2s.a` | not measured | not measured | not measured | - | - | - |
| `libesp_hal_ledc.a` | not measured | not measured | not measured | - | - | - |
| `libesp_hal_mspi.a` | not measured | not measured | not measured | - | - | - |
| `libesp_hal_pmu.a` | not measured | not measured | not measured | - | - | - |
| `libesp_hal_rmt.a` | not measured | not measured | not measured | - | - | - |
| `libesp_hal_security.a` | not measured | not measured | not measured | - | - | - |
| `libesp_hal_systimer.a` | not measured | not measured | not measured | - | - | - |
| `libesp_hal_uart.a` | not measured | not measured | not measured | - | - | - |
| `libesp_hal_usb.a` | not measured | not measured | not measured | - | - | - |
| `hal_adc` | not measured | not measured | not measured | - | - | - |
| `hal_flash` | not measured | not measured | not measured | - | - | - |
| `hal_gpio` | not measured | not measured | not measured | - | - | - |
| `hal_heap_map` | not measured | not measured | not measured | - | - | - |
| `hal_i2c` | not measured | not measured | not measured | - | - | - |
| `hal_i2s` | not measured | not measured | not measured | - | - | - |
| `hal_ir` | not measured | not measured | not measured | - | - | - |
| `hal_ledstrip` | not measured | not measured | not measured | - | - | - |
| `hal_logic` | not measured | not measured | not measured | - | - | - |
| `hal_lwip_dhcps` | not measured | not measured | not measured | - | - | - |
| `hal_lwip_glue` | not measured | not measured | not measured | - | - | - |
| `hal_pwm` | not measured | not measured | not measured | - | - | - |
| `hal_random` | not measured | not measured | not measured | - | - | - |
| `hal_spi` | not measured | not measured | not measured | - | - | - |
| `hal_time` | not measured | not measured | not measured | - | - | - |
| `hal_uart` | not measured | not measured | not measured | - | - | - |
| `hal_wifi` | not measured | not measured | not measured | - | - | - |

## Run-time heap of each ESP-IDF driver, per board

The orchestrator's note asks for the heap each driver takes at run time on each bench board. None of it is measured in this cycle (no board access). Every slot is `not measured` unless the cell says `estimate`, reasoned from the ESP-IDF 6.1.1 code and to be replaced by the figure of the procedure.

Procedure, the same for every slot: with two images of the same tree (the driver in, then the stage that removes it), boot, wait 8 s, run `cat /proc/meminfo` and read `MemFreeBytes` (INTERNAL heap) over three boots; the heap a driver takes at boot is the median difference. For a driver initialised only when a node is opened, read `MemFreeBytes` before the open, with the node open, and after the close (open it from an app that declares the node's permission bit). `tests/board/hal-ll-pwm.yaml` takes the three boot readings.

| Driver | Opened by | CardPuter | T-Embed | M5Stack Core | Guition | Basis |
| --- | --- | --- | --- | --- | --- | --- |
| LEDC (PWM) | `duneos_hal_pwm_init`, at the backlight driver's init | none after LL-1; before, one per-speed-mode context, not measured | not initialised (pulse backlight) | not initialised (switch backlight) | none after LL-1; before, same context, not measured | `ledc.c:420`, `hal_pwm.c` |
| UART | `duneos_hal_uart_open` | not measured | not measured | estimate: about 1 KiB per port (256 B ring buffer, 5 semaphores, context) | not measured | `uart.c:1953-1978`, `hal_uart.c:18` |
| I2C | `duneos_hal_i2c_*`, at the bus init | not measured | not measured | estimate: about 0.5 KiB per bus | not measured | `i2c_master.c:1086-1093` |
| RMT | `hal_ledstrip.c`, first open of `/dev/ledstrip<N>` | not measured | not measured | estimate: 0.5 to 1 KiB where a strip is declared | not measured | `hal_ledstrip.c` |
| SPI and SDSPI | `hal_spi.c`, `drv_sdctl` | not measured | not measured | not measured | not measured | no estimate: bus and DMA descriptors scale with the transfer size |
| I2S | `hal_i2s.c`, `/dev/dsp` | not measured | no I2S user | no I2S user | not measured | contexts only |
| ADC | `hal_adc.c` | not measured | not measured | not used | not measured | none |
| PCNT | rotary encoder | not used | not measured | not used | not used | none |

## What the orchestrator fills in

The kernels of the other boards, and the "before" image, are not built by the building cycle (no board, a shared build queue). Each command below is run once from the branch; the figures go into the tables above with `map`, the date and the commit.

| Figure | Command |
| --- | --- |
| CardPuter, the base (LEDC driver) | `DUNEOS_HAL_PWM_BACKEND=idf python3 tools/dbt.py flash kernel --build-only`, then `python3 tools/dbt.py deps report --board m5stack-cardputer` and `xtensa-esp32s3-elf-size build-m5stack-cardputer/duneos.elf` (a build of the base commit works too) |
| T-Embed, Core, Guition, LL image | `python3 tools/dbt.py flash kernel --build-only` with `.duneos_board` set to `lilygo-t-embed-cc1101`, `m5stack-core`, `guition-jc4880p443c` in turn, then `deps report --board <name>` |
| T-Embed, Core, Guition, LEDC driver | the same with `DUNEOS_HAL_PWM_BACKEND=idf` (answers the T-Embed and Core question with a map) |
| Heap taken by `duneos_hal_pwm_init`, idle INTERNAL free | `tests/board/hal-ll-pwm.yaml`, 3 boots per backend (`MemFreeBytes`) |
| Core, heap of each later stage | `free` before and after the stage on the Core |
