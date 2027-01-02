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
| `kernel/duneos_kernel/include/duneos/backend/esp_idf/duneos/sys_backend.h` | api, cfg, inc | none | keep | the ESP-IDF names behind the kernel's few system calls: restart, free heap, memory a reset keeps, the ROM print, an error line |
| `kernel/duneos_kernel/include/duneos/backend/esp_idf_dsched/duneos/osal_backend.h` | api, inc | OSAL | keep | the same header for DuneOS's own scheduler in an ESP-IDF image: its spinlock is ESP-IDF's, because the critical sections nest |
| `kernel/duneos_kernel/include/duneos/sys_backend.h` | api | none | keep | the same calls on every other platform; it keeps the `ESP_ERR_*` values the loader uses inside |
| `kernel/duneos_kernel/include/duneos/vfs_errno.h` | api, cfg, inc | none | keep | `esp_err_t` codes on target; header-only so a host test runs it |
| `kernel/duneos_kernel/sources.cmake` | cfg, isa | arch.cmake | keep | the source list of the kernel; the measurement kernel's `measure_hi5.S` is added only on Xtensa |
| `kernel/duneos_kernel/src/api.c` | api | abi | keep | `esp_err_t` in the loader entry points |
| `kernel/duneos_kernel/src/diag/cpu_trial.c` | api, inc | none | keep | `esp_pm_configure` for the 240 MHz dynamic-frequency trial; compiled only into that build |
| `kernel/duneos_kernel/src/diag/measure.c` | api, cfg, inc, isa, rtos | none | retarget | the measurement build: ESP-IDF timer, GPIO and flash hooks; the level-5 sampler is Xtensa-only, so the RISC-V build keeps only the timer-lateness latency |
| `kernel/duneos_kernel/src/diag/osal_conformance_target.c` | api, inc, rtos | OSAL | retarget | the OSAL conformance run on a board (never in a shipped image): it seeds faults into the FreeRTOS backend and reaches its diagnostics hooks, so a second backend needs its own seeds |
| `kernel/duneos_kernel/src/diag/osal_timing.c` | api, inc | OSAL | keep | the times of the scheduler's calls, in the conformance build only: the cycle counter and the CPU's speed |
| `kernel/duneos_kernel/src/diag/osal_wake.c` | api, cfg, inc, isa | OSAL | keep | the conformance build only: the stages of a wake between two Xtensa cores |
| `kernel/duneos_kernel/src/diag/measure_sched.h` | api, cfg, inc | none | keep | the schedule, pairing and clock arithmetic of the measurement build; pure C, the one `esp_attr.h` include is behind `ESP_PLATFORM` |
| `kernel/duneos_kernel/src/drivers/audio/codec_es8311.c` | cfg, inc | none | keep | `sdkconfig.h` and `CONFIG_DUNEOS_AUDIO_PA_HOLD_OFF`; the codec registers go over `i2c_transfer`, the PA over `hal_gpio.h`; the register sequences are the SDK-neutral `lib/es8311` |
| `kernel/duneos_kernel/src/drivers/backlight/backlight.h` | cfg, inc | none | keep | `sdkconfig.h` and `CONFIG_DUNEOS_DRV_BACKLIGHT` |
| `kernel/duneos_kernel/src/drivers/input/enc_quadrature.c` | cfg, inc | none | keep | picks PCNT or GPIO fallback by Kconfig; PCNT exists on the P4 |
| `kernel/duneos_kernel/src/drivers/led/ledtrig_input.h` | cfg, inc | none | keep | `sdkconfig.h` and `CONFIG_DUNEOS_LEDTRIG_INPUT` |
| `kernel/duneos_kernel/src/drivers/net/wifi_netif.c` | inc | none | keep | link driver: registers `wlan0` with the netdev registry over `hal_wifi.h`, no `struct netif` of its own, no esp_* type; host-tested |
| `kernel/duneos_kernel/src/drivers/net/lwip_sys_arch.c` | inc | none | keep | lwIP's operating system layer over `osal.h`: no SDK type, one file for every scheduler; host-tested |
| `kernel/duneos_kernel/src/drivers/net/lwip_window.c` | inc | none | keep | the bytes read from a socket that lwIP has not been told of: no SDK type, one file for every scheduler |
| `kernel/duneos_kernel/src/drivers/net/netdev.c` | inc | none | keep | netdev registry: owns each lwIP `struct netif`, reconciled on the TCP/IP thread through `tcpip_callback`; host-tested |
| `kernel/duneos_kernel/src/drivers/net/wifi_ap_netif.c` | inc | none | keep | link driver: registers the soft-AP `ap0` (192.168.4.1/24) with the netdev registry over `hal_wifi.h`, no `struct netif` of its own, no esp_* type; host-tested |
| `kernel/duneos_kernel/src/drivers/storage/sd_slot_sdmmc.c` | api, inc | none | keep | the SD card on an SDMMC controller (the Guition): `sdmmc_host_*`, `sdmmc_card_init`, the on-chip LDO. A `duneos_sd_host_t` for the controller under `sd_card.c` replaces it |
| `kernel/duneos_kernel/src/drivers/usb/drv_usb.c` | api, inc | none | port | starts the device; the chip is behind `hal_usb.h`; left of ESP-IDF: the shutdown handler, the reset reason and, on the P4, the USB-Serial/JTAG driver of mode B |
| `kernel/duneos_kernel/src/drivers/usb/drv_usb_cdc.c` | inc | none | keep | TinyUSB's CDC class; takes the log's lines |
| `kernel/duneos_kernel/src/drivers/usb/drv_usb_msc_io.c` | inc | none | keep | TinyUSB's MSC callbacks |
| `kernel/duneos_kernel/src/drivers/usb/drv_usb_mtp_priv.h` | inc | none | keep | |
| `kernel/duneos_kernel/src/osal_esp_idf.c` | api, cfg, inc | OSAL | keep | what the OSAL takes from ESP-IDF whatever the scheduler: `heap_caps` and the task-watchdog record |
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
| `kernel/duneos_kernel/src/vfs/fat/fat_port.c` | cfg | none | keep | what FatFs (`third_party/fatfs`) asks of the system: disks over `sd_slot.h`, clock, memory, locks; `CONFIG_SPIRAM` picks the alignment of its buffers |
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
| `lib/heap/dheap_port.h` | isa | none | keep | the heap's lock: interrupts of this core masked, one atomic word; Xtensa, RISC-V and the PC |
| `libdune/src/libdune_sys.c` | api | abi | keep | calls `sys.esp_restart` and `esp_get_free_heap_size` through the table |

## arch/

| File | Kinds | Interface | Phase 28 action | Note |
| --- | --- | --- | --- | --- |
| `arch/riscv32/arch.cmake` | cfg, isa | arch.cmake | keep | the RISC-V module (ADR 072): compiles the portable HAL files of `arch/xtensa_esp32s3/hal/` plus `reloc/loader_reloc_riscv.c`; `hal_wifi.c` only when a board enables the native WiFi driver |
| `arch/riscv32/uart_idf_guard.cmake` | tool | arch.cmake | keep | refuses the comparison UART backend (`DUNEOS_HAL_UART_BACKEND=idf`) on a board whose OTG PHY shares pads with a UART on GPIO24-27: that driver would cut the board's own USB |
| `arch/riscv32/hal/hal_dsi_display.c` | api, cfg, inc | HAL | keep | the DSI link, the panel's commands, the scan-out by the AXI DMA and its buffer flip behind `duneos/hal_dsi_display.h` (ADR 075, ADR 085), on the LL headers; ESP-IDF's PHY LDO; P4-only, every failure an -errno |
| `arch/riscv32/hal/hal_dsi_display_idf.c` | api, inc | HAL | keep | the comparison backend on `esp_lcd` and the PPA driver, never in a shipped image |
| `arch/riscv32/hal/hal_dsi_probe.c` | api, inc | HAL | keep | comparison probe of the two, never in a shipped image |
| `arch/riscv32/hal/hal_ldo_probe.c` | api, inc | HAL | keep | notes every request to the ESP32-P4's supply outputs and their registers, never in a shipped image |
| `arch/riscv32/hal/ll_ldo.c` | api, cfg, inc | HAL | keep | the ESP32-P4's supply outputs; built only when `DUNEOS_HAL_LDO_BACKEND=ll` asks, ESP-IDF's driver has them otherwise |
| `arch/riscv32/hal/ll_ppa.c` | api, cfg, inc | HAL | keep | the pixel accelerator (scale, rotate, mirror) with its two 2D-DMA channels |
| `arch/riscv32/hal/ll_ppa.h` | inc | HAL | keep | its operations; room for the blending engine |
| `arch/riscv32/hal/ll_dma2d.h` | inc | HAL | keep | who has which channel of the 2D DMA, and their set-up |
| `arch/riscv32/hal/hal_usb.c` | api, inc | HAL | keep | the ESP32-P4's PHY selector, the two words that survive a reset, the low-power watchdog and the core reset behind `duneos/hal_usb.h` (ADR 072 addendum); empty unless the board declares `usb.otg_port` |
| `arch/riscv32/hal/panic_keep.c` | api, inc | HAL | keep | the cause, address and calls of an ESP32-P4 panic into the dmesg ring, in front of ESP-IDF's panic handler; goes with that handler |
| `arch/xtensa_esp32/arch.cmake` | cfg, isa | arch.cmake | keep | plain ESP32 guard |
| `arch/xtensa_esp32/hal/hal_eth.c` | api, inc, isa | HAL | port | the RMII MAC and its DMA on `hal/emac_ll.h`; the PHY (`duneos/eth_phy.h`) and the rings (`ll_emac_ring.h`) are portable; P4 EMAC clock and pads differ |
| `arch/xtensa_esp32/hal/hal_exec_ram.c` | inc | HAL | port | reserves the plain ESP32's IRAM-only range from the heap for the loader's exec pool; a target with no instruction-only RAM returns -ENOTSUP |
| `arch/xtensa_esp32s3/arch.cmake` | cfg, isa | arch.cmake | extract | add `loader_reloc_xtensa.c` and `exc_xtensa.c` |
| `arch/xtensa_esp32s3/hal/diag_irq.c` | api, cfg, inc, isa | HAL | keep | an interrupt raised by software, for the timing part of the conformance build; ESP32-S3 only |
| `arch/xtensa_esp32s3/hal/hal_adc.c` | api, cfg, inc, isa | HAL | port | the one-shot read on `hal/adc_ll.h`, any unit and channel, for the ESP32 and the ESP32-S3; ADC unit and channel map differ; keep unit ids 1-based |
| `arch/xtensa_esp32s3/hal/hal_adc_idf.c` | api, inc | HAL | port | the driver-based backend: `DUNEOS_HAL_ADC_BACKEND=idf` for the comparison, and the RISC-V chips |
| `arch/xtensa_esp32s3/hal/hal_encoder.c` | api, cfg, inc | HAL | port | the rotary encoder on `hal/pcnt_ll.h`; the ESP32-S3 only, the pulse counter of the P4 has the same LL names |
| `arch/xtensa_esp32s3/hal/ll_pcnt_enc.h` | inc | HAL | port | its counting engine, no ESP-IDF include but the LL one; host-tested against a register model |
| `arch/xtensa_esp32s3/hal/hal_encoder_idf.c` | api, cfg, inc | HAL | port | the previous driver-based backend, built only by `DUNEOS_HAL_PERIPH_BACKEND=idf` for the comparison; deleted by the next stage |
| `arch/xtensa_esp32s3/hal/hal_encoder_probe.c` | cfg, inc | HAL | port | comparison probe (`DUNEOS_HAL_PERIPH_PROBE=1`): turns the counter from the GPIO matrix constants, no pad and no knob; never shipped |
| `arch/xtensa_esp32s3/hal/hal_cache.c` | api, cfg, inc, isa | HAL | port | the S3's cache maintenance by address (`hal/cache_ll.h`), the answer to `esp_cache_msync` for the loader and ESP-IDF's drivers |
| `arch/xtensa_esp32s3/hal/hal_flash.c` | api | HAL | port | the flash of the S3 and the ESP32: partition table, windows through the caches, writes with `lib/norflash`; ESP-IDF's `esp_flash_*` callers land here |
| `arch/xtensa_esp32s3/hal/hal_gpio.c` | api, cfg, inc | HAL | port | GPIO register layer (`hal/gpio_ll.h`, `hal/rtc_io_ll.h`) through `ll_idf.h`, no `driver/gpio.h`; DuneOS is the one owner of the GPIO interrupt (own handler table, `ll_intr_alloc`); compiled for the S3, the ESP32 and, through `arch/riscv32`, the P4 (`SOC_GPIO_SUPPORT_PIN_HYS_FILTER`); pin ranges from `GPIO_IS_VALID_*` |
| `arch/xtensa_esp32s3/hal/hal_gpio_names.c` | api, cfg, inc | HAL | port | ESP-IDF's `gpio_*()` names, for the SD host, the SPI bus, the sleep code, the PHY and the companion's host, answered by `hal_gpio.c` |
| `arch/xtensa_esp32s3/hal/hal_gpio_idf.c` | api, inc | HAL | port | the previous GPIO-driver backend, built only by `DUNEOS_HAL_GPIO_BACKEND=idf` for the comparison; deleted by the next stage |
| `arch/xtensa_esp32s3/hal/hal_gpio_probe.c` | cfg, inc | HAL | port | comparison probe (`DUNEOS_HAL_GPIO_PROBE=1`): reads every pad's configuration back after boot; drives nothing; never shipped |
| `arch/xtensa_esp32s3/hal/hal_heap.c` | api, inc | HAL | port | calibration build only: each heap region's size, free and largest block, and what ESP-IDF's allocator would cost for the same blocks, from `lib/heap` |
| `arch/xtensa_esp32s3/hal/hal_heap_map.c` | api, cfg, inc, isa | HAL | port | the S3's idle RAM: checks at boot that the 32 KB bank of the heap's table serves, and tries the 16 KB data-cache half (a fixed /tmp chunk pool); empty on every other chip, so the P4 and the plain ESP32 take it unchanged |
| `arch/xtensa_esp32s3/hal/hal_i2c.c` | api, cfg, inc | HAL | port | the I2C master on `hal/i2c_ll.h` (ADR 085, LL-5); the same file on the ESP32-P4 |
| `arch/xtensa_esp32s3/hal/ll_i2c_xfer.h` | cfg, inc, isa | HAL | port | the transfer engine, no ESP-IDF include but the LL ones; host-tested against a register fake |
| `arch/xtensa_esp32s3/hal/hal_i2c_idf.c` | api, inc | HAL | port | the previous driver-based backend, built only by `DUNEOS_HAL_I2C_BACKEND=idf` for the comparison; deleted by the next stage |
| `arch/xtensa_esp32s3/hal/hal_i2c_probe.c` | cfg, inc | HAL | port | comparison probe (`DUNEOS_HAL_I2C_PROBE=1`): reads the I2C timing and pad registers back; never shipped |
| `arch/xtensa_esp32s3/hal/hal_i2s.c` | api, cfg, inc | HAL | port | the I2S on `hal/i2s_ll.h` and `ll_gdma.h`, the ESP32-S3 and the ESP32-P4; the plain ESP32 has its own DMA and no board of it plays |
| `arch/xtensa_esp32s3/hal/hal_i2s_idf.c` | api, inc | HAL | port | the previous driver-based backend, built only by `DUNEOS_HAL_PERIPH_BACKEND=idf`; deleted by the next stage |
| `arch/xtensa_esp32s3/hal/hal_i2s_probe.c` | cfg, inc | HAL | port | comparison probe (`DUNEOS_HAL_PERIPH_PROBE=1`): registers and rates of the port, silent; never shipped |
| `arch/xtensa_esp32s3/hal/ll_intr.h` | api, inc | HAL | port | the interrupt lines: take and free, with ESP-IDF's flags and handle |
| `arch/xtensa_esp32s3/hal/ll_intr.c` | api, cfg, inc, isa | HAL | port | the one owner of the CPUs' lines on the ESP32, the ESP32-S3 and the ESP32-P4; it also answers for ESP-IDF's `esp_intr_*()` names |
| `arch/xtensa_esp32s3/hal/ll_chip_idf.c` | api, cfg, inc | HAL | port | comparison backend of `ll_intr.h` and `ll_gates.h` (`DUNEOS_HAL_CHIP_BACKEND=idf`), never shipped |
| `arch/xtensa_esp32s3/hal/hal_chip_probe.c` | api, cfg, inc, isa | HAL | port | comparison probe (`DUNEOS_HAL_CHIP_PROBE=1`): two general timers as sources, the gate registers read back, no pad; never shipped |
| `arch/xtensa_esp32s3/hal/ll_gates.c` | api, cfg, inc | HAL | port | the one owner of the gates and of their users' counts; it also answers for ESP-IDF's `periph_*()`, `wifi_module_*()` and `phy_module_*()` names |
| `arch/xtensa_esp32s3/hal/ll_analog.c` | api, cfg, inc, isa | HAL | keep | the analog register bus, the SAR's power, the ADC units and offset codes, the S3's temperature for the PHY; on the ESP32, the S3 and the P4 |
| `arch/xtensa_esp32s3/hal/ll_rtc_intr.c` | api, inc | HAL | keep | the RTC block's shared interrupt (ESP32, S3) and the lock of its registers |
| `arch/xtensa_esp32s3/hal/ll_gdma.h` | cfg, inc | HAL | port | the general DMA under one set of names: `hal/gdma_ll.h` on the S3, `hal/ahb_dma_ll.h` on the P4 |
| `arch/xtensa_esp32s3/hal/ll_gdma.c` | cfg | HAL | port | the one allocator of its channels |
| `arch/xtensa_esp32s3/hal/hal_ir.c` | cfg, inc | HAL | port | infrared and sub-GHz pulses over `ll_rmt.h`, no ESP-IDF include |
| `arch/xtensa_esp32s3/hal/hal_ir_idf.c` | api, inc | HAL | port | the previous driver-based backend, built only by `DUNEOS_HAL_PERIPH_BACKEND=idf`; deleted by the next stage |
| `arch/xtensa_esp32s3/hal/ll_rmt.c` | api, inc | HAL | port | the RMT block's owner on `hal/rmt_ll.h`: channels, clock, interrupt; the ESP32 (transmit) and the ESP32-S3 |
| `arch/xtensa_esp32s3/hal/ll_rmt_xfer.h` | inc | HAL | port | its transmit and receive engines, no ESP-IDF include but the LL ones; host-tested against a register model |
| `arch/xtensa_esp32s3/hal/hal_rmt_probe.c` | cfg, inc | HAL | port | comparison probe (`DUNEOS_HAL_PERIPH_PROBE=1`): RMT registers, black strip frames, a transmitter heard on its own pad; never shipped |
| `arch/xtensa_esp32s3/hal/hal_ledstrip_idf.c` | api, inc | HAL | port | the previous driver-based backend, built only by `DUNEOS_HAL_PERIPH_BACKEND=idf`; `hal_ledstrip.c` itself includes no ESP-IDF header |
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
| `arch/xtensa_esp32s3/hal/hal_uart_idf.c` | api, cfg, inc | HAL | port | the previous UART-driver backend, built only for the comparison; deleted by a later stage |
| `arch/xtensa_esp32s3/hal/hal_uart_probe.c` | api, cfg, inc | HAL | port | comparison probe: reads the UART registers back and times a line; never shipped |
| `arch/xtensa_esp32s3/hal/ll_pad.h` | api, cfg, inc | HAL | port | the pad calls of the HAL files: ESP-IDF's, except on the ESP32-P4's connector pads (GPIO24-27) while the PHYs are swapped, where only the IO MUX field is written (a USB controller's pad bit is never touched); `CONFIG_IDF_TARGET_ESP32P4` branch |
| `arch/xtensa_esp32s3/hal/ll_idf.h` | api, cfg, inc, isa | HAL | port | the thin layer under every HAL file on `hal/<x>_ll.h` (ADR 085): ESP-IDF 6.1.1 version guard, clock and reset gate lock, clock tree, pad reservation, ADC lock, power and calibration, the S3's PLL count for the USB PHY; another SDK writes its own |
| `arch/xtensa_esp32s3/hal/hal_usj.c` | api, cfg, inc | HAL | port | the serial half of USB Serial/JTAG on `hal/usb_serial_jtag_ll.h`, every Espressif chip that has the port |
| `arch/xtensa_esp32s3/hal/hal_wifi.c` | api, cfg, inc | HAL | port | the WiFi HAL over `esp_wifi_*` and `esp_wifi_internal_*`; how the driver comes up is `wifi_backend.h`; no on-chip radio on the P4, so the companion backend (`src/drivers/net/hosted`) replaces it |
| `arch/xtensa_esp32s3/hal/hal_wifi_idf.c` | api, inc | HAL | port | the driver through ESP-IDF's `esp_wifi` wrapper and event loop: the plain ESP32, the C3 and the comparison build |
| `arch/xtensa_esp32s3/hal/wifi_backend.h` | api, inc | HAL | port | what `hal_wifi.c` asks of the two ways to bring the driver up |
| `arch/xtensa_esp32s3/hal/wifi_blob.c` | api, cfg, inc | HAL | port | bring-up and shutdown of the ESP32-S3 blob, and the names ESP-IDF's `wifi_init.c` gave the image |
| `arch/xtensa_esp32s3/hal/wifi_blob_osi.c` | api, cfg, inc, isa | HAL | port | the blob's OS adapter table: interrupts, clocks, PHY, NVS, random; one per SoC |
| `arch/xtensa_esp32s3/hal/wifi_blob_osal.c` | api, inc | HAL | port | the adapter members the OSAL answers |
| `arch/xtensa_esp32s3/hal/wifi_blob_trace.c` | api, inc, rtos | HAL | keep | tracing build only (a configure-time switch, no shipped profile): link-time wrappers that log the NVS calls and `esp_event_post` ids the WiFi stack makes; leaves with the adapter |
| `arch/riscv32/hal/hal_sdmmc.c` | api, inc | HAL | port | the SDMMC controller of the ESP32-P4 behind `duneos/hal_sdmmc.h`: gate, clock, pads, interrupt, cache, the turns of the two slots; the transfer itself is `ll_sdmmc_xfer.h`, host-tested |
| `arch/riscv32/hal/ll_sdmmc_xfer.h` | inc | HAL | port | one command and its data by DMA on `hal/sdmmc_ll.h`; host-tested on a simulated controller |
| `arch/riscv32/hal/sd_power_idf.c` | api | HAL | port | the memory card's supply through ESP-IDF's LDO driver |
| `arch/xtensa_esp32s3/hal/hosted_sdio.c` | api, inc | HAL | port | the SDIO transport of an ESP32-C6 companion on an SDMMC slot, through ESP-IDF's controller driver and `sdmmc_io_*`; everything above it (`src/drivers/net/hosted`) names no SDK |
| `arch/xtensa_esp32s3/hal/wifi_times.c` | api, inc | HAL | keep | measurement build only (`DUNEOS_WIFI_TIMES`): association and SAE times in the log |
| `arch/xtensa_esp32s3/hal/hal_crypto.c` | inc | HAL | port | SHA and AES engines on `hal/sha_ll.h` and `hal/aes_ll.h`; the P4 names the same functions, and has no user of them |
| `arch/xtensa_esp32s3/hal/hal_efuse.c` | api, cfg, inc | HAL | keep | the reading half of `esp_efuse.h`, for ESP-IDF's own callers; built for every chip |
| `arch/xtensa_esp32s3/hal/hal_flash_check.h` | api, cfg, inc, isa | HAL | port | the read-only and scratch builds of the first runs of `hal_flash.c`, never a shipped image |
| `arch/xtensa_esp32s3/hal/hal_flash_idf.c` | api, inc | HAL | port | `esp_partition` read, write, erase: the C3, the P4 and the measurement kernel |
| `arch/xtensa_esp32s3/hal/hal_flash_start.c` | api, cfg, inc | HAL | port | answers ESP-IDF's start-up in place of its flash driver, which then leaves the image |
| `arch/xtensa_esp32s3/hal/hal_lwip_dhcps.c` | inc | HAL | port | the DHCP server seam over ESP-IDF's `dhcpserver` (lwIP `dhcps_*`), run on the TCP/IP thread; the P4 runs the same IDF lwIP, copy |
| `arch/xtensa_esp32s3/hal/ll_flash.h` | api, cfg, inc, isa | HAL | port | the stop, the commands' clock and the reads by commands under `hal_flash.c`, for the S3 and the ESP32; each has its own transport and window |
| `arch/xtensa_esp32s3/hal/ll_flash_s3.h` | api, cfg, inc, isa | HAL | port | the S3's: SPIMEM1 (`hal/spimem_flash_ll.h`), invalidation by address |
| `arch/xtensa_esp32/hal/ll_flash_esp32.h` | cfg, inc, isa | HAL | port | the ESP32's: SPI1 (`hal/spi_flash_ll.h`), a cache and an MMU table per core, a window of 4 MiB |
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
| `platform/esp_idf/duneos_entry/console_dev.c` | api, cfg, inc | none | keep | the board's console as files, on `hal_uart.h` and `hal_usj.h`; of ESP-IDF, the ROM's character output before a port is open |
| `platform/esp_idf/duneos_entry/console_dev.h` | cfg, inc | none | keep | which ports the console is, from ESP-IDF's console options |
| `platform/esp_idf/log/CMakeLists.txt` | cfg | none | keep | puts that log in the place of ESP-IDF's component, with its headers |
| `platform/esp_idf/log/Kconfig` | cfg | none | keep | reads ESP-IDF's log options, which its headers need |
| `platform/esp_idf/log/idf_log.c` | api, cfg, inc | none | keep | ESP-IDF's log functions for its own libraries: to the console, and errors and warnings to the kernel's ring |
| `platform/esp_idf/heap/CMakeLists.txt` | cfg, isa | none | keep | the component `heap`, DuneOS's in the place of ESP-IDF's: `lib/heap` with the chip's table from `arch/` |
| `platform/esp_idf/heap/heap_caps.c` | api, cfg, inc, isa | none | keep | `heap_caps_*` as ESP-IDF's remaining components call it, on `lib/heap`; goes with the last of them |
| `platform/esp_idf/heap/heap_start.c` | api, cfg, inc, isa | none | keep | the reservations of the linker script and of the ROM, handed with the chip's table to `lib/heap`; a chip is one more branch |
| `platform/esp_idf/esp_libc/CMakeLists.txt` | cfg | none | keep | the component that takes the place of ESP-IDF's `esp_libc`: our hooks under our PicoLibc (ADR 063); reads ESP-IDF's `platform_include` headers |
| `platform/esp_idf/esp_libc/Kconfig` | cfg | none | keep | ESP-IDF's options under their names, because its other components read them |
| `platform/esp_idf/esp_libc/abort.c` | api, inc, isa | none | keep | `abort` and `__assert_func`, ending in `esp_system_abort`; the ISA only for the length of a call |
| `platform/esp_idf/esp_libc/atomic.c` | cfg, inc | OSAL | keep | the atomics the processor lacks, or must not do on PSRAM |
| `platform/esp_idf/esp_libc/clock.c` | api, inc | none | keep | the date in two registers deep sleep keeps, through the ROM's names for them |
| `platform/esp_idf/esp_libc/esp_libc_start.h` | api | none | keep | the three start functions |
| `platform/esp_idf/esp_libc/project_include.cmake` | cfg | none | keep | builds PicoLibc with the image's flags and puts it first in the compiler's specs |
| `platform/esp_idf/esp_libc/system.c` | api, cfg, inc | none | keep | errno, allocator names, file calls, console streams, the ROM's table of system calls |
| `platform/esp_idf/efuse/CMakeLists.txt` | cfg, isa | none | keep | component `efuse`: ESP-IDF's headers and tables, `hal_efuse.c` |
| `platform/esp_idf/efuse/Kconfig` | cfg | none | keep | ESP-IDF's options of the component |
| `platform/esp_idf/mbedtls/CMakeLists.txt` | cfg | none | keep | component `mbedtls`: headers only |
| `platform/esp_idf/mbedtls/Kconfig` | cfg | none | keep | ESP-IDF's options of the component |
| `platform/esp_idf/sched/esp_timer/CMakeLists.txt` | cfg | none | keep | puts that esp_timer in the place of ESP-IDF's |
| `platform/esp_idf/sched/esp_timer/Kconfig` | cfg | none | keep | reads ESP-IDF's esp_timer options, which its headers need |
| `platform/esp_idf/sched/esp_timer/esp_timer_dsched.c` | api, inc | none | keep | ESP-IDF's esp_timer calls over the scheduler's timers, for the drivers that use them |
| `platform/esp_idf/sched/freertos/CMakeLists.txt` | cfg, isa | none | keep | the component that takes ESP-IDF's FreeRTOS's place on DuneOS's own scheduler; ESP32-S3 only; goes when `platform/esp_idf/sched/ledger.yaml` is empty |
| `platform/esp_idf/sched/freertos/Kconfig` | cfg | none | keep | reads ESP-IDF's FreeRTOS options, which its headers need |
| `platform/esp_idf/sched/freertos/boot_guard_s3.c` | api, inc | none | keep | failed starts counted in RTC memory, then the ROM's download mode; ESP32-S3 registers |
| `platform/esp_idf/sched/freertos/check.c` | api, cfg, inc, isa, rtos | none | keep | the conformance build only: counts the requests between the two cores |
| `platform/esp_idf/sched/freertos/chip_start_s3.c` | api, cfg, inc, isa | none | keep | the first C code of both cores, chosen by `DUNEOS_OWN_CHIP_START=1`, in the place of ESP-IDF's `cpu_start.c`; ESP32-S3 without external RAM |
| `platform/esp_idf/sched/freertos/chip_state.c` | inc | none | keep | a probe build only: the registers the first C code left, to compare two starts on a board |
| `platform/esp_idf/sched/freertos/fault_record.c` | api, inc, isa, rtos | none | keep | both cores at the moment of a panic or a watchdog, kept in RTC memory for the next start's log; ESP32-S3 only |
| `platform/esp_idf/sched/freertos/flash_stop.c` | api, inc, isa, rtos | none | keep | stops the other core around a flash write from the scheduler's directed interrupt; ESP32-S3 only; goes with ESP-IDF's flash driver |
| `platform/esp_idf/sched/freertos/include/duneos/rtos_local.h` | cfg | none | keep | what that image keeps with every task; ESP32-S3 only |
| `platform/esp_idf/sched/freertos/libc.c` | api, inc, rtos | none | keep | `usleep()` before the first task and where a task cannot wait; ESP32-S3 only |
| `platform/esp_idf/sched/freertos/rtos_internal.h` | api, cfg, inc, rtos | none | keep | ESP32-S3 only; goes when `platform/esp_idf/sched/ledger.yaml` is empty |
| `platform/esp_idf/sched/freertos/rtos_port.c` | api, cfg, inc, isa, rtos | none | keep | start, critical sections, interrupt lines and idle of that scheduler under ESP-IDF; ESP32-S3 only; goes when `platform/esp_idf/sched/ledger.yaml` is empty |
| `platform/esp_idf/sched/freertos/rtos_queue.c` | api, cfg, inc, rtos | none | keep | ESP32-S3 only; goes when `platform/esp_idf/sched/ledger.yaml` is empty |
| `platform/esp_idf/sched/freertos/rtos_task.c` | cfg, rtos | none | keep | ESP32-S3 only; goes when `platform/esp_idf/sched/ledger.yaml` is empty |
| `platform/esp_idf/sched/freertos/start.c` | api, cfg, inc, rtos | none | keep | the start of that image on both cores, by name, after ESP-IDF's `cpu_start.c`; ESP32-S3 only |
| `platform/esp_idf/sched/freertos/system.c` | api, cfg, inc, isa, rtos | none | keep | the hooks, the task watchdog and the restart of that image; ESP32-S3 only |
| `platform/esp_idf/sched/pthread/CMakeLists.txt` | cfg | none | keep | puts `kernel/duneos_posix`'s threads in the place of ESP-IDF's component |
| `platform/esp_idf/sched/pthread/Kconfig` | cfg | none | keep | reads ESP-IDF's pthread options, which its headers need |
| `platform/esp_idf/setup.cmake` | cfg, isa, tool | none | keep | `SDKCONFIG_DEFAULTS`, `IDF_TARGET` from the board, `project.cmake`; the P4 only changes `idf_target.txt` |
| `platform/esp_idf/wpa_supplicant/CMakeLists.txt` | cfg, isa | none | keep | component `wpa_supplicant`: hostap from ESP-IDF, DuneOS's cryptography and event loop |
| `platform/esp_idf/wpa_supplicant/absent.c` | inc | none | keep | what Espressif's glue asks of WPS |
| `platform/esp_idf/wpa_supplicant/crypto_md5_rom.c` | api, inc | none | keep | MD5 of the chip's ROM |
| `platform/esp_idf/wpa_supplicant/eloop.c` | api, inc | OSAL | keep | hostap's timeouts; the handlers run in the radio library's task |
| `platform/pico_sdk/bare_console.c` | inc | none | keep | the RP2350 bare image's console includes TinyUSB's `tusb.h`; not an ESP-IDF include, listed because the scan names vendor headers |
| `platform/pico_sdk/bare_usb.c` | inc | none | keep | the RP2350 bare image's USB descriptors, against TinyUSB's `tusb.h`; not ESP-IDF |
| `platform/pico_sdk/kernel/usb_cdc.c` | inc | none | keep | the RP2350 kernel's `/dev/ttyGS0`, against TinyUSB's `tusb.h`; not ESP-IDF |

## dbt and bspgen

| File | Kinds | Interface | Phase 28 action | Note |
| --- | --- | --- | --- | --- |
| `tools/dbt/applibc.py` | isa, tool | none | retarget | builds the pinned PicoLibc per toolchain and machine flags; the CMake processor is `xtensa` or `riscv` by compiler prefix, Cortex-M and x86_64 need a branch and a toolchain file |
| `tools/dbt/board_facts.py` | tool, cfg, isa | none | keep | the RTC GPIO table of `power.wake_pin` names the chips |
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
| `tools/dbt/ctorcheck.py` | tool | none | keep | reads the linked kernel of any chip: its constructors are in the array and are run |
| `tools/dbt/isacheck.py` | isa, tool | none | keep | refuses a kernel whose C library was compiled for another core: SALT and SALTU on an Xtensa core older than the LX7, another architecture tag or an `esp.*` instruction on RISC-V; the rules are per architecture |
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
target with no SDK lwIP needs it. lwIP's operating system layer is `drivers/net/lwip_sys_arch.c`, on
`osal.h` alone: it serves every target and every scheduler. The
include list is enforced by `tools/dbt/tests/test_lwip_confinement.py`; the open question for the P4 is
whether its WiFi backend exposes the raw-frame hooks `hal_wifi.c` needs (ADR 013 addendum).

Nothing of `esp_vfs` is left (ADR 062, last addendum): the console files are
`platform/esp_idf/duneos_entry/console_dev.c`, a backend like any other, and another SDK gives its
own through `duneos_platform_console_backend()`.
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
- [ ] `arch/xtensa_esp32s3/hal/hal_cache.c`
- [ ] `arch/xtensa_esp32s3/hal/ll_pcnt_enc.h`
- [ ] `arch/xtensa_esp32s3/hal/hal_encoder_idf.c`
- [ ] `arch/xtensa_esp32s3/hal/hal_encoder_probe.c`
- [ ] `arch/xtensa_esp32s3/hal/hal_flash.c`
- [ ] `arch/xtensa_esp32s3/hal/hal_gpio.c`
- [ ] `arch/xtensa_esp32s3/hal/hal_gpio_names.c`
- [ ] `arch/xtensa_esp32s3/hal/hal_gpio_idf.c`
- [ ] `arch/xtensa_esp32s3/hal/hal_gpio_probe.c`
- [ ] `arch/xtensa_esp32s3/hal/hal_heap.c`
- [ ] `arch/xtensa_esp32s3/hal/hal_heap_map.c`
- [ ] `arch/xtensa_esp32s3/hal/hal_i2c.c`
- [ ] `arch/xtensa_esp32s3/hal/hal_i2c_idf.c`
- [ ] `arch/xtensa_esp32s3/hal/hal_i2c_probe.c`
- [ ] `arch/xtensa_esp32s3/hal/ll_i2c_xfer.h`
- [ ] `arch/xtensa_esp32s3/hal/hal_crypto.c`
- [ ] `arch/xtensa_esp32s3/hal/hal_i2s.c`
- [ ] `arch/xtensa_esp32s3/hal/hal_i2s_idf.c`
- [ ] `arch/xtensa_esp32s3/hal/hal_i2s_probe.c`
- [ ] `arch/xtensa_esp32s3/hal/ll_intr.h`
- [ ] `arch/xtensa_esp32s3/hal/ll_intr.c`
- [ ] `arch/xtensa_esp32s3/hal/ll_chip_idf.c`
- [ ] `arch/xtensa_esp32s3/hal/hal_chip_probe.c`
- [ ] `arch/xtensa_esp32s3/hal/ll_gates.c`
- [ ] `arch/xtensa_esp32s3/hal/ll_gdma.h`
- [ ] `arch/xtensa_esp32s3/hal/ll_gdma.c`
- [ ] `arch/xtensa_esp32s3/hal/hal_ir.c`
- [ ] `arch/xtensa_esp32s3/hal/hal_ir_idf.c`
- [ ] `arch/xtensa_esp32s3/hal/ll_rmt.c`
- [ ] `arch/xtensa_esp32s3/hal/ll_rmt_xfer.h`
- [ ] `arch/xtensa_esp32s3/hal/hal_rmt_probe.c`
- [ ] `arch/xtensa_esp32s3/hal/hal_ledstrip_idf.c`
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
- [ ] `arch/riscv32/hal/hal_sdmmc.c`
- [ ] `arch/riscv32/hal/ll_sdmmc_xfer.h`
- [ ] `arch/riscv32/hal/sd_power_idf.c`
- [ ] `arch/xtensa_esp32s3/hal/hosted_sdio.c`
- [ ] `arch/xtensa_esp32s3/hal/lwip_start_idf.c`
- [ ] `arch/xtensa_esp32s3/hal/hal_lwip_dhcps.c`
- [ ] `arch/xtensa_esp32s3/hal/hal_flash_check.h`
- [ ] `arch/xtensa_esp32s3/hal/hal_flash_idf.c`
- [ ] `arch/xtensa_esp32s3/hal/hal_flash_start.c`
- [ ] `arch/xtensa_esp32s3/hal/ll_flash.h`
- [ ] `arch/xtensa_esp32s3/hal/ll_flash_s3.h`
- [ ] `arch/xtensa_esp32/hal/ll_flash_esp32.h`
- [ ] `arch/xtensa_esp32/hal/hal_eth.c`
- [ ] `arch/xtensa_esp32/hal/hal_exec_ram.c`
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

## Without ESP-IDF: what is left, and where it comes from

Measured on 2026-12-27 from the CardPuter's map (ESP-IDF 6.1.1, WiFi in). Kilobytes of 1000; RAM is static, RTC included. "In work" is a branch not merged yet. DuneOS's own part is 227 of 1112 KB of flash and 30 of 125 KB of RAM.

| ESP-IDF part | Flash / RAM | Called by | Licence | Replaced by |
| --- | --- | --- | --- | --- |
| WiFi and PHY: closed libraries, thin wrappers | 248 / 23 | `hal_wifi.c` | Apache-2.0 | stays; only the wrappers can go |
| WPA: `wpa_supplicant` | 79 / 2 | the WiFi library, `hal_wifi.c` | BSD-3 | stays, pinned with the WiFi library |
| TF-PSA-Crypto | 110 / 1 | the supplicant | Apache-2.0 | upstream (ADR 078); in work (`crypto-osal`) |
| lwIP | 74 / 2 | the kernel's network | BSD-3 | upstream (ADR 078); in work (`lwip-upstream`) |
| SPI, SD, I2S, RMT, ADC, DMA, USB-Serial/JTAG drivers | 91 / 2 | the kernel's HAL | Apache-2.0 | our own on the LL headers; in work, some merged |
| TinyUSB and its wrapper | 21 / 2 | `drv_usb*.c` | MIT, Apache-2.0 | upstream 0.20.0; in work |
| FreeRTOS, pthread, timers, heap | 36 / 12 | the OSAL and every driver above | MIT, Apache-2.0 | the heap is our own (`lib/heap`, ADR 008), 7 KB of flash for its 23; our scheduler (`s3-own-sched`), in work |
| NVS, partitions, C++ | 20 / 0 | WiFi set-up, PHY calibration | Apache-2.0 | nothing (WIFI-BLOB-01, approved) |
| FatFs | 16 / 0 | `vfs_fat.c` | its own, BSD-like | upstream FatFs; in work (`idf-console-out`) |
| C library, log, console files | 33 / 3 | everything | BSD-3, Apache-2.0 | log and console in work (`idf-console-out`); the C library, our PicoLibc as on the RP2350: next (`libc-own`) |
| Start-up, clocks, interrupts, sleep, eFuse | 44 / 26 | reset, then every driver | Apache-2.0, MIT | interrupts and clock gates in work (`intr-own`), eFuse too (`crypto-osal`); start-up, clocks and sleep: **nobody** |
| Flash, cache, memory mapping | 8 / 22 | `hal_flash.c`, the loader | Apache-2.0 | our own; in work (`flash-own`) |

The strings of the whole image are merged into one 105 KB block, which belongs to every row. The bootloader is a separate 20.7 KB image (Apache-2.0) and stays at first. Also needed from Espressif: 119 register and LL headers (2.2 MB) and the 12 ROM linker scripts. **What nobody works on yet: start-up, clocks and sleep, most of a row of 44 KB of flash and 26 KB of RAM.**

| Build tool | What we use of it | Without ESP-IDF |
| --- | --- | --- |
| CMake project, `idf.py`, `ldgen` | builds the kernel, places code in RAM | `_kernel_image.py`, which builds the RP2350 kernel; our own linker script |
| Kconfig | 1087 options set; our sources read about 60, plus our own | a header written by bspgen, as on the RP2350; the supplicant needs its options there too |
| `gen_esp32part.py` | turns bspgen's `partitions.csv` into its binary | a small function in `dbt` |
| esptool | makes the image, flashes, resets | stays; `dbt` already installs it alone (5.2.0; ESP-IDF's is 5.7.0) |
| Component manager | TinyUSB | nothing on the CardPuter |
| Monitor, QEMU for Xtensa | `dbt monitor`, `dbt qemu` | both exist alone |
| `gdbinit`, ULP tools, OpenOCD, clang | nothing | gone |

| What stays | Pinned revision | Licence | Fetched alone |
| --- | --- | --- | --- |
| Headers, ROM scripts, start-up, bootloader, supplicant | `esp-idf` 051e4c4e (v6.1.1) | Apache-2.0, MIT, BSD-3 | 11 MB, 57 MB on disk |
| WiFi, S3 only | `esp32-wifi-lib` ec08f0ce | Apache-2.0 | 1.2 MB, 3.5 MB on disk |
| PHY and coexistence, S3 only | `esp-phy-lib` 20f1db05, `esp-coex-lib` c758e7b5 | Apache-2.0 | 0.5 MB, 0.9 MB on disk |
| Xtensa compiler | `esp-15.2.0_20251204` | GPL-3.0 with GCC exception | 181 MB, 1.1 GB on disk |
| esptool | 5.2.0 on PyPI | GPL-2.0-or-later, run as a program | under 1 MB, plus its Python packages |

The first three rows were fetched for this table: 11 s, by commit, without the history. A full ESP-IDF install takes 5.8 GB on this PC.

**One point differs from the direction agreed on 2026-12-25.** It named `esp-hal-3rdparty` for the headers. Its newest release branch (cf95a27f, the one NuttX pins) says 6.1.0: of the 119 headers we read, 67 are identical to 6.1.1, 48 differ and 4 are missing, and it pins another WiFi library. ESP-IDF's own repository, fetched in part, gives the exact files our boards run today.

**The form of the install, for the owner to choose:**
1. **`dbt` fetches the parts from Espressif's repositories**, by commit, as `pins.yaml` does for the RP2350's tools. Small and exact, nothing to publish; depends on those repositories staying up.
2. **One DuneOS archive per chip**, published by us with a checksum, about 9 MB before trimming. Does not depend on upstream; we rebuild it at each change and carry the licences.
3. **Copies or submodules in our repository.** Works offline, but RP2350 users would download Espressif's files too, which the agreed direction rules out.

Recommended: form 1, with ESP-IDF's repository as the source. Form 2 can come later as a mirror. The install can wait for start-up, clocks and sleep: until they are ours, a kernel still needs ESP-IDF's own code.
