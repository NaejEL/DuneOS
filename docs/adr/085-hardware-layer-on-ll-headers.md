# ADR 085 — The hardware layer on the vendors' register headers: one thin layer, pinned, measured

**Status:** Proposed 2026-12-24 (HAL-LL-01, stages LL-0 and LL-1). It extends [ADR 050](050-osal-boundary.md), [ADR 065](065-sdk-boundary.md) and [ADR 072](072-riscv32-arch-layer.md), and applies the class D rule of [ADR 078](078-third-party-stacks.md). Accepted once the board run of LL-1 passes.

## Context

The owner wants to leave FreeRTOS and the ESP-IDF drivers over time. This is step 3 of Phase 35: the `arch/*/hal/hal_*.c` files move from `driver/*` to ESP-IDF's `hal/<x>_ll.h` and `soc/` register headers, one peripheral at a time. RAM is the first priority, but the structural goal stands without a gain.

Two facts shape the rule:
- **The LL headers are not a stable interface.** ESP-IDF says so in four places: `hardware-abstraction.rst` ("Hardware abstraction API (excluding the driver and `xxx_types.h`) should be considered an experimental feature, thus cannot be considered public API", and "it is possible that Hardware Abstraction API may change in between non-major release versions"), `hal/README.md` ("we don't guarantee the stability and backward-compatibility among versions"), `esp_hal_ledc/README.md` ("Its API, behavior, and compatibility may change at any time and without notice") and "LL functions are not thread-safe". Measured: from 6.0.1 to 6.1.1, `ledc_ll.h` lost 6 functions and re-typed 2 on every chip, `adc_ll.h` re-typed `adc_oneshot_ll_start`, `spi_ll.h` re-typed 10 functions on the S3 and C3; `gpio`, `uart`, `i2c`, `rmt`, `pcnt`, `i2s` and `gdma` did not change.
- **The ESP-IDF code still in the image shares the same hardware resources.** The clock and reset gates sit behind one spinlock and one table of reference counts (`esp_hw_support/periph_ctrl.c`), which the PHY also takes. A second lock would lose a gate update and stop WiFi or another driver at random. Interrupt lines belong to `esp_intr_alloc`, DMA channels to `gdma`.

## Decision

1. **One thin layer, `arch/xtensa_esp32s3/hal/ll_idf.h`, and nothing else touches the shared resources.** It owns:
   - the **version guard**: an `#error`, naming what to re-read, unless ESP-IDF is exactly the version of `third_party/DEPENDENCIES.yaml` (6.1.1);
   - the **clock and reset gate lock** (`LL_PERIPH_ATOMIC()` over ESP-IDF's `PERIPH_RCC_ATOMIC()`);
   - the **clock tree** (frequency and enable of a source) and the **pad** (reservation of the output path, routing a peripheral signal through the GPIO matrix).

   Interrupt allocation and DMA channel allocation enter the same file in the first stage that needs them (`esp_intr_alloc`, `gdma`), and no other file takes them. It does not wrap every LL function: a HAL file calls `<x>_ll_*` directly. It is also where another chip family plugs in its own clock and interrupt calls (ADR 065, ADR 072: the RISC-V arch compiles the same portable HAL file for the P4).
2. **The headers come from the installed ESP-IDF, at the pinned version, not from a vendored copy.** The 242 LL headers of the four chips are Apache-2.0, include no FreeRTOS header and read no Kconfig symbol, so vendoring is legally possible (Apache-2.0 code may enter an LGPL-3.0-or-later work with its notices). It is not done: ESP-IDF's remaining drivers compile against their own copy, so one image would mix two versions, and ADR 078 already uses class D code at the SDK's version. Vendoring is revisited in Phase 35 step 5, when no ESP-IDF driver is left.
3. **Pinning has three parts.** The guard above; `project/hal-ll-surface.yaml`, the list of the `*_ll_*` functions and macros the code uses and the chips that carry each, which `test_hal_ll_surface.py` keeps equal to the code (an ESP-IDF bump re-reads exactly those names); and the probe build of each stage, which reads the registers back so that a call that still compiles but behaves differently shows up (repeat it at each bump).
4. **Confinement is a test.** `test_hal_ll_confinement.py`: (a) `hal/*_ll.h`, `soc/*_struct.h` and `soc/*_reg.h` are included only under `arch/*/hal/` (one listed exception, `drv_usb.c`); (b) a HAL file includes no `driver/`, `esp_adc/` or `esp_lcd` header unless it is in a list that only shrinks, each conversion removing its entry; (c) a file written on an LL header takes the clock lock, an interrupt or a DMA channel only through `ll_idf.h`.
5. **A stage that costs RAM or behaviour is not merged.** Static DRAM plus IRAM of the board images is not higher (lower in LL-1), the heap taken by the HAL's init is not higher, the median idle INTERNAL free over 3 boots is not lower by more than 256 B, flash growth above 1 KiB goes to the owner. A stage with no gain merges when none of these is worse, because the structural goal stands on its own. The measurements are recorded either way, in `project/hal-ll-ledger.md`.
6. **Board order.** New code runs first on a board that can be recovered from the PC when the chip allows it (M5Stack Core, Guition), then the CardPuter, and the T-Embed last, only after the same S3 code passed on the CardPuter. On the T-Embed the first image does not run the new code before the USB shell answers, and `dbt reboot --download` is checked on that board in the same session, before the flash.
7. **The comparison build.** One source tree builds either backend, chosen by the environment of the configure, like `DUNEOS_WIFI_BLOB_TRACE`: `DUNEOS_HAL_PWM_BACKEND=idf` builds the previous file (`hal_pwm_idf.c`), `DUNEOS_HAL_PWM_PROBE=1` adds the probe (`hal_pwm_probe.c`). Neither is in a shipped image (checked by `nm`); the previous file is deleted by the next stage. No new `dbt` option.
8. **`<x>_hal.c` functions** (the layer between LL and the driver) may be called where they carry an erratum or a timing calculation, with the reason written here. They have the same licence and the same lack of stability. LL-1 calls none: the LEDC divider formula and the clock choice are `ll_pwm_div.h` and `hal_pwm.c`, host-tested against the formula of `ledc.c`.
9. **No power-management lock is held by an LL file.** `CONFIG_PM_ENABLE` is not set, so the drivers' frequency locks do nothing today. When light sleep arrives, the file that needs a lock adds it. On the S3, LEDC runs from the APB clock, which changes with the CPU frequency; LL-1 does not reproduce the driver's sleep calls (`esp_sleep_pd_config` of the TOP domain, the retention link, the keep-alive modes), none of which runs without light sleep.

**What stays on ESP-IDF, and why.**
- SPI (`hal_spi.c`, `st7789_hw.c`, `vfs.c`): SDSPI needs `spi_master` devices on the same bus and lock; it leaves when DuneOS has its own SD-over-SPI driver.
- SDMMC and TinyUSB: whole protocol stacks, and USB is the only way into the T-Embed.
- Flash and partitions: a write stops the cache and the other core.
- `esp_timer` and the random source: shared by WiFi and the OSAL; the generator needs the read-rate limit.
- WiFi, PHY, coexistence: WIFI-BLOB's work, the blobs stay (ADR 078).
- Ethernet (its only board is not on the bench), DSI, PPA and LDO on the P4 (many blocks with DMA and cache, one board).
- The interrupt, clock and DMA allocators and the heap leave with ESP-IDF itself, in Phase 35 step 5.

## Consequences

- LL-1 (PWM) is the end-to-end proof: `hal_pwm.c` includes neither `driver/ledc.h` nor a `freertos/` header, `hal_pwm.h` and `drv_backlight.c` do not change, and `esp_driver_ledc` leaves the arch's requirements (`esp_hal_ledc` replaces it). It gives the CardPuter 640 B of heap and 5568 B of flash back and the Guition 736 B and 8346 B. The T-Embed's and the Core's images do not change: they compile `hal_pwm.c`, but their backlight never calls it and the link drops it, with the driver.
- The callers of a converted HAL serialise: the LL functions are not thread-safe and the converted files take no lock of their own. LL-1's one caller, `drv_backlight`, holds its mutex around every call.
- An ESP-IDF bump is a build error until someone re-reads the surface list and the probe transcripts. That is the price of the headers' status, paid on purpose and visible.
- The later stages (ADC, PCNT, RMT, I2C, UART, GPIO, I2S) are ordered by what each returns, on the Core first, in `project/hal-ll-ledger.md`. Those that touch a file OSAL-05 stage D rewrites wait for it.

## Alternatives

- **Vendor the LL headers.** Rejected for now (decision 2).
- **Direct LL calls everywhere, no thin layer.** Rejected: each stage would take the clock lock, an interrupt or a DMA channel its own way, and the guard would have no single place.
- **Wrap every LL function in a DuneOS API.** Rejected: it freezes a second interface over an unstable one and adds code to flash.
- **Keep the drivers.** Rejected by the owner's goal (2026-12-20, confirmed 2026-12-24).
