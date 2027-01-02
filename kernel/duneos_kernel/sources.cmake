# The SDK-neutral source list of the kernel (ADR 065): what is compiled, and when.
# Included by the component file of each SDK (kernel/duneos_kernel/CMakeLists.txt for
# ESP-IDF), which registers it. Nothing here names an SDK component or a build command.
#
# The includer provides, before including this file:
#   DUNEOS_ROOT              the repository root
#   DUNEOS_KERNEL_REQUIRES   the SDK component list the arch modules append to
# and gets back DUNEOS_KERNEL_SRCS. Paths are relative to this directory or built from
# CMAKE_CURRENT_LIST_DIR: CMAKE_SOURCE_DIR is unreliable in ESP-IDF's requirements
# phase, where this file also runs and CONFIG_* is empty.

# --- Core sources (always compiled) ----------------------------------------
set(DUNEOS_KERNEL_SRCS
    "src/klog.c"
    "src/klog_ring.c"
    "src/task.c"
    "src/vfs.c"
    "src/board_info.c"
    "src/vfs_tmp.c"
    "src/vfs_dev.c"
    "src/vfs_poll.c"
    "src/vfs/vfs_mount.c"
    "src/vfs/vfs_fdtable.c"
    "src/vfs/vfs_wait.c"
    "src/vfs/vfs_dispatch.c"
    "src/vfs/vfs_posix.c"
    "src/vfs/vfs_console.c"
    "src/vfs/vfs_lfs.c"
    "src/vfs/vfs_fat.c"
    "src/vfs/vfs_fat_map.c"
    "src/vfs/fat/fat_port.c"
    "${CMAKE_CURRENT_LIST_DIR}/../../third_party/fatfs/ff.c"
    "${CMAKE_CURRENT_LIST_DIR}/../../third_party/fatfs/ffunicode.c"
    "src/vfs/vfs_abi_freeze.c"
    "src/vfs/vfs_attrfs.c"
    "src/vfs/vfs_sysfs.c"
    "src/vfs/vfs_procfmt.c"
    "src/vfs/vfs_procfs.c"
    "src/vfs/vfs_pseudo.c"
    "src/vfs/lfs_stat_attr.c"
    "${CMAKE_CURRENT_LIST_DIR}/../../third_party/littlefs/lfs_util.c"
    "src/symbols.c"
    "src/supervisor.c"
    "src/supervisor_policy.c"
    "src/slot_life.c"
    "src/recv_wait.c"
    "src/abort_report.c"
    "src/init.c"
    "src/api.c"
    "src/osal_freertos.c"
    "src/osal_freertos_esp.c"
    "src/fs_perm.c"
    "src/entropy.c"
    "src/settime.c"
    "src/sd_admin.c"
    "src/sd_wake.c"
    "src/drivers/storage/sd_card.c"
    "src/drivers/storage/sd_spi.c"
    "src/drivers/storage/sd_slot_spi.c"    # these two: one is empty, by the board's DUNEOS_SD_SDMMC
    "src/drivers/storage/sd_slot_sdmmc.c"
    "src/drivers/storage/drv_sdctl.c"
    "src/drivers/display/drv_shot.c"
    "src/captured_state.c"
    "src/app_heap.c"
    "src/app_arena.c"
    "src/captured_pool.c"
    "src/child_table.c"
    "src/tty/n_tty.c"
    "src/tty/tty_session.c"
    "src/tty/tty_stdin.c"
    "src/tty/tty_jtag.c"
    "src/posix_time.c"
    "src/posix_env.c"
    "src/posix_signal.c"
    "src/spawn_core.c"
    "src/stdout_relay.c"
    "src/stack_stash.c"
    "src/thread_reg.c"
    "src/thread_place.c"
    "src/lazy_sync.c"
    "src/idle_guard.c"
    "src/idle_guard_point.c"
    "src/liveness.c"
    "src/liveness_guard.c"
    "src/twdt_report.c"
    "src/drivers/usb/msc_guard.c"
    "src/drivers/drv_null.c"
    "src/drivers/pinmux.c"
    "src/drivers/drv_uart.c"
    "src/drivers/termios_dev.c"
    "src/drivers/drv_klog.c"
    "src/drivers/drv_shellpipe.c"
    "src/drivers/power/drv_power.c"
    "src/power/pm_lock.c"
    "src/power/pm_suspend.c"
    "src/power/pm.c"
)

# ESP-IDF's requirements phase re-runs this file through `cmake -P`, where
# CONFIGURE_DEPENDS is a hard error ("invalid for script and find package
# modes") — and where there is no build system to re-generate, so it would buy
# nothing. Carry it on the real configure pass only.
if(CMAKE_SCRIPT_MODE_FILE)
    set(_DUNEOS_GLOB_DEPENDS "")
else()
    set(_DUNEOS_GLOB_DEPENDS CONFIGURE_DEPENDS)
endif()

# --- SDMMC controller --------------------------------------------------------
# Of the memory card's slot and the WiFi companion's, on a chip that has one. DuneOS's own driver is chosen in the
# environment of the configure until it has run on the board, and is then the only one:
# DUNEOS_HAL_SDMMC_BACKEND=ll for both slots, =ll-companion for the companion's alone, the card's left untouched.
# DUNEOS_HAL_SDMMC_PROBE=1 logs its waits and transfers. DUNEOS_SD_READ_ONLY=1 holds for it too.
if("$ENV{DUNEOS_HAL_SDMMC_BACKEND}" STREQUAL "")
    set(DUNEOS_SDMMC_DRIVER "idf")
elseif("$ENV{DUNEOS_HAL_SDMMC_BACKEND}" MATCHES "^(idf|ll|ll-companion)$")
    set(DUNEOS_SDMMC_DRIVER "$ENV{DUNEOS_HAL_SDMMC_BACKEND}")
else()
    message(FATAL_ERROR "DUNEOS_HAL_SDMMC_BACKEND is '$ENV{DUNEOS_HAL_SDMMC_BACKEND}': idf, ll or ll-companion")
endif()
if(NOT "${DUNEOS_SDMMC_DRIVER}" STREQUAL "${DUNEOS_HAL_SDMMC_BUILT}")
    message(STATUS "DUNEOS_HAL_SDMMC: ${DUNEOS_HAL_SDMMC_BUILT} -> ${DUNEOS_SDMMC_DRIVER}")
endif()
set(DUNEOS_HAL_SDMMC_BUILT "${DUNEOS_SDMMC_DRIVER}" CACHE INTERNAL "SDMMC driver of the last configure")
if(NOT DUNEOS_SDMMC_DRIVER STREQUAL "idf")
    message(WARNING "DUNEOS_HAL_SDMMC: ${DUNEOS_SDMMC_DRIVER}, this is a comparison build, not a shipped image")
    list(APPEND DUNEOS_KERNEL_SRCS "src/drivers/storage/sd_slot_native.c")
    if(DUNEOS_SDMMC_DRIVER STREQUAL "ll")
        list(APPEND DUNEOS_KERNEL_SRCS "src/drivers/storage/sd_native.c")
    endif()
    if(CONFIG_DUNEOS_WIFI_TRANSPORT_ESP_HOSTED_SDIO)
        list(APPEND DUNEOS_KERNEL_SRCS "src/drivers/net/hosted_sdmmc.c" "src/drivers/sdio_card.c")
    endif()
endif()

# --- Arch discovery ----------------------------------------------------------
# Each arch/*/arch.cmake self-selects via CONFIG_IDF_TARGET_ARCH_* and appends
# its HAL sources + ESP-IDF component deps to DUNEOS_KERNEL_SRCS/REQUIRES.
# Adding a new architecture = creating arch/<new_arch>/arch.cmake only.
# Zero changes to this file.
file(GLOB _DUNEOS_ARCH_MAKEFILES ${_DUNEOS_GLOB_DEPENDS} "${DUNEOS_ROOT}/arch/*/arch.cmake")
foreach(_ARCH_CMAKE ${_DUNEOS_ARCH_MAKEFILES})
    include("${_ARCH_CMAKE}")
endforeach()
unset(_DUNEOS_ARCH_MAKEFILES)
unset(_ARCH_CMAKE)

# The partition table of the flash driver of our own (sources.cmake is read after arch.cmake, which leaves
# _hal_flash_idf unset on the chips that keep ESP-IDF's).
if(DEFINED _hal_flash_idf AND NOT _hal_flash_idf)
    list(APPEND DUNEOS_KERNEL_SRCS "${DUNEOS_ROOT}/lib/norflash/nor_table.c")
endif()

# --- Conditional driver sources --------------------------------------------
# Each driver compiled only when CONFIG_DUNEOS_DRV_*=y is set in the board's
# sdkconfig.defaults (generated by duneos-bspgen or edited manually).

if(CONFIG_DUNEOS_DRV_GPIO OR CONFIG_DUNEOS_DRV_GPIOCHIP_SX1509 OR
   CONFIG_DUNEOS_DRV_GPIOCHIP_PCF8574)
    list(APPEND DUNEOS_KERNEL_SRCS "src/drivers/gpio/gpio_v2.c")
endif()

if(CONFIG_DUNEOS_DRV_GPIO)
    list(APPEND DUNEOS_KERNEL_SRCS "src/drivers/gpio/drv_gpio.c")
endif()

if(CONFIG_DUNEOS_DRV_GPIOCHIP_SX1509)
    list(APPEND DUNEOS_KERNEL_SRCS "src/drivers/gpio/drv_gpiochip_sx1509.c")
endif()

if(CONFIG_DUNEOS_DRV_GPIOCHIP_PCF8574)
    list(APPEND DUNEOS_KERNEL_SRCS "src/drivers/gpio/drv_gpiochip_pcf8574.c")
endif()

if(CONFIG_DUNEOS_DRV_GPIOCHIP_MCP23017)
    list(APPEND DUNEOS_KERNEL_SRCS "src/drivers/gpio/drv_gpiochip_mcp23017.c")
endif()

if(CONFIG_DUNEOS_DRV_LOGIC)
    list(APPEND DUNEOS_KERNEL_SRCS "src/drivers/logic/drv_logic.c")
endif()

if(CONFIG_DUNEOS_DRV_IR)
    list(APPEND DUNEOS_KERNEL_SRCS "src/drivers/ir/drv_ir.c"
                                   "src/drivers/ir/rf_tx_pack.c")
endif()

if(CONFIG_DUNEOS_DRV_SUBGHZ_RX)
    list(APPEND DUNEOS_KERNEL_SRCS "src/drivers/ir/drv_subghz_rx.c")
    if(NOT CONFIG_DUNEOS_DRV_IR)
        list(APPEND DUNEOS_KERNEL_SRCS "src/drivers/ir/rf_tx_pack.c")
    endif()
endif()

if(CONFIG_DUNEOS_DRV_IR_RX OR CONFIG_DUNEOS_DRV_SUBGHZ_RX)
    list(APPEND DUNEOS_KERNEL_SRCS "src/drivers/ir/ir_mode2.c")
endif()

if(CONFIG_DUNEOS_DRV_I2C)
    list(APPEND DUNEOS_KERNEL_SRCS "src/drivers/i2c_bus.c")
    list(APPEND DUNEOS_KERNEL_SRCS "src/drivers/drv_i2c.c")
endif()

if(CONFIG_DUNEOS_DRV_I2S)
    list(APPEND DUNEOS_KERNEL_SRCS "src/drivers/audio/drv_i2s.c")
    # OSS parameter negotiation, host-tested by tests/host/test_pcm_params.
    list(APPEND DUNEOS_KERNEL_SRCS "src/drivers/audio/pcm_params.c")
endif()

# An ES8311 behind /dev/dsp (ADR 049 addendum): the register sequences are a pure unit shared
# with the host test, the codec file speaks them over the kernel I2C bus.
if(CONFIG_DUNEOS_DRV_I2S AND CONFIG_DUNEOS_DRV_I2S_CODEC)
    list(APPEND DUNEOS_KERNEL_SRCS "src/drivers/audio/codec_es8311.c"
                                   "src/drivers/audio/pcm_codec.c"
                                   "${DUNEOS_ROOT}/lib/es8311/es8311_seq.c")
    list(APPEND DUNEOS_ARCH_PRIV_INCLUDE_DIRS "${DUNEOS_ROOT}/lib/es8311/include")
endif()

if(CONFIG_DUNEOS_DRV_BATTERY_ADC_SIMPLE)
    list(APPEND DUNEOS_KERNEL_SRCS "src/drivers/battery/drv_battery_adc_simple.c"
                                   "src/drivers/battery/battery_math.c")
endif()

if(CONFIG_DUNEOS_DRV_IIO_ADC)
    list(APPEND DUNEOS_KERNEL_SRCS "src/drivers/adc/drv_iio_adc.c")
endif()

if(CONFIG_DUNEOS_DRV_SPI)
    list(APPEND DUNEOS_KERNEL_SRCS "src/drivers/drv_spi.c" "src/drivers/spidev_msg.c")
endif()

# Strip arithmetic shared with sdk/led's power estimate (ADR 043).
if(CONFIG_DUNEOS_DRV_LEDSTRIP)
    list(APPEND DUNEOS_KERNEL_SRCS "src/drivers/led/drv_ledstrip.c"
                                   "${DUNEOS_ROOT}/lib/ledstrip/ledstrip_core.c")
    list(APPEND DUNEOS_ARCH_PRIV_INCLUDE_DIRS "${DUNEOS_ROOT}/lib/ledstrip/include")
    if(CONFIG_DUNEOS_LEDTRIG_INPUT)
        list(APPEND DUNEOS_KERNEL_SRCS "src/drivers/led/ledtrig_input.c"
                                       "${DUNEOS_ROOT}/lib/ledstrip/ledring.c"
                                       "${DUNEOS_ROOT}/lib/ledfx/led_blend.c"
                                       "${DUNEOS_ROOT}/lib/ledfx/led_color.c"
                                       "${DUNEOS_ROOT}/lib/ledfx/led_fx.c"
                                       "${DUNEOS_ROOT}/lib/ledfx/led_gradient.c"
                                       "${DUNEOS_ROOT}/lib/ledfx/led_math.c"
                                       "${DUNEOS_ROOT}/lib/ledfx/led_noise.c"
                                       "${DUNEOS_ROOT}/lib/ledfx/led_tables.c")
        list(APPEND DUNEOS_ARCH_PRIV_INCLUDE_DIRS "${DUNEOS_ROOT}/sdk/led/include")
    endif()
endif()

if(CONFIG_DUNEOS_DRV_INPUT)
    list(APPEND DUNEOS_KERNEL_SRCS "src/drivers/input/drv_input.c")
    # Event-driven sources and their sleep-ready state (INPUT-ISR-01): GPIO buttons on
    # interrupts, the debounce and the sleep decision they share (both pure).
    list(APPEND DUNEOS_KERNEL_SRCS "src/drivers/input/btn_irq.c"
                                   "src/drivers/input/btn_debounce.c"
                                   "src/drivers/input/input_sources.c"
                                   "src/drivers/input/input_sleep.c")
    # Screen inactivity policy (PWR-01): pure state machine + kernel glue.
    list(APPEND DUNEOS_KERNEL_SRCS "src/power/screen_idle.c")
    list(APPEND DUNEOS_KERNEL_SRCS "src/power/screen_power.c")
endif()

if(CONFIG_DUNEOS_DRV_INPUT_BOOT_KEY)
    list(APPEND DUNEOS_KERNEL_SRCS "src/drivers/input/btn_boot.c" "src/drivers/input/btn_click.c")
endif()

# Input chips that need a bus transfer after their interrupt share one task.
if(CONFIG_DUNEOS_DRV_AXP202 OR CONFIG_DUNEOS_DRV_TOUCH)
    list(APPEND DUNEOS_KERNEL_SRCS "src/drivers/input/input_work.c")
endif()

if(CONFIG_DUNEOS_DRV_TOUCH)
    list(APPEND DUNEOS_KERNEL_SRCS "src/drivers/input/touch_point.c" "src/drivers/input/touch_bus.c")
endif()
if(CONFIG_DUNEOS_DRV_TOUCH_FT6236)
    list(APPEND DUNEOS_KERNEL_SRCS "src/drivers/input/touch_ft6236.c")
endif()
if(CONFIG_DUNEOS_DRV_TOUCH_CST3530)
    list(APPEND DUNEOS_KERNEL_SRCS "src/drivers/input/touch_cst3530.c")
endif()

if(CONFIG_DUNEOS_DRV_AXP202)
    list(APPEND DUNEOS_KERNEL_SRCS "src/drivers/power/drv_axp202.c"
                                   "src/drivers/power/axp202_regs.c")
endif()

if(CONFIG_DUNEOS_DRV_INPUT_ENCODER)
    list(APPEND DUNEOS_KERNEL_SRCS "src/drivers/input/enc_quadrature.c")
    # Count -> detent decode shared by the PCNT backend and the fallback (ENC-01).
    list(APPEND DUNEOS_KERNEL_SRCS "src/drivers/input/enc_decode.c")
    # Re-seating the decoder after the counter was parked (INPUT-ISR-01).
    list(APPEND DUNEOS_KERNEL_SRCS "src/drivers/input/enc_reconcile.c")
    # GPIO polling fallback (weak symbols); overridden by arch hal_encoder.c when available.
    list(APPEND DUNEOS_KERNEL_SRCS "src/drivers/input/hal_encoder_fallback.c")
endif()

# st7789_hw.c is the shared low-level ST7789 hardware module. Kept only
# for drv_fb_st7789.c (PSRAM back-buffer / /dev/fb0). Non-PSRAM boards
# drive the display from userspace libst7789 via /dev/spidev<B>.<C> — no kernel
# driver involved.
if(CONFIG_DUNEOS_DRV_FB AND NOT CONFIG_DUNEOS_DRV_FB_DSI)
    list(APPEND DUNEOS_KERNEL_SRCS "src/drivers/display/st7789_hw.c")
    # ADR 043: the command layer shared with sdk/display/libst7789.c.
    list(APPEND DUNEOS_KERNEL_SRCS "${DUNEOS_ROOT}/lib/st7789/st7789_seq.c")
    list(APPEND DUNEOS_KERNEL_SRCS "src/drivers/display/drv_fb_st7789.c")
endif()

# A MIPI-DSI panel behind /dev/fb0 (ESP32-P4): the rotation arithmetic and the ST7701S
# command table are pure units shared with the host tests; the ESP-IDF side is the arch HAL.
if(CONFIG_DUNEOS_DRV_FB AND CONFIG_DUNEOS_DRV_FB_DSI)
    list(APPEND DUNEOS_KERNEL_SRCS "src/drivers/display/drv_fb_dsi.c"
                                   "${DUNEOS_ROOT}/lib/fb_xform/fb_xform.c"
                                   "${DUNEOS_ROOT}/lib/st7701/st7701_init.c")
endif()

# SETTINGS-04 (ADR 056): /sys/class/backlight/backlight0, the single owner of the display's BL
# line. backlight_level.c is the pure percent -> hardware mapping, host-tested.
if(CONFIG_DUNEOS_DRV_BACKLIGHT)
    list(APPEND DUNEOS_KERNEL_SRCS "src/drivers/backlight/drv_backlight.c"
                                   "src/drivers/backlight/backlight_level.c")
endif()

if(CONFIG_DUNEOS_DRV_ETH)
    list(APPEND DUNEOS_KERNEL_SRCS "src/drivers/net/drv_eth.c"
                                   "src/drivers/net/eth_netif.c"
                                   "src/drivers/net/eth_phy.c"
                                   "src/drivers/net/eth_phy_lan8720.c")
endif()

if(CONFIG_DUNEOS_DRV_WIFI)
    list(APPEND DUNEOS_KERNEL_SRCS "src/drivers/net/drv_wifi.c"
                                   "src/drivers/net/wifi_netif.c"
                                   "src/drivers/net/wifi_ap_netif.c"
                                   "src/drivers/net/wifi_ap_auth.c")
endif()

# The radio is a companion chip; its transport is the arch's (hosted_sdio.c).
if(CONFIG_DUNEOS_WIFI_TRANSPORT_ESP_HOSTED_SDIO)
    list(APPEND DUNEOS_KERNEL_SRCS "src/drivers/net/hosted/pb.c"
                                   "src/drivers/net/hosted/hosted_frame.c"
                                   "src/drivers/net/hosted/hosted_rpc.c"
                                   "src/drivers/net/hosted/hosted_link.c"
                                   "src/drivers/net/hosted/hosted.c"
                                   "src/drivers/net/hosted/hal_wifi_hosted.c"
                                   "src/drivers/net/hosted/hal_companion_hosted.c")
endif()

# NET-CORE-02a: the network layer follows "a link is built" (WiFi or Ethernet), not WiFi.
if(CONFIG_DUNEOS_NET)
    list(APPEND DUNEOS_KERNEL_SRCS "src/drivers/net/netdev.c"
                                   "src/drivers/net/netdev_ioctl.c"
                                   "src/drivers/net/netdev_perm.c"
                                   "src/drivers/net/netmem.c")
    # VFS-NATIVE-01 S3: sockets as native fds (the only socket code that calls lwip_*),
    # and the compile-time freeze of duneos/socket.h against the lwIP linked (NET-LWIP-01 P4).
    list(APPEND DUNEOS_KERNEL_SRCS "src/drivers/net/lwip_sys_arch.c"
                                   "src/drivers/net/lwip_window.c"
                                   "src/vfs/vfs_socket.c"
                                   "src/drivers/net/socket_abi_freeze.c")
else()
    list(APPEND DUNEOS_KERNEL_SRCS "src/drivers/net/netdev_nosocket.c")
endif()

# NET-RAM-03: one klog line per heap region, calibration build only (the caller is
# kernel/duneos_boot, guarded by CONFIG_DUNEOS_HEAP_REGION_DUMP, which the same probe overlay sets).
if(NOT "$ENV{DUNEOS_NET_RAM_PROBE}" STREQUAL "" AND NOT "$ENV{DUNEOS_NET_RAM_PROBE}" STREQUAL "0")
    list(APPEND DUNEOS_KERNEL_SRCS "src/heap_regions_fmt.c" "src/heap_regions.c")
endif()

# NET-RAM-02: the network counters as a file, calibration build only.
if(CONFIG_DUNEOS_DRV_WIFI AND NOT "$ENV{DUNEOS_NET_RAM_PROBE}" STREQUAL "" AND NOT "$ENV{DUNEOS_NET_RAM_PROBE}" STREQUAL "0")
    list(APPEND DUNEOS_KERNEL_SRCS "src/drivers/net/lwipstats.c")
    set(DUNEOS_NET_COUNTERS ON)
    set(DUNEOS_NET_BRINGUP_PROBE ON)
endif()

# PORT-P4-10 (ADR 076): /dev/companion<N>, the firmware facts and update transport of the
# chips beside the main one. companion_core.c is the protocol, host-tested.
if(CONFIG_DUNEOS_DRV_COMPANION)
    list(APPEND DUNEOS_KERNEL_SRCS "src/drivers/companion/drv_companion.c"
                                   "src/drivers/companion/companion_core.c")
endif()

if(CONFIG_DUNEOS_DRV_RAW80211)
    list(APPEND DUNEOS_KERNEL_SRCS "src/drivers/net/drv_raw80211.c")
endif()

# drv_usb.c is always compiled when any USB class is enabled: it starts the device.
if(CONFIG_DUNEOS_DRV_USB_MSC OR CONFIG_DUNEOS_DRV_USB_MTP OR CONFIG_DUNEOS_DRV_USB_CDC)
    list(APPEND DUNEOS_KERNEL_SRCS "src/drivers/usb/drv_usb.c" "src/drivers/usb/usb_desc.c")
endif()

if(CONFIG_DUNEOS_DRV_USB_MTP)
    # SD-BUSY-01: the MTP responder (pure, host-tested) and its TinyUSB transport.
    list(APPEND DUNEOS_KERNEL_SRCS "src/drivers/usb/mtp.c"
                                   "src/drivers/usb/mtp_index.c"
                                   "src/drivers/usb/drv_usb_mtp.c")
endif()

if(CONFIG_DUNEOS_DRV_USB_MSC)
    # USB-04: the SCSI side of the card.
    list(APPEND DUNEOS_KERNEL_SRCS "src/drivers/usb/drv_usb_msc_io.c")
endif()

if(CONFIG_DUNEOS_DRV_USB_CDC)
    list(APPEND DUNEOS_KERNEL_SRCS "src/drivers/usb/drv_usb_cdc.c" "src/drivers/usb/drv_usb_cdc_sync.c")
    # SPEC-usb-01: pure download-bit / USB-mode-flag logic (host-testable).
    list(APPEND DUNEOS_KERNEL_SRCS "src/drivers/usb/usb_boot_mode.c")
    # RESET-01: pure 1200/2400-baud touch trigger (host-testable).
    list(APPEND DUNEOS_KERNEL_SRCS "src/drivers/usb/usb_touch.c")
endif()

# The OSAL conformance suite on the target (kconfig/sdkconfig.osal-conformance): the suite and its runner
# are the host's files, compiled in place.
if(CONFIG_DUNEOS_DIAG_OSAL_CONFORMANCE)
    list(APPEND DUNEOS_KERNEL_SRCS "src/diag/osal_conformance_target.c" "src/diag/osal_timing.c" "src/diag/osal_wake.c"
                                   "${DUNEOS_ROOT}/tests/host/osal_conformance_suite.c"
                                   "${DUNEOS_ROOT}/tests/host/osal_conformance_runner.c")
    list(APPEND DUNEOS_ARCH_PRIV_INCLUDE_DIRS "${DUNEOS_ROOT}/tests/host")
    if(CONFIG_DUNEOS_TARGET_QEMU)
        # Unquoted: test_board_macros counts the quoted sources, and this one is already in the list above.
        set_source_files_properties(${DUNEOS_ROOT}/tests/host/osal_conformance_suite.c
                                    PROPERTIES COMPILE_DEFINITIONS OSAL_CONF_EMULATOR)
    endif()
endif()

# MEASURE-01: the measurement build (kconfig/sdkconfig.measure). The sampler's handler is Xtensa assembly.
if(CONFIG_DUNEOS_DIAG_MEASURE)
    list(APPEND DUNEOS_KERNEL_SRCS "src/diag/measure.c"
                                   "src/diag/measure_hist.c"
                                   "src/diag/measure_irq.c"
                                   "src/diag/measure_sched.c"
                                   "src/diag/measure_fmt.c")
    if(CONFIG_IDF_TARGET_ARCH_XTENSA)
        list(APPEND DUNEOS_KERNEL_SRCS "src/diag/measure_hi5.S")
    endif()
endif()

# MEASURE-01: the dynamic-frequency half of the 240 MHz trial (kconfig/sdkconfig.cpu240-dfs).
if(CONFIG_DUNEOS_DIAG_CPU_DFS)
    list(APPEND DUNEOS_KERNEL_SRCS "src/diag/cpu_trial.c")
endif()
