# Port inventory: ESP-IDF / FreeRTOS / Xtensa touchpoints

Every tracked file under `kernel/`, `sdk/`, `libdune/`, `lib/`, `arch/`, `platform/`
and `tools/dbt/`, plus `tools/duneos-bspgen.py` and the root `CMakeLists.txt`,
that touches ESP-IDF, FreeRTOS or the Xtensa ISA outside a comment. Left out on
purpose: `tools/dbt/tests/`, `apps/`, `third_party/`, `boards/`, `profiles/`
and `sdkconfig.defaults` (the ESP-IDF Kconfig fragment, not code). `sdk/` has no
hit today.

The third-party side of the port (which fork, blob or submodule each stack comes from, at which commit,
and the trigger that moves it to a vendored copy) is `third_party/DEPENDENCIES.yaml`,
checked by `dbt deps --check` ([ADR 078](../docs/adr/078-third-party-stacks.md)).

The file set and the `Kinds` column are checked against a scan of the git index
by `tools/dbt/tests/test_port_inventory.py` and `dbt port-inventory --check`.
`Interface`, `Phase 28 action` and `Note` are judgement. Line numbers are not
committed: `python3 tools/dbt.py port-inventory` prints the live `path:line:kind`.

Kinds: `inc` ESP-IDF/FreeRTOS/vendor `#include`, `api` ESP-IDF call or type,
`rtos` FreeRTOS identifier, `cfg` IDF `CONFIG_*`/component glue, `isa` Xtensa
or `esp32s3` name, `tool` ESP-IDF tool or path.

Interface: `OSAL` ([ADR 050](../docs/adr/050-osal-boundary.md)), `HAL` (`hal_*.h`),
`arch.cmake`, `arch-ops` (`duneos_arch_ops_t`/`duneos_arch_exception_t`, not yet
written), `toolchain-plugin`, `abi` (the app-visible table), `none` (direct use).

Phase 28 action, for an ESP32-P4 (RISC-V, ESP-IDF, PSRAM, no WiFi radio, USB
OTG HS): `keep` same ESP-IDF API on the P4; `port` new `arch/riscv32`
implementation; `extract` move ISA code behind the arch interfaces;
`retarget` config, toolchain or chip values; `defer-29` only a non-ESP-IDF
port needs it (Phase 29, the first target on another SDK).

## Kernel

| File | Kinds | Interface | Phase 28 action | Note |
| --- | --- | --- | --- | --- |
| `kernel/duneos_kernel/CMakeLists.txt` | cfg, isa | arch.cmake | retarget | default board `esp32s3-devkitc`; the source list and arch glob are in the SDK-neutral `sources.cmake` |
| `kernel/duneos_kernel/Kconfig` | cfg, isa | none | keep | help text only names ESP32-S3/PCNT |
| `kernel/duneos_kernel/idf_component.yml` | cfg | none | keep | the Ethernet PHY drivers of the plain ESP32 |
| `kernel/duneos_kernel/include/duneos/api.h` | api | abi | keep | table members `esp_restart` and `esp_get_free_heap_size`; both exist on the P4 |
| `kernel/duneos_kernel/include/duneos/backend/esp_idf/duneos/osal_backend.h` | api, inc, rtos | OSAL | keep | the ESP-IDF flavour of what `osal.h` leaves to the backend (`portMUX_TYPE`, the inline hot-path wrappers); the kernel component puts it ahead of `include/` on its path |
| `kernel/duneos_kernel/include/duneos/backend/esp_idf/duneos/osal_freertos_port.h` | api, cfg, inc, rtos | OSAL | keep | what the standard-API part takes from ESP-IDF: header names, stack depth in bytes, the ISR test, the abort, the core count |
| `kernel/duneos_kernel/include/duneos/backend/esp_idf/duneos/sys_backend.h` | api, inc | none | keep | the ESP-IDF names behind the kernel's few system calls: restart, free heap, memory a reset keeps, the ROM print, an error line |
| `kernel/duneos_kernel/include/duneos/backend/esp_idf_dsched/duneos/osal_backend.h` | api, inc, rtos | OSAL | keep | the same header for DuneOS's own scheduler in an ESP-IDF image: its spinlock is ESP-IDF's, because the critical sections nest |
| `kernel/duneos_kernel/include/duneos/heap_map.h` | isa | none | keep | the S3 idle-RAM policy: the chip name in the plan, nothing else; header-only so a host test runs it |
| `kernel/duneos_kernel/include/duneos/sys_backend.h` | api | none | keep | the same calls on every other platform; it keeps the `ESP_ERR_*` values the loader uses inside |
| `kernel/duneos_kernel/include/duneos/vfs_errno.h` | api, cfg, inc | none | keep | `esp_err_t` codes on target; header-only so a host test runs it |
| `kernel/duneos_kernel/sources.cmake` | cfg, isa | arch.cmake | keep | the source list of the kernel; the measurement kernel's `measure_hi5.S` is added only on Xtensa |
| `kernel/duneos_kernel/src/api.c` | api | abi | keep | `esp_err_t` in the loader entry points |
| `kernel/duneos_kernel/src/diag/cpu_trial.c` | api, inc | none | keep | `esp_pm_configure` for the 240 MHz dynamic-frequency trial; compiled only into that build |
| `kernel/duneos_kernel/src/diag/measure.c` | api, cfg, inc, isa, rtos | none | retarget | the measurement build: ESP-IDF timer, GPIO and flash hooks; the level-5 sampler is Xtensa-only, so the RISC-V build keeps only the timer-lateness latency |
| `kernel/duneos_kernel/src/diag/osal_conformance_target.c` | api, inc, rtos | OSAL | retarget | the OSAL conformance run on a board (never in a shipped image): it seeds faults into the FreeRTOS backend and reaches its diagnostics hooks, so a second backend needs its own seeds |
| `kernel/duneos_kernel/src/diag/osal_timing.c` | api, inc | OSAL | retarget | the times of the scheduler's calls, in the conformance build only: the cycle counter and a software interrupt of the ESP32-S3 |
| `kernel/duneos_kernel/src/diag/measure_sched.h` | api, cfg, inc | none | keep | the schedule, pairing and clock arithmetic of the measurement build; pure C, the one `esp_attr.h` include is behind `ESP_PLATFORM` |
| `kernel/duneos_kernel/src/drivers/audio/codec_es8311.c` | cfg, inc | none | keep | `sdkconfig.h` and `CONFIG_DUNEOS_AUDIO_PA_HOLD_OFF`; the codec registers go over `i2c_transfer`, the PA over `hal_gpio.h`; the register sequences are the SDK-neutral `lib/es8311` |
| `kernel/duneos_kernel/src/drivers/backlight/backlight.h` | cfg, inc | none | keep | `sdkconfig.h` and `CONFIG_DUNEOS_DRV_BACKLIGHT` |
| `kernel/duneos_kernel/src/drivers/input/enc_quadrature.c` | cfg, inc | none | keep | picks PCNT or GPIO fallback by Kconfig; PCNT exists on the P4 |
| `kernel/duneos_kernel/src/drivers/led/ledtrig_input.h` | cfg, inc | none | keep | `sdkconfig.h` and `CONFIG_DUNEOS_LEDTRIG_INPUT` |
| `kernel/duneos_kernel/src/drivers/net/wifi_netif.c` | inc | none | keep | link driver: registers `wlan0` with the netdev registry over `hal_wifi.h`, no `struct netif` of its own, no esp_* type; host-tested |
| `kernel/duneos_kernel/src/drivers/net/netdev.c` | inc | none | keep | netdev registry: owns each lwIP `struct netif`, reconciled on the TCP/IP thread through `tcpip_callback`; host-tested |
| `kernel/duneos_kernel/src/drivers/net/wifi_ap_netif.c` | inc | none | keep | link driver: registers the soft-AP `ap0` (192.168.4.1/24) with the netdev registry over `hal_wifi.h`, no `struct netif` of its own, no esp_* type; host-tested |
| `kernel/duneos_kernel/src/drivers/usb/drv_usb.c` | api, inc | none | port | starts the device; the chip is behind `hal_usb.h`; left of ESP-IDF: the shutdown handler, the reset reason and, on the P4, the USB-Serial/JTAG driver of mode B |
| `kernel/duneos_kernel/src/drivers/usb/drv_usb_cdc.c` | api, inc | none | keep | TinyUSB's CDC class; `esp_log_set_vprintf` |
| `kernel/duneos_kernel/src/drivers/usb/drv_usb_cdc_priv.h` | inc | none | keep | |
| `kernel/duneos_kernel/src/drivers/storage/sd_slot_sdmmc.c` | api, inc | none | keep | the SD card on an SDMMC controller (the Guition): `sdmmc_host_*`, `sdmmc_card_init`, the on-chip LDO. A `duneos_sd_host_t` for the controller under `sd_card.c` replaces it |
| `kernel/duneos_kernel/src/drivers/usb/drv_usb_msc_io.c` | api, inc | none | keep | SD sector callbacks |
| `kernel/duneos_kernel/src/drivers/usb/drv_usb_mtp.c` | api, inc | none | keep | |
| `kernel/duneos_kernel/src/drivers/usb/drv_usb_mtp_priv.h` | inc | none | keep | |
| `kernel/duneos_kernel/src/osal_esp_idf.c` | api, cfg, inc, rtos | OSAL | keep | what the OSAL takes from ESP-IDF whatever the scheduler: `heap_caps` and the task-watchdog record |
| `kernel/duneos_kernel/src/drivers/usb/tusb/tusb_config.h` | cfg, inc, isa | none | port | TinyUSB's configuration per chip; another DWC2 chip adds its line |
| `kernel/duneos_kernel/src/drivers/usb/tusb/tusb_os_custom.h` | inc | OSAL | keep | TinyUSB's OS layer; includes only its own `tusb_osal.h` |
| `kernel/duneos_kernel/src/drivers/usb/tusb/tusb_osal.c` | inc | OSAL | keep | the same on `duneos/osal.h`, and the device task |
| `kernel/duneos_kernel/src/osal_freertos.c` | rtos | OSAL | keep | the FreeRTOS backend, standard-API part: upstream FreeRTOS-Kernel's calls only (the host conformance run builds it on the GCC/Posix port); a port supplies `duneos/osal_backend.h`, `duneos/osal_freertos_port.h` and the allocator; 16-byte stack alignment holds on RISC-V |
| `kernel/duneos_kernel/src/osal_freertos_esp.c` | api, cfg, inc, rtos | OSAL | keep | the FreeRTOS backend, Espressif part: core pinning, `esp_timer`, the idle-hook table, pthread keys |
| `kernel/duneos_kernel/src/osal_pthread.c` | cfg | OSAL | defer-29 | `#ifndef ESP_PLATFORM` host backend |
| `kernel/duneos_kernel/src/power/screen_power.h` | cfg, inc | none | keep | |
| `kernel/duneos_kernel/src/supervisor.c` | api, cfg, inc, isa | arch-ops | extract | `xt_set_exception_handler`, `XtExcFrame`, `EXCCAUSE_*` to `exc_xtensa.c` behind `duneos_arch_exception_t`; RISC-V `mcause` path is new |
| `kernel/duneos_kernel/src/symbols.c` | api, inc | abi | keep | exports `esp_restart`, lwip sockets |
| `kernel/duneos_kernel/include/duneos/vfs_socket.h` | inc | none | keep | the socket bridge's header (lwIP types), included only by the bridge and `symbols.c` |
| `kernel/duneos_kernel/src/vfs/vfs_socket.c` | inc | none | keep | sockets as native fds (VFS-NATIVE-01 S3): the one file that calls lwIP's socket functions and wraps the netconn callback; same lwIP API on the P4 |
| `kernel/duneos_kernel/src/drivers/net/socket_abi_freeze.c` | cfg, inc | none | keep | compile-time freeze of `duneos/socket.h` against the compiled lwIP (NET-LWIP-01 P4); the P4 build must pass it too |
| `kernel/duneos_kernel/src/vfs.c` | api, cfg, inc | none | keep | the restart handler and the reset reason; the SD card is `duneos/sd_slot.h` |
| `kernel/duneos_kernel/src/vfs/vfs_fat.c` | api | none | keep | FatFS's own core (`f_*`) and `ff_diskio_*` over the SD card; no `vfs_fat.c` of ESP-IDF. A P4 board with an SD card keeps it as is |
| `kernel/duneos_kernel/src/vfs_dev.c` | cfg | none | keep | the native devfs backend (VFS-NATIVE-01 S2, no `esp_vfs`); `CONFIG_ESP_CONSOLE_USB_CDC` gates the CDC node |
| `kernel/duneos_kernel/src/vfs_poll.c` | cfg | none | keep | `ESP_PLATFORM` split around the device entry point; the translation is pure |

## Loader

| File | Kinds | Interface | Phase 28 action | Note |
| --- | --- | --- | --- | --- |
| `kernel/duneos_loader/CMakeLists.txt` | cfg, isa | none | keep | `idf_component_register` |
| `kernel/duneos_loader/Kconfig` | cfg, isa | none | retarget | exec-pool options `depends on IDF_TARGET_ARCH_XTENSA`; add the RISC-V arm |
| `kernel/duneos_loader/include/duneos/loader.h` | api | abi | keep | `esp_err_t` in the public API |
| `kernel/duneos_loader/src/captured_stdout.c` | api | none | keep | `esp_err_t` mapping |
| `kernel/duneos_loader/src/loader.c` | api, cfg, inc, isa | arch-ops | extract | Xtensa relocs and `apply_slot0_op` to `loader_reloc_xtensa.c`, the RISC-V relocation arithmetic is already `arch/riscv32/reloc/loader_reloc_riscv.c`; the P4 runs loaded code from the data pool and writes it back and invalidates the instruction cache (`load_commit_exec`), the board run is open |

## lib/, libdune, SDK

| File | Kinds | Interface | Phase 28 action | Note |
| --- | --- | --- | --- | --- |
| `lib/elf/elf_parse.c` | isa | none | keep | ignores `.xtensa*` sections; check what RISC-V attribute sections do |
| `lib/elf/include/duneos/elf.h` | isa | none | keep | Xtensa and RISC-V reloc tables both present |
| `lib/elf/include/duneos/loader_limits.h` | isa | arch-ops | extract | `DUNEOS_LOADER_MACHINE_XTENSA` becomes the arch's machine field |
| `libdune/src/libdune_sys.c` | api | abi | keep | calls `sys.esp_restart` and `esp_get_free_heap_size` through the table |

## arch/

| File | Kinds | Interface | Phase 28 action | Note |
| --- | --- | --- | --- | --- |
| `arch/riscv32/arch.cmake` | cfg, isa | arch.cmake | keep | the RISC-V module (ADR 072): compiles the portable HAL files of `arch/xtensa_esp32s3/hal/` plus `reloc/loader_reloc_riscv.c`; `hal_wifi.c` only when a board enables the native WiFi driver |
| `arch/riscv32/uart_idf_guard.cmake` | tool | arch.cmake | keep | refuses the comparison UART backend (`DUNEOS_HAL_UART_BACKEND=idf`) on a board whose OTG PHY shares pads with a UART on GPIO24-27: that driver would cut the board's own USB |
| `arch/riscv32/hal/hal_dsi_display.c` | api, inc | HAL | keep | the DSI bus, DPI scan-out and its vsync buffer flip (an OSAL semaphore from the refresh ISR), PHY LDO and PPA behind `duneos/hal_dsi_display.h` (ADR 075); P4-only, every failure an -errno |
| `arch/riscv32/hal/hal_usb.c` | api, inc | HAL | keep | the ESP32-P4's PHY selector, the two words that survive a reset, the low-power watchdog and the core reset behind `duneos/hal_usb.h` (ADR 072 addendum); empty unless the board declares `usb.otg_port` |
| `arch/xtensa_esp32/arch.cmake` | cfg, isa | arch.cmake | keep | plain ESP32 guard |
| `arch/xtensa_esp32/hal/hal_eth.c` | api, inc | HAL | port | RMII EMAC; P4 EMAC clock and PHY pins differ |
| `arch/xtensa_esp32/hal/hal_phy.c` | api, inc | HAL | port | MDIO PHY bring-up; re-check against the P4 EMAC |
| `arch/xtensa_esp32/hal/hal_exec_ram.c` | inc | HAL | port | reserves the plain ESP32's IRAM-only range from the heap for the loader's exec pool; a target with no instruction-only RAM returns -ENOTSUP |
| `arch/xtensa_esp32s3/arch.cmake` | cfg, isa | arch.cmake | extract | add `loader_reloc_xtensa.c` and `exc_xtensa.c` |
| `arch/xtensa_esp32s3/hal/hal_adc.c` | api, cfg, inc, isa | HAL | port | the one-shot read on `hal/adc_ll.h`, any unit and channel, for the ESP32 and the ESP32-S3; ADC unit and channel map differ; keep unit ids 1-based |
| `arch/xtensa_esp32s3/hal/hal_adc_idf.c` | api, inc | HAL | port | the driver-based backend: `DUNEOS_HAL_ADC_BACKEND=idf` for the comparison, and the RISC-V chips |
| `arch/xtensa_esp32s3/hal/hal_encoder.c` | api, cfg, inc | HAL | port | PCNT API unchanged; copy (its pad reads and wake levels go through `hal_gpio.h` and a private wake-level header, no `driver/gpio.h`) |
| `arch/xtensa_esp32s3/hal/hal_flash.c` | api, inc | HAL | port | `esp_partition` read/write/erase of a named data partition, the LittleFS medium (VFS-NATIVE-01 S4); the P4 has the same API, copy |
| `arch/xtensa_esp32s3/hal/hal_gpio.c` | api, cfg, inc | HAL | port | GPIO register layer (`hal/gpio_ll.h`, `hal/rtc_io_ll.h`) through `ll_idf.h`, no `driver/gpio.h`; DuneOS is the one owner of the GPIO interrupt (own handler table, `ll_intr_alloc`); compiled for the S3, the ESP32 and, through `arch/riscv32`, the P4 (`SOC_GPIO_SUPPORT_PIN_HYS_FILTER`); pin ranges from `GPIO_IS_VALID_*` |
| `arch/xtensa_esp32s3/hal/hal_gpio_idf.c` | api, inc | HAL | port | the previous GPIO-driver backend, built only by `DUNEOS_HAL_GPIO_BACKEND=idf` for the comparison; deleted by the next stage |
| `arch/xtensa_esp32s3/hal/hal_gpio_probe.c` | cfg, inc | HAL | port | comparison probe (`DUNEOS_HAL_GPIO_PROBE=1`): reads every pad's configuration back after boot; drives nothing; never shipped |
| `arch/xtensa_esp32s3/hal/hal_heap.c` | api, inc | HAL | port | calibration build only: `heap_caps_walk_all` and `soc_memory_regions` give each heap region's size, free and largest block; the P4 has the same API, copy |
| `arch/xtensa_esp32s3/hal/hal_heap_map.c` | api, cfg, inc, isa | HAL | port | the S3's idle 32 KB bank (back to the allocator, served first) and 16 KB data-cache half (a fixed /tmp chunk pool): `SOC_RESERVE_MEMORY_REGION`, `heap_caps_add_region_with_caps`, ESP-IDF 6.1.1 region rows; empty on every other chip, so the P4 and the plain ESP32 take it unchanged |
| `arch/xtensa_esp32s3/hal/hal_i2c.c` | api, cfg, inc | HAL | port | the I2C master on `hal/i2c_ll.h` (ADR 085, LL-5); the same file on the ESP32-P4 |
| `arch/xtensa_esp32s3/hal/ll_i2c_xfer.h` | cfg, inc, isa | HAL | port | the transfer engine, no ESP-IDF include but the LL ones; host-tested against a register fake |
| `arch/xtensa_esp32s3/hal/hal_i2c_idf.c` | api, inc | HAL | port | the previous driver-based backend, built only by `DUNEOS_HAL_I2C_BACKEND=idf` for the comparison; deleted by the next stage |
| `arch/xtensa_esp32s3/hal/hal_i2c_probe.c` | cfg, inc | HAL | port | comparison probe (`DUNEOS_HAL_I2C_PROBE=1`): reads the I2C timing and pad registers back; never shipped |
| `arch/xtensa_esp32s3/hal/hal_i2s.c` | api, inc | HAL | port | `driver/i2s_std` unchanged; copy |
| `arch/xtensa_esp32s3/hal/hal_ir.c` | api, inc | HAL | port | RMT API unchanged; copy |
| `arch/xtensa_esp32s3/hal/hal_ledstrip.c` | api, inc | HAL | port | RMT TX and simple encoder, as `hal_ir.c`; `soc_caps.h` memory-block size; copy |
| `arch/xtensa_esp32s3/hal/hal_logic.c` | api, inc | HAL | port | busy-wait on `esp_cpu_get_cycle_count` and raw `soc/gpio_reg.h`; rewrite for the RISC-V cycle counter and GPIO register map |
| `arch/xtensa_esp32s3/hal/hal_pwm.c` | api, inc | HAL | port | LEDC register layer (`hal/ledc_ll.h`) through `ll_idf.h`, no `driver/ledc.h`; compiled for the S3, the ESP32 and, through `arch/riscv32`, the P4 (`SOC_LEDC_GAMMA_CURVE_FADE_SUPPORTED` branch), copy |
| `arch/xtensa_esp32s3/hal/hal_pwm_probe.c` | api, cfg, inc | HAL | port | comparison probe (`DUNEOS_HAL_PWM_PROBE=1`): reads the LEDC registers back and samples the pad; never shipped |
| `arch/xtensa_esp32s3/hal/hal_random.c` | api, inc | HAL | port | `esp_fill_random` behind `hal_random.h` (getentropy); the P4 has the same call, copy |
| `arch/xtensa_esp32s3/hal/hal_raw80211.c` | api, inc | HAL | port | `esp_wifi_80211_tx` and the blob's `ieee80211_raw_frame_sanity_check` override (needs `-zmuldefs`); no radio on the P4, board leaves `/dev/raw80211` off |
| `arch/xtensa_esp32s3/hal/hal_sleep.c` | api, cfg, inc | HAL | port | deep sleep (ADR 067): ext1 wake on one RTC GPIO with its RTC pull, RTC peripherals and slow memory kept on, timer wake, wake-cause read; the P4 has deep sleep with a different RTC GPIO map and `lp` domains, rewrite the pin arming |
| `arch/xtensa_esp32s3/hal/hal_spi.c` | api, cfg, inc | HAL | port | the SPI master on `hal/spi_ll.h` (ADR 085), for the S3 and the ESP32 |
| `arch/xtensa_esp32s3/hal/ll_spi_xfer.h` | inc | HAL | port | the transfer engine, no ESP-IDF include but the LL ones; host-tested against a fake controller |
| `arch/xtensa_esp32s3/hal/hal_spi_idf.c` | api, inc | HAL | port | `spi_master`, for the C3 and the P4 |
| `arch/xtensa_esp32s3/hal/hal_time.c` | api, inc | HAL | port | `esp_timer` unchanged; copy |
| `arch/xtensa_esp32s3/hal/hal_usb.c` | api, cfg, inc, isa | HAL | port | the ESP32-S3's connector: the two words a reset keeps, the PHY selector, the ROM's download mode; the P4's is `arch/riscv32/hal/hal_usb.c` |
| `arch/xtensa_esp32s3/hal/hal_usb_dwc2.c` | inc | HAL | port | TinyUSB's DWC2 driver with DuneOS's port layer, S3 and P4 |
| `arch/xtensa_esp32s3/hal/hal_usb_otg.c` | api, cfg, inc, isa | HAL | port | the full-speed OTG controller on `hal/usb_wrap_ll.h`, S3 and P4: clock, reset, PHY, signals, interrupt, cache |
| `arch/xtensa_esp32s3/hal/hal_uart.c` | api, cfg, inc | HAL | port | `hal/uart_ll.h` on the ESP32, S3 and P4 (LL-6); copy |
| `arch/xtensa_esp32s3/hal/hal_uart_idf.c` | api, inc | HAL | port | the previous UART-driver backend, built only for the comparison; deleted by a later stage |
| `arch/xtensa_esp32s3/hal/hal_uart_probe.c` | api, cfg, inc | HAL | port | comparison probe: reads the UART registers back and times a line; never shipped |
| `arch/xtensa_esp32s3/hal/ll_pad.h` | cfg, inc | HAL | port | the pad calls of the HAL files: ESP-IDF's, except on the ESP32-P4's connector pads (GPIO24-27) while the PHYs are swapped, where only the IO MUX field is written (a USB controller's pad bit is never touched); `CONFIG_IDF_TARGET_ESP32P4` branch |
| `arch/xtensa_esp32s3/hal/ll_idf.h` | api, cfg, inc, isa | HAL | port | the thin layer under every HAL file on `hal/<x>_ll.h` (ADR 085): ESP-IDF 6.1.1 version guard, clock and reset gate lock, clock tree, pad reservation, ADC lock, power and calibration, the S3's PLL count for the USB PHY; another SDK writes its own |
| `arch/xtensa_esp32s3/hal/hal_usj.c` | api, cfg, inc | HAL | port | the serial half of USB Serial/JTAG on `hal/usb_serial_jtag_ll.h`, every Espressif chip that has the port |
| `arch/xtensa_esp32s3/hal/hal_wifi.c` | api, cfg, inc | HAL | port | the WiFi HAL over `esp_wifi_*` and `esp_wifi_internal_*`; how the driver comes up is `wifi_backend.h`; no on-chip radio on the P4, so an esp_hosted/companion backend replaces it |
| `arch/xtensa_esp32s3/hal/hal_wifi_idf.c` | api, inc | HAL | port | the driver through ESP-IDF's `esp_wifi` wrapper and event loop: the plain ESP32, the C3 and the comparison build |
| `arch/xtensa_esp32s3/hal/wifi_backend.h` | api, inc | HAL | port | what `hal_wifi.c` asks of the two ways to bring the driver up |
| `arch/xtensa_esp32s3/hal/wifi_blob.c` | api, cfg, inc | HAL | port | bring-up and shutdown of the ESP32-S3 blob, and the names ESP-IDF's `wifi_init.c` gave the image |
| `arch/xtensa_esp32s3/hal/wifi_blob_osi.c` | api, cfg, inc, isa | HAL | port | the blob's OS adapter table: interrupts, clocks, PHY, NVS, random; one per SoC |
| `arch/xtensa_esp32s3/hal/wifi_blob_osal.c` | api, inc | HAL | port | the adapter members the OSAL answers |
| `arch/xtensa_esp32s3/hal/wifi_blob_trace.c` | api, inc, rtos | HAL | keep | tracing build only (a configure-time switch, no shipped profile): link-time wrappers that log the NVS calls and `esp_event_post` ids the WiFi stack makes; leaves with the adapter |
| `arch/xtensa_esp32s3/hal/hal_wifi_hosted.c` | api, inc | HAL | keep | the backend of a board whose radio is an ESP32-C6 companion on SDIO slot 1: esp_hosted for the transport, esp_wifi_remote for `esp_wifi_*` and the frame hooks; `hal_wifi.h` is unchanged |
| `arch/xtensa_esp32s3/hal/hal_companion_hosted.c` | api, inc | HAL | keep | the esp_hosted OTA backend of `hal_companion.h` (begin, write, end, activate over the SDIO link the WiFi HAL brings up); a non-esp_hosted companion is another `hal_companion_*.c` |
| `arch/xtensa_esp32s3/hal/hal_lwip_dhcps.c` | inc | HAL | port | the DHCP server seam over ESP-IDF's `dhcpserver` (lwIP `dhcps_*`), run on the TCP/IP thread; the P4 runs the same IDF lwIP, copy |
| `arch/xtensa_esp32s3/hal/lwip_start_idf.c` | api, inc | HAL | port | `tcpip_init` plus IDF's TCP ISN hook (`lwip_default_hooks.h`), skipped when a TCP/IP thread already runs (`sys_thread_tcpip`); the P4 runs the same IDF lwIP, copy |
| `arch/xtensa_esp32s3/sched/dsched_esp32s3.c` | isa | HAL | keep | the scheduler's clock, alarms, directed interrupt and second core on the ESP32-S3 (ADR 089); another chip brings its own |
| `arch/xtensa_esp32s3/sched/dsched_esp32s3.h` | isa | HAL | keep | what the start code of an image calls |
| `arch/xtensa_esp32s3/sched/esp32s3_regs.h` | isa | HAL | keep | our own list of the registers that port uses |
| `arch/xtensa_lx7/sched/dsched_port_xtensa.c` | isa | HAL | keep | the scheduler port of the Xtensa LX7 cores |
| `arch/xtensa_lx7/sched/dsched_xtensa.h` | isa | HAL | keep | the saved frame and the per-core record of that port |

## platform/ and the build root

| File | Kinds | Interface | Phase 28 action | Note |
| --- | --- | --- | --- | --- |
| `CMakeLists.txt` | isa | none | keep | only the default board name `esp32s3-devkitc`; the SDK comes from the board's `sdk:` |
| `platform/esp_idf/duneos_entry/CMakeLists.txt` | cfg | none | keep | `idf_component_register` of the entry component; the P4 reuses it as is |
| `platform/esp_idf/duneos_entry/platform.c` | api, cfg, inc | none | keep | reset reason, boot-stack size, the log's console file and the USB-Serial-JTAG console (`hal_usj.h`); same API on the P4 |
| `platform/esp_idf/duneos_entry/vfs_esp.c` | cfg, inc | none | keep | the esp_vfs passthrough of the console devices; serves reads, select and writes of the UART console file from `hal_uart.c`'s ring and writer lock while its console port is open; serves the USB-Serial-JTAG console handles from `hal_usj.c`, their reads from the terminal while a shell owns the port |
| `platform/esp_idf/duneos_entry/vfs_esp.h` | cfg, inc | none | keep | the libc originals behind the passthrough, and whether the console file is the USB-Serial-JTAG port |
| `platform/esp_idf/duneos_hosted/CMakeLists.txt` | cfg | none | keep | the component that carries esp_hosted and esp_wifi_remote, built only for a board that declares the companion transport; drops esp_hosted's boot constructor |
| `platform/esp_idf/duneos_hosted/idf_component.yml` | cfg | none | keep | the exact pins of esp_hosted, esp_wifi_remote and what they pull in |
| `platform/esp_idf/sched/esp_timer/CMakeLists.txt` | cfg | none | keep | puts that esp_timer in the place of ESP-IDF's |
| `platform/esp_idf/sched/esp_timer/Kconfig` | cfg | none | keep | reads ESP-IDF's esp_timer options, which its headers need |
| `platform/esp_idf/sched/esp_timer/esp_timer_dsched.c` | api, inc | none | keep | ESP-IDF's esp_timer calls over the scheduler's timers, for the drivers that use them |
| `platform/esp_idf/sched/freertos/CMakeLists.txt` | cfg, isa | none | keep | the component that takes ESP-IDF's FreeRTOS's place on DuneOS's own scheduler; ESP32-S3 only; goes when `platform/esp_idf/sched/ledger.yaml` is empty |
| `platform/esp_idf/sched/freertos/Kconfig` | cfg | none | keep | reads ESP-IDF's FreeRTOS options, which its headers need |
| `platform/esp_idf/sched/freertos/boot_guard_s3.c` | api, inc | none | keep | failed starts counted in RTC memory, then the ROM's download mode; ESP32-S3 registers |
| `platform/esp_idf/sched/freertos/fault_record.c` | api, inc, isa, rtos | none | keep | both cores at the moment of a panic or a watchdog, kept in RTC memory for the next start's log; ESP32-S3 only |
| `platform/esp_idf/sched/freertos/flash_stop.c` | api, inc, isa, rtos | none | keep | stops the other core around a flash write from the scheduler's directed interrupt; ESP32-S3 only; goes with ESP-IDF's flash driver |
| `platform/esp_idf/sched/freertos/include/duneos/rtos_local.h` | cfg | none | keep | what that image keeps with every task; ESP32-S3 only |
| `platform/esp_idf/sched/freertos/libc.c` | api, inc, rtos | none | keep | the C library's locks and sleep on the scheduler's mutexes; ESP32-S3 only |
| `platform/esp_idf/sched/freertos/rtos_internal.h` | api, cfg, inc, rtos | none | keep | ESP32-S3 only; goes when `platform/esp_idf/sched/ledger.yaml` is empty |
| `platform/esp_idf/sched/freertos/rtos_port.c` | api, cfg, inc, isa, rtos | none | keep | start, critical sections, interrupt lines and idle of that scheduler under ESP-IDF; ESP32-S3 only; goes when `platform/esp_idf/sched/ledger.yaml` is empty |
| `platform/esp_idf/sched/freertos/rtos_queue.c` | api, cfg, inc, rtos | none | keep | ESP32-S3 only; goes when `platform/esp_idf/sched/ledger.yaml` is empty |
| `platform/esp_idf/sched/freertos/rtos_task.c` | cfg, rtos | none | keep | ESP32-S3 only; goes when `platform/esp_idf/sched/ledger.yaml` is empty |
| `platform/esp_idf/sched/pthread/CMakeLists.txt` | cfg | none | keep | puts `kernel/duneos_posix`'s threads in the place of ESP-IDF's component |
| `platform/esp_idf/sched/pthread/Kconfig` | cfg | none | keep | reads ESP-IDF's pthread options, which its headers need |
| `platform/esp_idf/setup.cmake` | cfg, isa, tool | none | keep | `SDKCONFIG_DEFAULTS`, `IDF_TARGET` from the board, `project.cmake`; the P4 only changes `idf_target.txt` |
| `platform/pico_sdk/bare_console.c` | inc | none | keep | the RP2350 bare image's console includes TinyUSB's `tusb.h`; not an ESP-IDF include, listed because the scan names vendor headers |
| `platform/pico_sdk/bare_usb.c` | inc | none | keep | the RP2350 bare image's USB descriptors, against TinyUSB's `tusb.h`; not ESP-IDF |
| `platform/pico_sdk/kernel/usb_cdc.c` | inc | none | keep | the RP2350 kernel's `/dev/ttyGS0`, against TinyUSB's `tusb.h`; not ESP-IDF |

## dbt and bspgen

| File | Kinds | Interface | Phase 28 action | Note |
| --- | --- | --- | --- | --- |
| `tools/dbt/applibc.py` | isa, tool | none | retarget | builds the pinned PicoLibc per toolchain and machine flags; the CMake processor is `xtensa` or `riscv` by compiler prefix, Cortex-M and x86_64 need a branch and a toolchain file |
| `tools/dbt/board_facts.py` | tool, isa | none | keep | the RTC GPIO table of `power.wake_pin` names the chips |
| `tools/dbt/builddir.py` | cfg | none | keep | |
| `tools/dbt/builder.py` | isa | none | keep | `STRIP_SECTIONS` names the Xtensa `.xtensa.info`/`.xt.*` sections; absent on RISC-V, where `objcopy -R` ignores it |
| `tools/dbt/libclayout.py` | cfg, tool | none | keep | measures the app and kernel libc headers with the build's machine flags; the kernel side needs ESP-IDF's `esp_libc/platform_include` |
| `tools/dbt/relocprune.py` | isa | none | keep | `EM_XTENSA` guard and the Xtensa reloc numbers; a RISC-V image is returned unchanged |
| `tools/dbt/board_reset.py` | tool | none | keep | takes a running native-USB board to ROM download for esptool |
| `tools/dbt/capabilities.py` | cfg, tool | none | keep | console and USB-reset rules by `CONFIG_ESP_CONSOLE_*` |
| `tools/dbt/capability_map.py` | cfg | none | keep | reads `sdkconfig.board` |
| `tools/dbt/ci_matrix.py` | isa | none | keep | already maps non-Xtensa CPUs to `riscv32` |
| `tools/dbt/cli.py` | cfg, isa | none | keep | the `posix --probe` help names `xtensa-esp32s3-elf-gcc` |
| `tools/dbt/companion.py` | cfg, isa, tool | none | keep | `dbt companion build` runs the repository's ESP-IDF over the esp_hosted slave project and checks the ESP32-C6 chip id; a companion that is not an ESP chip needs another recipe |
| `tools/dbt/deps.py` | cfg, isa, tool | none | keep | `dbt deps`: reads `third_party/DEPENDENCIES.yaml`, the ESP-IDF tree and the blob archives of a build to check pins and report static sizes |
| `tools/dbt/constants.py` | isa | none | keep | `XTENSA_CPUS`, `CFLAGS_XTENSA`; `RISCV_CPUS` (with `esp32p4`) and `CFLAGS_RISCV` already exist |
| `tools/dbt/flashimg.py` | isa | none | keep | flashes through `plugin.flash_partition`; the sysbin layout is board data |
| `tools/dbt/iramcheck.py` | isa | none | keep | reads Xtensa code: what an interrupt reaches during a flash write stays in internal RAM |
| `tools/dbt/kernel.py` | cfg, isa | none | keep | `--sched dsched` is for the ESP32-S3 |
| `tools/dbt/magic.py` | isa, tool | none | retarget | allow-list names `arch/xtensa_esp32s3/hal/*`; add `arch/riscv32/hal/*` (`ESP32P4` is already in the subsystem table) |
| `tools/dbt/posix_inventory.py` | cfg, isa, tool | toolchain-plugin | keep | POSIX header probe compiles with the Xtensa prefix and `CFLAGS_XTENSA`; the recorded probe is Xtensa-only until a RISC-V board exists |
| `tools/dbt/qemu.py` | cfg, isa, tool | none | keep | `qemu-xtensa` boards only; no P4 emulation, P4 is board-run |
| `tools/dbt/qemu_shell.py` | isa, tool | none | keep | the shell session of `dbt qemu`: the shipped uart_shell on the emulated UART, `qemu-system-xtensa` only |
| `tools/dbt/rambudget.py` | cfg, isa | none | keep | a cpu outside `XTENSA_CPUS` carves no exec pool (`CONFIG_DUNEOS_EXEC_POOL_KB` is Xtensa-only), so the exec-pool row reports code in the data pool |
| `tools/dbt/release.py` | cfg, isa | none | keep | `CHIP_FAMILIES` already names `esp32p4` |
| `tools/dbt/sdkconfig_check.py` | cfg, tool | none | keep | |
| `tools/dbt/serial_ports.py` | tool | none | keep | esptool reset flags |
| `tools/dbt/stackusage.py` | isa | none | keep | 16-byte alignment holds on RISC-V |
| `tools/dbt/system.py` | cfg, tool | none | keep | |
| `tools/dbt/toolchain/__init__.py` | cfg, isa, tool | toolchain-plugin | keep | `RISCV_CPUS` already maps to `riscv32`; only a board with no `cpu` field falls back to `xtensa-esp32s3` |
| `tools/dbt/toolchain/_esp_idf_env.py` | cfg, isa, tool | toolchain-plugin | retarget | ESP-IDF locating, environment and install wizard (moved from `setup.py`); the install hint names `esp32s3`, add `esp32p4` |
| `tools/dbt/toolchain/_esp_image.py` | isa, tool | toolchain-plugin | keep | builds the ESP32-S3 test images that live in SRAM; the load address and the chip number are that chip's |
| `tools/dbt/toolchain/esp_idf.py` | cfg, isa, tool | toolchain-plugin | retarget | the `riscv32-esp-elf-` prefix and `CFLAGS_RISCV` exist; the RISC-V branch passes `-march` from `RISCV_MARCH` (`rv32imafc` for the P4) and `-mabi` from `riscv_float_abi` (`ilp32f` for the P4, `ilp32` for the others) |
| `tools/dbt/toolchain/_kernel_image.py` | cfg, tool | toolchain-plugin | keep | builds the kernel without ESP-IDF; it reads the board's `sdkconfig.board` lines |
| `tools/dbt/toolchain/pico_sdk.py` | cfg | toolchain-plugin | keep | the neutral plugin of the RP2350: it names `sdkconfig` only to say it has none |
| `tools/dbt/tui.py` | cfg | none | keep | builds, flashes and monitors through the plugin |
| `tools/duneos-bspgen.py` | cfg, isa, tool | none | retarget | `esp32p4` is already in `VALID_CPUS`; the `sdkconfig.board` values (PSRAM, flash, USB OTG HS) are the work |

## Network stack (NET-LWIP-01, option A)

Decided 2026-12-17 ([ADR 013](../docs/adr/013-network-architecture.md) addendum): ESP-IDF's lwIP on
ESP-IDF targets, behind a seam; upstream lwIP vendored at the first non-ESP-IDF target. Every lwIP
touchpoint above is `keep` for the P4: `wifi_netif.c`, the socket bridge `vfs/vfs_socket.c`, the socket
export block of `symbols.c`, the compile-time freeze `socket_abi_freeze.c`, and the stack start
(`arch/xtensa_esp32s3/hal/lwip_start_idf.c`). Vendoring `third_party/lwip` is `defer-29`: only a
target with no SDK lwIP needs it. `arch/xtensa_esp32s3/hal/hal_lwip_glue.c` (the empty replacement of
lwIP's `esp_vfs` registration) is ESP-IDF-specific and moves with any ESP-IDF target's arch. The
include list is enforced by `tools/dbt/tests/test_lwip_confinement.py`; the open question for the P4 is
whether its WiFi backend exposes the raw-frame hooks `hal_wifi.c` needs (ADR 013 addendum).

The one `esp_vfs` residue after VFS-NATIVE-01 S5 is `platform/esp_idf/duneos_entry/vfs_esp.c`
(moved out of `kernel/` by Phase 28.5, [ADR 065](../docs/adr/065-sdk-boundary.md)), a passthrough for ESP-IDF's console devices (`/dev/console`, `/dev/uart`, `/dev/usbserjtag`,
`/dev/secondary`, `/dev/cdcacm`). It names no ESP-IDF symbol (it calls the `__real_` libc names
the `--wrap` links keep), so it has no row; the core VFS mounts whatever `duneos_platform_console_backend()` returns,
and a native console backend is the first non-ESP-IDF target's (`defer-29`).
`vfs/vfs_abi_freeze.c` pins `struct dirent`, `struct stat` and `fd_set` for any port's libc.
`tools/dbt/tests/test_esp_vfs_allowlist.py` refuses a new `esp_vfs` registration or include.

## Phase 28 plan

Order: the extractions block the second ISA, then the new arch, then the values.

`extract`:

- [ ] `kernel/duneos_loader/src/loader.c`: relocations behind `duneos_arch_ops_t`
- [ ] `lib/elf/include/duneos/loader_limits.h`: machine id becomes an arch field
- [ ] `kernel/duneos_kernel/src/supervisor.c`: exception handler behind `duneos_arch_exception_t`
- [ ] `arch/xtensa_esp32s3/arch.cmake`: list the extracted reloc and exception sources

`port`:

- [ ] `arch/xtensa_esp32s3/hal/hal_adc.c`
- [ ] `arch/xtensa_esp32s3/hal/hal_adc_idf.c`
- [ ] `arch/xtensa_esp32s3/hal/hal_encoder.c`
- [ ] `arch/xtensa_esp32s3/hal/hal_flash.c`
- [ ] `arch/xtensa_esp32s3/hal/hal_gpio.c`
- [ ] `arch/xtensa_esp32s3/hal/hal_gpio_idf.c`
- [ ] `arch/xtensa_esp32s3/hal/hal_gpio_probe.c`
- [ ] `arch/xtensa_esp32s3/hal/hal_heap.c`
- [ ] `arch/xtensa_esp32s3/hal/hal_heap_map.c`
- [ ] `arch/xtensa_esp32s3/hal/hal_i2c.c`
- [ ] `arch/xtensa_esp32s3/hal/hal_i2c_idf.c`
- [ ] `arch/xtensa_esp32s3/hal/hal_i2c_probe.c`
- [ ] `arch/xtensa_esp32s3/hal/ll_i2c_xfer.h`
- [ ] `arch/xtensa_esp32s3/hal/hal_i2s.c`
- [ ] `arch/xtensa_esp32s3/hal/hal_ir.c`
- [ ] `arch/xtensa_esp32s3/hal/hal_ledstrip.c`
- [ ] `arch/xtensa_esp32s3/hal/hal_logic.c`
- [ ] `arch/xtensa_esp32s3/hal/hal_pwm.c`
- [ ] `arch/xtensa_esp32s3/hal/hal_pwm_probe.c`
- [ ] `arch/xtensa_esp32s3/hal/hal_sleep.c`
- [ ] `arch/xtensa_esp32s3/hal/hal_random.c`
- [ ] `arch/xtensa_esp32s3/hal/hal_spi.c`
- [ ] `arch/xtensa_esp32s3/hal/hal_spi_idf.c`
- [ ] `arch/xtensa_esp32s3/hal/hal_time.c`
- [ ] `arch/xtensa_esp32s3/hal/hal_usb.c`
- [ ] `arch/xtensa_esp32s3/hal/hal_usb_dwc2.c`
- [ ] `arch/xtensa_esp32s3/hal/hal_usb_otg.c`
- [ ] `arch/xtensa_esp32s3/hal/hal_usj.c`
- [ ] `arch/xtensa_esp32s3/hal/hal_uart.c`
- [ ] `arch/xtensa_esp32s3/hal/hal_uart_idf.c`
- [ ] `arch/xtensa_esp32s3/hal/hal_uart_probe.c`
- [ ] `arch/xtensa_esp32s3/hal/ll_idf.h`
- [ ] `arch/xtensa_esp32s3/hal/ll_spi_xfer.h`
- [ ] `arch/xtensa_esp32s3/hal/ll_pad.h`
- [ ] `arch/xtensa_esp32s3/hal/hal_raw80211.c`
- [ ] `arch/xtensa_esp32s3/hal/hal_wifi.c`
- [ ] `arch/xtensa_esp32s3/hal/hal_wifi_idf.c`
- [ ] `arch/xtensa_esp32s3/hal/wifi_backend.h`
- [ ] `arch/xtensa_esp32s3/hal/wifi_blob.c`
- [ ] `arch/xtensa_esp32s3/hal/wifi_blob_osi.c`
- [ ] `arch/xtensa_esp32s3/hal/wifi_blob_osal.c`
- [ ] `arch/xtensa_esp32s3/hal/hal_companion_hosted.c`
- [ ] `arch/xtensa_esp32s3/hal/hal_wifi_hosted.c`
- [ ] `arch/xtensa_esp32s3/hal/lwip_start_idf.c`
- [ ] `arch/xtensa_esp32s3/hal/hal_lwip_dhcps.c`
- [ ] `arch/xtensa_esp32/hal/hal_eth.c`
- [ ] `arch/xtensa_esp32/hal/hal_exec_ram.c`
- [ ] `arch/xtensa_esp32/hal/hal_phy.c`
- [ ] `kernel/duneos_kernel/src/drivers/usb/drv_usb.c`
- [ ] `kernel/duneos_kernel/src/drivers/usb/tusb/tusb_config.h`

`retarget`:

- [ ] `tools/dbt/applibc.py`
- [ ] `tools/dbt/toolchain/esp_idf.py`
- [ ] `tools/duneos-bspgen.py`
- [ ] `tools/dbt/magic.py`
- [ ] `tools/dbt/toolchain/_esp_idf_env.py`
- [ ] `kernel/duneos_kernel/CMakeLists.txt`
- [ ] `kernel/duneos_loader/Kconfig`
- [ ] `kernel/duneos_kernel/src/diag/measure.c`
- [ ] `kernel/duneos_kernel/src/diag/osal_conformance_target.c`

Not in the scan because it does not exist yet: `arch/riscv32/hal/` (the P4 needs no file of its own,
ADR 072) and `arch/riscv32/exception/` (no crash containment on RISC-V yet).
