Status: APPROVED
Blocking questions: none
Priority: 3
Files scope: specs/SPEC-hal-ll-01.md, arch/xtensa_esp32s3/hal/hal_pwm*.c, arch/xtensa_esp32s3/hal/ll_*.h, arch/xtensa_esp32s3/hal/ll_*.c, arch/xtensa_esp32s3/arch.cmake, arch/riscv32/arch.cmake, tools/dbt/deps.py, tools/dbt/port_inventory.py, tools/dbt/tests/test_hal_ll_*.py, tools/dbt/tests/test_deps_*.py, tests/host/Makefile, tests/host/.gitignore, tests/host/test_hal_ll_*.c, tests/board/hal-ll-*.yaml, project/hal-ll-ledger.md, project/port-inventory.md, project/roadmap/**, docs/adr/085-*.md, docs/adr/README.md, docs/dev/**, ROADMAP.md, CHANGELOG.md, CLAUDE.md, .github/workflows/ci.yml, .knowledge/**, tests/host/**, tests/board/**, tools/dbt/tests/**, project/**
Depends on: nothing for LL-0 to LL-3. LL-4, LL-5 and LL-6 depend on OSAL-05 stage D merged. LL-7 and LL-8 come after LL-6. A stage that uses `osal.h` is rebased on OSAL-05 stage B first.
Delivered when: THIS CYCLE delivers LL-0 and LL-1 only (AC1-AC15). Each later stage is a later cycle, delivered when the verifier approves AC16 and its own criterion and its headless board runs pass before merge (LEG-37). The building cycle touches no board; the orchestrator runs them.
Verified: factory-run-20261224-104703

Not in scope: boards/**, profiles/**, every bspgen-generated file, dependencies.lock, sdkconfig.defaults, apps/**, sdk/**, libdune/**, third_party/**, kernel/**, arch/*/hal/hal_wifi*, arch/*/hal/wifi_*, arch/*/hal/hal_lwip*, arch/*/hal/lwip_*.

# SPEC — HAL-LL-01: DuneOS's hardware layer on the vendors' register headers

## Context

**The goal.** The owner wants to leave FreeRTOS and the ESP-IDF drivers over time (2026-12-20, confirmed 2026-12-24). This is step 3 of Phase 35 (`project/roadmap/platform.md:342`): the `arch/*/hal/hal_*.c` files move from `driver/*` to `hal/*_ll.h` and `soc/`. RAM is the first priority, but the structural goal stands on its own.

Paths below starting with `esp_`, `hal/` or `soc/` are under `components/` of ESP-IDF v6.0.1 (commit 8c19b156, the one pinned in `third_party/DEPENDENCIES.yaml`).

### 1. Inventory

The Xtensa `arch.cmake` serves the ESP32-S3 and the plain ESP32. The RISC-V one compiles the same files for the P4 and the C3 (ADR 072). The C3 is build-only and compiles only UART, GPIO, time, random, flash and the empty heap map and lwIP glue.

**Files that call a peripheral driver**

| HAL file | Boards that use it | ESP-IDF calls | What it uses | LL headers | Where LL is not enough |
| --- | --- | --- | --- | --- | --- |
| `hal_pwm.c` | CardPuter (S3), Guition (P4). Compiled but not called on T-Embed (`pulse`) and Core (`switch`) | `ledc_timer_config`, `ledc_channel_config`, `ledc_set_duty`, `ledc_update_duty` (:23-59) | registers only; the driver adds a lock and one heap context (`ledc.c:426-428`) | `ledc_ll.h`, `gpio_ll.h`: all four chips. The P4 fade parameters differ (`ledc_ll_set_fade_param_range`) | bus clock gate, clock source |
| `hal_adc.c` | CardPuter | `adc_oneshot_*`, `adc_cali_*` (:27-131) | polling, a lock | `adc_ll.h`: all four | calibration data in eFuse; SAR power shared with the WiFi PHY (`esp_phy/src/phy_override.c:44`); ADC2 lock shared with WiFi (`esp_hw_support/adc_share_hw_ctrl.c:177`) |
| `hal_encoder.c` | T-Embed | `pcnt_*` (:120-205), `gpio_wakeup_*`, `esp_sleep_enable_gpio_wakeup` (:236-248) | one interrupt, a spinlock | `pcnt_ll.h`: S3, ESP32, P4. None on the C3 | interrupt allocation; the limit compensation of `pulse_cnt.c:500-520` |
| `hal_ledstrip.c` | CardPuter, T-Embed, Core | `rmt_new_tx_channel`, simple encoder, `rmt_transmit`, `rmt_tx_wait_all_done` (:74-151) | interrupt refill, a queue, no DMA | `rmt_ll.h`: all four | one group clock divider shared by every channel (`rmt_common.c:146-194`) |
| `hal_ir.c` | CardPuter (transmit), T-Embed (both, plus sub-GHz) | `rmt_*` receive and transmit (:82-388) | same, plus partial receive | same | same |
| `hal_i2c.c` | all five physical boards | `i2c_new_master_bus`, `i2c_master_*` (:46-165) | interrupt, 2 semaphores, 1 queue (`i2c_master.c:1086-1093`), a DuneOS mutex | `i2c_ll.h`: all four | on S3, ESP32 and C3 a stuck state machine needs a peripheral reset and a full reconfiguration (`i2c_master.c:108-140`); the P4 has a hardware reset |
| `hal_uart.c` | CardPuter UART1, T-Embed UART0, Core UART0 (console), Guition UART0/1 | `uart_driver_install`, `uart_read_bytes`, `uart_write_bytes`, `uart_wait_tx_done`, `uart_vfs_dev_use_driver` (:37-139) | interrupt, 1 ring buffer, 5 semaphores (`uart.c:1953-1978`) | `uart_ll.h`: all four | interrupt allocation; ESP-IDF's console path on boards with a UART console |
| `hal_gpio.c` | all | `gpio_config`, `gpio_set_*`, `gpio_isr_*`, `gpio_wakeup_*`, `esp_sleep_*` (:27-171) | one shared interrupt, a handler table | `gpio_ll.h`: all four; `rtc_io_ll.h`: S3, ESP32, P4 | on the ESP32, pulls of RTC pads go through RTC registers (`gpio.c:33-43`); interrupts on GPIO 36 and 39 are restricted (`driver/gpio.h:89`) and the Core has a button on 39; the handler table is shared with SDSPI (`sdspi_host.c:456`) |
| `hal_i2s.c` | CardPuter, T-Embed, Guition | `i2s_new_channel`, `i2s_channel_*` (:87-334) | DMA, interrupt, queue | `i2s_ll.h`: all four; `gdma_ll.h`: not on the ESP32 | DMA channel ownership (`gdma.c:51,238`); cache write-back on the P4; clock choice |
| `hal_spi.c` | CardPuter, T-Embed, Core | `spi_bus_*`, `spi_device_*` (:34-137) | DMA, interrupt, bus lock | `spi_ll.h`: all four | the bus and its lock are shared with the SD card (`vfs.c:820`, `sdspi_host.c:45`) and the display (`st7789_hw.c:80`); ESP32 DMA workaround (`spi_common.c:1086`) |
| `hal_eth.c`, `hal_phy.c` | kincony-A16 (not on the bench) | `esp_eth_*`, `esp_netif_*`, `esp_event_*` | DMA, task, events | `emac_ll.h`: ESP32, P4 | PHY drivers, `esp_netif` |
| `hal_dsi_display.c` | Guition | `esp_lcd_*`, `ppa_*`, `esp_ldo_*`, `esp_cache_msync` | DMA, interrupt, semaphore | `mipi_dsi_*_ll.h`, `ppa_ll.h`: P4 | PHY power, DMA, cache |

**Files with no peripheral driver to replace**

| HAL file | Why there is nothing to convert |
| --- | --- |
| `hal_logic.c` (CardPuter) | already reads `soc/gpio_reg.h` (:39-40). OSAL-05D removes its `portMUX`; only the CPU clock query (:33) remains |
| `hal_time.c` | `esp_timer_get_time`: one timer shared with WiFi and the OSAL |
| `hal_random.c` | `esp_fill_random`: carries the read-rate limit the generator needs (`esp_hw_support/hw_random.c:50-87`) |
| `hal_flash.c` | `esp_partition_*`: cache and both cores stop during a write |
| `hal_heap.c`, `hal_heap_map.c`, `hal_exec_ram.c` | the allocator and the memory map |
| `hal_wifi*.c`, `hal_raw80211.c`, `hal_companion_hosted.c`, `wifi_blob_trace.c`, `hal_lwip*.c`, `lwip_start_idf.c` | radio and network, owned by WIFI-BLOB and ADR 078 |

Kernel files also call `driver/*` directly: `vfs.c:20-26` and `st7789_hw.c:7-8`. They keep the SPI and GPIO drivers in the image whatever this spec does.

**What stays shared, for every peripheral.** The ESP-IDF code still in the image uses the same resources, so DuneOS must take them through the same owner:
- **Clock and reset gates:** one spinlock and one table of reference counts (`esp_hw_support/periph_ctrl.c:20-23`). The PHY takes the same lock (`esp_phy/src/phy_init.c:113`). A second lock would lose updates.
- **Interrupts:** `esp_intr_alloc` owns the interrupt lines.
- **DMA on S3, P4 and C3:** `gdma.c` owns the channels.
- **Power management:** `CONFIG_PM_ENABLE` is not set today, so the drivers' frequency locks do nothing. When light sleep arrives, an LL file must take its own lock.

### 2. Is `hal/*_ll.h` a stable interface?

No, and ESP-IDF says so:
- `docs/en/api-guides/hardware-abstraction.rst:16`: "Hardware abstraction API (excluding the driver and `xxx_types.h`) should be considered an experimental feature, thus cannot be considered public API. […] it is possible that Hardware Abstraction API may change in between non-major release versions."
- `hal/README.md:3`: "we don't guarantee the stability and backward-compatibility among versions."
- `esp_hal_ledc/README.md:4`: "Its API, behavior, and compatibility may change at any time and without notice".
- `hardware-abstraction.rst:108`: "LL functions are not thread-safe".

**Measured on two versions.** The LL headers of 6.0.1 and 6.1.1 were compared by function signature on the four chips:

| Header | Change from 6.0.1 to 6.1.1 |
| --- | --- |
| `ledc_ll.h` | 6 functions removed, 2 signatures changed, on every chip |
| `adc_ll.h` | `adc_oneshot_ll_start` changed on every chip |
| `spi_ll.h` | 10 signatures changed on S3 and C3 |
| `gpio`, `uart`, `i2c`, `rmt`, `pcnt`, `i2s`, `gdma` | nothing removed or changed |

LL-1 needs four of the eight changed LEDC functions: `ledc_ll_enable_bus_clock`, `_enable_clock`, `_enable_reset_reg` and `_enable_mem_power`.

**Protection.**
- *Pinning:* the ESP-IDF version is already pinned, and `hal_heap_map.c:28-30` already refuses to compile on another one.
- *A thin layer:* one private header holds the shared-resource calls and the version guard.
- *Gates:* a tracked list of the LL functions used, and a build of every board.

**Licence.** The 242 LL headers of the four chips are all Apache-2.0, include no FreeRTOS header and read no Kconfig symbol. Apache-2.0 code may enter an LGPL-3.0-or-later work if its notices are kept, so vendoring is legally possible. It is not proposed now: ESP-IDF's remaining drivers compile against their own copy, so the image would mix two versions, and ADR 078 already rules that class D code is used at the SDK's version (Q1).

### 3. Expected gain

One relevant figure is recorded: `ledc_hal_iram.c` takes **375 B of IRAM** on the CardPuter (`specs/SPEC-ram-04-s3-iram-and-dcache.md:20`, commit 456cebb6). On the S3 that is heap. **Every other per-peripheral figure is not measured.** What the code shows:

| Peripheral | What can leave the image | Expectation |
| --- | --- | --- |
| PWM | the whole LEDC driver, its IRAM functions and its heap context: `hal_pwm.c` is its only user | a saving; size unknown beyond the 375 B |
| ADC | the one-shot driver; calibration stays | unknown |
| PCNT, RMT, I2C, UART | driver contexts, queues, semaphores, ring buffers | unknown; DuneOS needs some of them itself |
| GPIO | nothing while SPI, SDSPI and the display use the driver | no RAM gain, possibly a cost |
| I2S | contexts only; the DMA buffers stay | unknown |

LL-0 measures these before any code changes.

## Scope

| Stage | Peripheral | Boards for the run | Can start before OSAL-05D? | Fallback |
| --- | --- | --- | --- | --- |
| **LL-0** | Measurement, ADR, gates. No image change | none | yes | not needed |
| **LL-1** | PWM (LEDC) | CardPuter, Guition | yes | screen on/off by GPIO if init fails (`drv_backlight.c`, `with_lock`); USB does not depend on it |
| **LL-2** | ADC one-shot read, calibration kept | CardPuter | yes | init fails, no battery node, boot goes on. The wait must be bounded: ESP-IDF's has no limit (`adc_oneshot_hal.c:155`) |
| **LL-3** | PCNT encoder, the first interrupt | proof on CardPuter, then T-Embed | yes, but OSAL-05D changes `drv_input.c`, which its callback calls: never both in one board run | the GPIO polling encoder (`hal_encoder_fallback.c`) |
| **LL-4** | RMT: `hal_ledstrip.c` and `hal_ir.c` together, because the channels share one clock divider | Core, CardPuter, T-Embed | **no**: `hal_ir.c` | opened on demand; an image with no LED or IR user at boot |
| **LL-5** | I2C | Core, Guition, CardPuter, T-Embed | **no**: `hal_i2c.c` | on the T-Embed, first an image whose battery service does not start at boot |
| **LL-6** | UART | Guition, CardPuter, Core, T-Embed; QEMU first | **no**: `hal_uart.c` | Core and Guition can be reflashed from the PC whatever the firmware does |
| **LL-7** | GPIO, required (owner, 2026-12-25): ESP-IDF's GPIO driver uses FreeRTOS, so it has to go for DuneOS to leave both | all four | file free | see AC22 |
| **LL-8** | I2S on LL, with ESP-IDF's DMA allocator | Guition, CardPuter, T-Embed | file free, placed late on purpose | opened on demand |

`hal_logic.c`, `hal_eth.c` and `hal_dsi_display.c` also wait for OSAL-05D, and this spec does not convert them.

**Rules for every stage**
1. The public header `duneos/hal_<x>.h` does not change. Behaviour, timeouts, errno values and defaults stay the same.
2. Shared resources are taken only through the thin layer, which calls ESP-IDF's owner: clock lock, interrupt allocation, DMA allocation.
3. New code runs first on a board that can be recovered from the PC when the chip allows it (Core, Guition), then the CardPuter, and **the T-Embed last**. The T-Embed gets an S3 implementation only after it passed on the CardPuter.
4. On the T-Embed, the first image does not run the new code before the USB shell answers. `dbt reboot --download` is checked on that board in the same session, before the flash.
5. A stage that loses static internal RAM, idle free RAM or behaviour is not merged. Its measurements are still recorded.

**What stays on ESP-IDF, and why**
- **SPI (`hal_spi.c`, `st7789_hw.c`, `vfs.c`):** SDSPI needs `spi_master` devices on the same bus and the same lock. It leaves when DuneOS has its own SD-over-SPI driver.
- **SDMMC, TinyUSB:** whole protocol stacks, and USB is the only way into the T-Embed.
- **Flash and partitions:** a write stops the cache and the other core.
- **`esp_timer`, random:** shared by WiFi and the OSAL. Converting them gains nothing.
- **WiFi, PHY, coexistence:** WIFI-BLOB's work. The blobs stay (ADR 078).
- **Ethernet:** its only board is not on the bench.
- **DSI, PPA, LDO (P4):** many blocks with DMA and cache, one board.
- **Interrupt, clock and DMA allocators, heap:** they leave with ESP-IDF itself, in Phase 35 step 5.

## Acceptance criteria

### LL-0 — measurement and gates
- [ ] AC1 — `project/hal-ll-ledger.md` records, at a named commit, the static DRAM, IRAM and flash bytes of each `esp_driver_*`, `esp_hal_*` and `esp_adc` archive and of each `hal_*.c` object, for the CardPuter, T-Embed, M5Stack Core and Guition. Every figure has a source (`map` or `measured`), a date and a commit. A missing figure reads "not measured".
- [ ] AC2 — `python3 tools/dbt.py deps report --board <board>` prints those archives. It is the existing command with more rows, not a new one. A pytest case feeds it a small map built in `tmp_path` and checks the rows.
- [ ] AC3 — The ledger states whether the LEDC driver is in the T-Embed and Core images, where nothing calls it.
- [ ] AC4 — An ADR (next free number) records the decision: what the thin layer owns, the stability quotes, pinning, the vendoring ruling, the RAM rule, the board order and the list of what stays. It cites ADR 050, 065, 072 and 078. `docs/adr/README.md` has its row.
- [ ] AC5 — `tools/dbt/tests/test_hal_ll_confinement.py` passes. It reads the git index and fails when:
  - (a) a file outside `arch/*/hal/` includes `hal/*_ll.h`, `soc/*_struct.h` or `soc/*_reg.h`. Today's only exception is `drv_usb.c`, in a list that may only shrink;
  - (b) a HAL file includes a `driver/`, `esp_adc/` or `esp_lcd` header without being in a second list that may only shrink;
  - (c) a file that includes an LL header takes the clock lock, an interrupt or a DMA channel without the thin layer.

  Each rule has a failing case built in `tmp_path`.
- [ ] AC6 — `tools/dbt/tests/test_hal_ll_surface.py` passes. The set of `*_ll_*` functions used under `arch/` equals a tracked list, and each entry names the chips that use it. Adding or removing a call without changing the list fails.

### LL-1 — PWM, the end-to-end proof
- [ ] AC7 — `hal_pwm.c` includes neither `driver/ledc.h` nor any `freertos/` header. `git diff` of `hal_pwm.h` and `drv_backlight.c` against the merge base is empty.
- [ ] AC8 — The thin layer refuses to compile on an ESP-IDF version other than 6.0.1. The `#error` text says what to re-read. A pytest case checks that the guard is present and that every file with an LL include uses the layer.
- [ ] AC9 — The divider arithmetic is a pure unit with no SDK header. `make -C tests/host test` runs `test_hal_ll_pwm`:
  - 80 MHz, 1000 Hz, 10 bits gives 20000; 40 MHz gives 10000;
  - for every frequency from 100 to 20000 Hz (the range bspgen accepts), at both clocks, the result equals the formula of `ledc.c:470`;
  - a divider at or below 255 or above 0x3FFFF is refused with `-EINVAL`, as `ledc.c:115` does.
- [ ] AC10 — Comparison build. One source tree builds either backend, chosen at configure time (Q4), and an opt-in probe build works with both. After init and at 0, 1, 50 and 100 %, the probe logs the clock source, divider, resolution, timer, high point, duty and routed output signal, read back from the registers. On the CardPuter and on the Guition, the lines of the two backends are identical. The two transcripts are in the pull request.
- [ ] AC11 — In the same probe builds, sampling the backlight pin for 100 ms at 50 % gives 100 ± 2 periods and a high share of 50 ± 2 points, with both backends.
- [ ] AC12 — RAM and flash, before and after, in the ledger:
  - `libesp_driver_ledc.a` no longer appears in the CardPuter and Guition maps;
  - static DRAM plus IRAM of those two images is lower than before;
  - the heap taken by `duneos_hal_pwm_init` is not higher than before;
  - the median idle INTERNAL free over 3 boots is not lower than before by more than 256 B;
  - flash growth, if any, is at most 1 KiB.
- [ ] AC13 — `python3 tools/dbt.py flash kernel --build-only` passes with no new warning for every board in `boards/`. `python3 tools/dbt.py test` passes. `DUNEOS_ABI_VERSION` stays 21. The shipped image contains neither the probe nor the ESP-IDF backend, checked by `nm`.
- [ ] AC14 — Headless board run by the orchestrator, before merge:
  - CardPuter and Guition: AC10 and AC11, then the shipped image with 3 boots, `tests/board/smoke.yaml`, a boot-stack margin of at least 844 B and no reset record;
  - T-Embed and Core, if their image changed: 3 boots and smoke.

  A glance at brightness by the owner joins the next hand session and does not block the merge.
- [ ] AC15 — `project/port-inventory.md`, `project/roadmap/platform.md` (Phase 35 step 3), `ROADMAP.md`, `CHANGELOG.md`, `CLAUDE.md` and `docs/dev/adding-an-architecture.md` describe the new layer. `test_port_inventory.py` and `test_wiki_is_product_docs.py` pass.

### Every later stage
- [ ] AC16 — Common gate:
  - AC7, AC10, AC12 and AC13 hold for its peripheral and boards, with the static rule "not higher" instead of "lower";
  - the logic that needs no hardware has a host test;
  - the AC5 list shrinks by the converted file, and the AC6 list is updated;
  - no interrupt is registered with `ESP_INTR_FLAG_IRAM` (`test_ram02_static_ram.py`);
  - the pull request lists each timeout and errno before and after.
- [ ] AC17 — LL-2: on the CardPuter, 100 battery readings from each backend, taken in one session, have medians within 10 mV, with WiFi off and with WiFi associated. A conversion that never completes returns an error within a stated bound, shown by a host test.
- [ ] AC18 — LL-3: `test_enc_decode`, `test_enc_replay` and `test_enc_reconcile` pass unchanged.
  - On the CardPuter, a probe build generates quadrature edges on two pins nothing else uses, and both backends count the same number of detents, including across the count limits.
  - On the T-Embed, the first image keeps the polling encoder and starts the new unit only after the USB shell answers. The default image follows.
  - Turning the knob is a check for the next hand session.
- [ ] AC19 — LL-4: `tests/board/ledstrip.yaml` passes on the Core, CardPuter and T-Embed. IR and sub-GHz receivers open and close 20 times with no heap drift. Captured symbol timings match the old backend within 1 µs. `test_ledstrip_driver_source.py` is updated, not weakened.
- [ ] AC20 — LL-5: on each board, `i2cdetect` lists the same addresses and 1000 register reads return no error. An absent address gives the same errno. A line held low returns `ETIMEDOUT` within today's bound and the next transfer works. `test_hal_i2c_bounded.py` keeps proving that no transfer waits forever. The first run writes no charger register on the T-Embed.
- [ ] AC21 — LL-6: `python3 tools/dbt.py test --qemu` passes before any flash. On the Core and Guition, a 64 KiB transfer at the board's baud rate loses no byte. A read with no input still returns 0 after 100 ms. Every `termios` setting of 24.12 gives the same result as before.
- [ ] AC22 — LL-7: no DuneOS file includes `driver/gpio.h` any more. The ESP-IDF driver leaves an image once its last ESP-IDF user there (SPI, SDSPI, LCD) has left. T-Embed GPIO 15 (board power) and Core GPIO 25 (speaker, held low) keep their boot behaviour. No test drives GPIO 25.
- [ ] AC23 — LL-8: tests stream zero samples only, with the Guition amplifier held off. Ring size, drain time and underrun count match the old backend.

## Out of scope

- The scheduler (Phase 35 step 4), the OSAL contract (OSAL-05), the blob adapter (WIFI-BLOB).
- Replacing SPI, SD, USB, flash, Ethernet, DSI, WiFi or the interrupt, clock and DMA allocators.
- New features: more PWM channels, `/dev/pwm`, sampled ADC, a DMA logic analyser. Later specs build them on this layer.
- Any ESP-IDF upgrade, any new board key or manifest field, any ABI change.
- Renaming `arch/xtensa_esp32s3/hal/`, which ADR 072 already calls a misnomer.

## Risks

- **An ESP-IDF bump breaks LL code.** Certain for LEDC at 6.1. The guard makes it a build error with an explanation, not a wrong register write.
- **A call that still compiles but behaves differently.** Only the register comparison of AC10 finds it, so it is repeated at each bump.
- **A lost clock-gate update** if DuneOS used its own lock: another peripheral, WiFi included, would stop at random. AC5(c) guards it.
- **Stranding the T-Embed.** An interrupt that is never cleared starves the board and restarts it before USB appears. Scope rules 3 and 4 answer this. The CardPuter also has no reset from the PC, so its runs need the same care when nobody is at the bench.
- **Errata carried by the drivers.** Dropping a driver drops its workarounds: ESP32 I2C state machine, PCNT limit race, RTC pad pulls. Each stage lists the ones it re-implements, with file and line. The ESP32 UART FIFO one is inside `uart_ll.h` and comes along.
- **ADC accuracy.** Without the eFuse calibration the battery reading drifts per chip, so calibration stays on ESP-IDF.
- **No RAM gain for some peripherals.** GPIO is the likely case. The ledger decides before the work starts.
- **Light sleep later.** The LL files hold no power-management lock. The ADR says so, and the sleep work must add it. On the S3, LEDC runs from the APB clock, which changes with the CPU frequency.
- **Merge conflicts with OSAL-05.** Both touch `arch.cmake`, the port inventory, the host Makefile and the changelog. These are text conflicts only for LL-0 to LL-3.

## Open questions

- Q1 — Take the LL headers from the installed ESP-IDF, or vendor them?
  Default: from ESP-IDF, at the pinned version. ADR 078 already says so for SDK code, and a second copy would mix versions in one image. Vendoring comes back in Phase 35 step 5, when no ESP-IDF driver is left.
- Q2 — A thin private layer (one header next to the shared HAL files), or direct LL calls everywhere?
  Default: the thin layer, limited to shared resources and the version guard. It does not wrap every LL function. It is where another chip family plugs in its own clock and interrupt calls.
- Q3 — Keep ESP-IDF's owners for clock gates, interrupts and DMA, which means using private headers such as `esp_private/periph_ctrl.h`?
  Default: yes, only inside the thin layer. WiFi and the remaining drivers use the same owners, and two owners would conflict.
- Q4 — How does the comparison build choose the old backend? (a) both files in the tree for one stage, chosen by an environment variable read at configure time, as `DUNEOS_WIFI_BLOB_TRACE` is; (b) two checkouts.
  Default: (a). The previous file is kept as `hal_<x>_idf.c`, never in a shipped image, and deleted by the next stage. No new `dbt` option.
- Q5 — Start LL-0 to LL-3 before OSAL-05 is finished, although Phase 35 lists the steps in order?
  Default: yes. These files use no FreeRTOS call and are not in OSAL-05D's list. The roadmap text is updated to say so.
- Q6 — May a HAL file also call ESP-IDF's `*_hal.c` functions (the layer between LL and driver)?
  Default: LL and `soc` first. A `*_hal` call is allowed where it carries an erratum or a timing calculation, with the reason in the ADR. It has the same licence and the same lack of stability.
- Q7 — Does a stage with no RAM gain merge?
  Default: yes, if RAM and behaviour are no worse, because the structural goal stands on its own. Flash growth above 1 KiB goes to the owner. LL-7 is required (AC22).
- Q8 — Should LL-1 already offer several PWM channels for the spider robot?
  Default: no. The first stage proves constant behaviour. The robot's spec adds channels on this file, as `project/roadmap/apps.md:436` plans.
- Q9 — LL-0 and LL-1 in one cycle?
  Default: yes. LL-0 changes no image, and LL-1 is what uses its gates and its ledger.

## Orchestrator notes

- **Base: `factory/idf-611-01` (a512c9a5), ESP-IDF 6.1.1**, at `/home/naej/esp/esp-idf-v6.1.1` (tools in `~/.espressif-6.1.1`), named by this worktree's `.duneos_idf`. Where this spec cites ESP-IDF 6.0.1 or commit 8c19b156, read 6.1.1 and check the cited lines again: header names, signatures and clock-gate macros moved in 6.1. The version guard of the LL layer pins 6.1.1. Record in the spec what changed.
- The owner accepted every structural default (Q1 to Q5) on 2026-12-24: headers from the pinned ESP-IDF, one thin private layer for shared resources, the old driver kept only for comparison, no stage merged that costs RAM.
- **What the owner expects:** ESP-IDF 6.1.1 costs the M5Stack Core 2576 B of heap, and the LL port is expected to win it back. LL-0 therefore gives, for each ESP-IDF driver, the static RAM, the heap taken at run time and the flash it costs on each of the four bench boards, and orders the later stages by RAM returned on the Core first. State plainly what can be won back there, stage by stage, measured or estimated.
- This cycle delivers LL-0 and LL-1 only.
- **Builds:** this cycle builds the board of `.duneos_board` (m5stack-cardputer, which uses the PWM) and does not edit that file. The kernels of the other boards, their size figures and the comparison with the base are made by the orchestrator: list exactly which commands and figures are needed, and do not stop for them. The base worktree already built on 6.0.1 is not needed.
- The two tests about `.devcontainer/Dockerfile` are red on this base until the orchestrator writes the version there; they are not this cycle's.
- The toolchain is on PATH: call `xtensa-esp32s3-elf-size`, `-nm` and `-objdump` by their bare names. A read refused by a rule is reported, never worked around. Never remove a worktree.
- **Shared build queue.** Several cycles work on this PC (8 threads, 15 GB). Kernel builds, `dbt test`, `buildall`, `system build` and full host-suite runs wait by themselves for one of two slots, then run on 4 threads at low priority; type them as usual (`python3 tools/dbt.py test`). Waiting several minutes is normal, so use a long timeout or the background, one heavy job at a time per cycle, and none for a check a single test file can answer.
- `TMPDIR` is set to a folder on the disk; never write to `/tmp`, no worktree or build there.
- **No board**: never flash, never open a serial or MTP port, never call esptool. Board criteria become rows of `project/roadmap/board-runs-pending.md`, run later by the orchestrator; the Verifier judges the rest, and that the board scripts exist.
- Tests read the git index: commit, then run the gates. Restore a file with `git show <rev>:<path> > <path>`; `git checkout -- <path>`, `git restore`, `git reset` and `git stash` stop the cycle. Leave no background test run behind.
- `docs/` is product documentation in English: no ticket ID, phase or board run in it. The repository is public: no SSID, password or real MAC address anywhere.

## ESP-IDF 6.1.1 re-check (builder, 2026-12-24)

The citations of "Context" were checked against `/home/naej/esp/esp-idf-v6.1.1`. What changed, for the LL-1 stage; the files of the other stages are re-read when their stage starts.

| Cited | In 6.0.1 (spec) | In 6.1.1 |
| --- | --- | --- |
| LEDC heap context | `ledc.c:426-428` | `esp_driver_ledc/src/ledc.c:420` (`heap_caps_calloc` of `ledc_obj_t` in `ledc_speed_mode_ctx_create`, :406-465) |
| divider formula | `ledc.c:470` | `ledc_calculate_divisor`, `ledc.c:467-496`, the expression at :494-495 |
| invalid divider | `ledc.c:115` | `LEDC_IS_DIV_INVALID` at `ledc.c:104`, `LEDC_TIMER_DIV_NUM_MAX` at :100 |
| LL clock and reset | `ledc_ll_enable_bus_clock`, `_enable_clock`, `_enable_reset_reg`, `_enable_mem_power` | `ledc_ll_enable_bus_clock`, `ledc_ll_reset_register` (both now macros that need `__DECLARE_RCC_ATOMIC_ENV`, so a `PERIPH_RCC_ATOMIC()` section), `ledc_ll_enable_clock` (a macro on the P4, a no-op on the S3 and ESP32), `ledc_ll_mem_power_by_pmu` and `ledc_ll_mem_set_low_power_mode` (no-ops on all three) |
| global clock selection | direct register write | `ledc_ll_set_slow_clk_sel` is a macro needing the RCC section on the P4 only; the source must first be enabled by `esp_clk_tree_enable_src` (`esp_private/esp_clk_tree_common.h:96`) |
| fade parameters | one call | `ledc_ll_set_fade_param` on the S3 and ESP32, `ledc_ll_set_fade_param_range` plus `ledc_ll_set_range_number` and 15 cleared ranges on the P4 (gamma curves) |
| waiting for the last duty update | not named | needed on the ESP32 only (`SOC_LEDC_SUPPORT_FADE_STOP` is set on the S3 and P4; `ledc_ll_is_duty_update_done` exists on the ESP32 only); the driver waits with `vTaskDelay(1)` and no bound, `hal_pwm.c` polls for at most 10 ms |
| clock gate lock | `periph_ctrl.c:20-23` | `periph_ctrl.c:22` (`periph_spinlock`), macros in `esp_private/periph_ctrl.h:28-62` |
| the PHY takes the same lock | `phy_init.c:113` | `phy_init.c:115` (`RTC_CNTL_ATOMIC()` is `PERIPH_RCC_ATOMIC()`) |
| ADC sharing with the PHY | `phy_override.c:44` | still `phy_override.c:44` (`sar_periph_ctrl_pwdet_power_acquire`) |
| stability quotes | `hardware-abstraction.rst:16`, `:108`; `hal/README.md:3`; `esp_hal_ledc/README.md:4` | the same text on the same lines |
| LEDC auto clock order | APB 80 MHz first (S3) | S3: APB, XTAL, RC_FAST. P4: `SOC_LEDC_CLKS` is XTAL (40 MHz), PLL_F80M, RC_FAST, so the P4 timer divides 40 MHz and the S3 80 MHz: the two clocks of AC9. ESP32: REF_TICK (timer-specific), then APB, RC_FAST |

The version guard of `ll_idf.h` pins 6.1.1. The base of this cycle is the 6.1.1 branch, so the "before" figures of AC12 are the same tree built with the previous backend.

## Builder notes (2026-12-24)

- **What LL-1 does not reproduce from the driver**, by decision: the sleep paths (`esp_sleep_pd_config` of the TOP domain on chips with no sleep retention, the retention link, the keep-alive modes), because `CONFIG_PM_ENABLE` is off and no light sleep runs; the fade service; the `portENTER_CRITICAL` around the register writes (the one caller holds a mutex, ADR 085); the unbounded wait of the ESP32 for the previous duty update (bounded to 10 ms).
- **Chips.** `hal_pwm.c` compiles for the S3 (CardPuter, T-Embed), the P4 (Guition, through `arch/riscv32/arch.cmake`) and the ESP32 (Core, its backlight is a `switch` so the file is compiled and never called). Only the S3 image was built by the builder; the P4 and ESP32 builds are the orchestrator's (AC13).
- **Comparison variables.** `DUNEOS_HAL_I2C_BACKEND=idf`, `DUNEOS_HAL_I2C_PROBE=1` and `DUNEOS_HAL_PWM_PROBE=1` are read by `arch.cmake` at configure time and recorded in the cache (`DUNEOS_HAL_PWM_BUILT`); no `dbt` option.

