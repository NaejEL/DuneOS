# arch/riscv32/arch.cmake
#
# Self-selecting arch module for the Espressif RISC-V chips under ESP-IDF (C3, C6, H2, P4).
# Included automatically by kernel/duneos_kernel/sources.cmake via file(GLOB).
# Returns immediately when building for a different architecture.
#
# Guard uses three independent variables to survive both ESP-IDF build phases
# (see arch/xtensa_esp32s3/arch.cmake): CONFIG_* is empty in the requirements phase,
# IDF_TARGET_ARCH is the only signal there, DUNEOS_ARCH is set by non-IDF plugins.
if(NOT CONFIG_IDF_TARGET_ARCH_RISCV
   AND NOT IDF_TARGET_ARCH STREQUAL "riscv"
   AND NOT DUNEOS_ARCH STREQUAL "riscv32")
    return()
endif()

# ADR 072: the ESP-IDF peripheral APIs the HAL files call (driver/uart, i2c_master, esp_partition,
# esp_timer, ...) are the same on every Espressif chip, so the RISC-V build compiles the HAL files
# of arch/xtensa_esp32s3/hal/ that use only those portable APIs instead of copying them. The
# directory name is a misnomer a later rename fixes. Only a file that needs a RISC-V register map
# or ISA instruction would live under arch/riscv32/hal/.
set(_DUNEOS_PORTABLE_HAL "${CMAKE_CURRENT_LIST_DIR}/../xtensa_esp32s3/hal")

list(APPEND DUNEOS_KERNEL_SRCS
    "${_DUNEOS_PORTABLE_HAL}/hal_heap_map.c"  # empty off the ESP32-S3
    "${_DUNEOS_PORTABLE_HAL}/hal_time.c"
    "${CMAKE_CURRENT_LIST_DIR}/hal/panic_keep.c"  # the lines of a panic into the dmesg ring
    "${CMAKE_CURRENT_LIST_DIR}/hal/hal_sleep.c"  # deep sleep refused: no RISC-V board has a proven wake source (ADR 067)
    "${_DUNEOS_PORTABLE_HAL}/hal_random.c"
    "${_DUNEOS_PORTABLE_HAL}/hal_flash_idf.c"
    "${_DUNEOS_PORTABLE_HAL}/hal_usj.c"  # the USB Serial/JTAG port
)

# The RISC-V relocation arithmetic the loader calls (host-tested by tests/host/test_reloc_riscv.c).
list(APPEND DUNEOS_KERNEL_SRCS "${CMAKE_CURRENT_LIST_DIR}/reloc/loader_reloc_riscv.c")

list(APPEND DUNEOS_ARCH_PRIV_INCLUDE_DIRS
    "${CMAKE_CURRENT_LIST_DIR}/reloc"
    "${CMAKE_CURRENT_LIST_DIR}/../xtensa_esp32s3/hal"  # ll_idf.h, the thin layer under the LL headers (ADR 085)
    "${CMAKE_CURRENT_LIST_DIR}/../../lib/elf/include"  # duneos/elf.h, the R_RISCV_* numbers
)

list(APPEND DUNEOS_ARCH_LINK_WRAPS esp_panic_handler)

# Peripheral HALs gated on the symbol that gates their sole consumer, exactly as the Xtensa module
# does (the kernel component is WHOLE_ARCHIVE: an unguarded entry is force-linked on every board).
# hal_wifi.c drives the chip's own radio through esp_wifi; the P4 has none, so it is built only
# when a board asks for the native WiFi driver on its own radio. A board whose radio is a
# companion chip takes src/drivers/net/hosted instead, over the transport of the arch.
if(CONFIG_DUNEOS_DIAG_OSAL_CONFORMANCE)
    list(APPEND DUNEOS_KERNEL_SRCS "${_DUNEOS_PORTABLE_HAL}/diag_irq.c")  # its answers for a chip without that interrupt
endif()

if(CONFIG_DUNEOS_NET)
    list(APPEND DUNEOS_KERNEL_SRCS "${_DUNEOS_PORTABLE_HAL}/lwip_start_idf.c"
                                   "${_DUNEOS_PORTABLE_HAL}/hal_lwip_dhcps.c")
endif()

if(CONFIG_DUNEOS_DRV_WIFI)
    if(CONFIG_DUNEOS_WIFI_TRANSPORT_ESP_HOSTED_SDIO)
        if(DUNEOS_SDMMC_DRIVER STREQUAL "idf")
            list(APPEND DUNEOS_KERNEL_SRCS "${_DUNEOS_PORTABLE_HAL}/hosted_sdio.c")
        endif()
    else()
        list(APPEND DUNEOS_KERNEL_SRCS "${_DUNEOS_PORTABLE_HAL}/hal_wifi.c"
                                       "${_DUNEOS_PORTABLE_HAL}/hal_wifi_idf.c")
    endif()
endif()


# The SDMMC controller (DUNEOS_SDMMC_DRIVER: sources.cmake).
if(NOT DUNEOS_SDMMC_DRIVER STREQUAL "idf")
    list(APPEND DUNEOS_KERNEL_SRCS "${CMAKE_CURRENT_LIST_DIR}/hal/hal_sdmmc.c")
    if(DUNEOS_SDMMC_DRIVER STREQUAL "ll")
        list(APPEND DUNEOS_KERNEL_SRCS "${CMAKE_CURRENT_LIST_DIR}/hal/sd_power_idf.c")
    endif()
    if("$ENV{DUNEOS_HAL_SDMMC_PROBE}" STREQUAL "1")
        list(APPEND DUNEOS_KERNEL_SRCS "${CMAKE_CURRENT_LIST_DIR}/hal/hal_sdmmc_probe.c")
    endif()
endif()

# hal_spi.c drives the DMA of the ESP32 and the ESP32-S3; the C3 and the P4 keep ESP-IDF's driver.
# Unguarded: the SD card uses it on a board that declares no raw bus.
list(APPEND DUNEOS_KERNEL_SRCS "${_DUNEOS_PORTABLE_HAL}/hal_spi_idf.c")

# HAL-LL-01: ll_intr.c owns the CPUs' interrupt lines, ll_gates.c the peripherals' clock and reset gates,
# ll_analog.c the analog bus, the SAR's power and the ADC units, ll_rtc_intr.c the RTC block's interrupt, for
# DuneOS's drivers and for the ESP-IDF code still in the image, whose names the link sends to them
# (ll_names.cmake). A name with no caller is sent to a __wrap_ nobody defines, so a new caller is a link error
# and not a second owner. Comparison builds, never a
# shipped image: DUNEOS_HAL_CHIP_BACKEND=idf in the environment of the configure keeps ESP-IDF's owners,
# DUNEOS_HAL_CHIP_PROBE=1 adds hal_chip_probe.c. Recorded in the cache and warned about as the others.
include("${_DUNEOS_PORTABLE_HAL}/ll_names.cmake")
if("$ENV{DUNEOS_HAL_CHIP_BACKEND}" STREQUAL "idf")
    set(_hal_chip_idf ON)
    list(APPEND DUNEOS_KERNEL_SRCS "${_DUNEOS_PORTABLE_HAL}/ll_chip_idf.c")
else()
    set(_hal_chip_idf OFF)
    list(APPEND DUNEOS_KERNEL_SRCS "${_DUNEOS_PORTABLE_HAL}/ll_intr.c" "${_DUNEOS_PORTABLE_HAL}/ll_gates.c"
         "${_DUNEOS_PORTABLE_HAL}/ll_analog.c" "${_DUNEOS_PORTABLE_HAL}/ll_rtc_intr.c")
    list(APPEND DUNEOS_ARCH_LINK_WRAPS ${LL_ANALOG_NAMES} ${LL_RTC_INTR_NAMES})
    list(APPEND DUNEOS_ARCH_LINK_WRAPS esp_intr_alloc esp_intr_alloc_intrstatus esp_intr_alloc_info esp_intr_free
         esp_intr_enable esp_intr_disable esp_intr_get_cpu esp_intr_noniram_disable esp_intr_noniram_enable
         esp_intr_enable_source esp_intr_disable_source esp_intr_dump)
    list(APPEND DUNEOS_ARCH_LINK_WRAPS esp_intr_alloc_bind esp_intr_alloc_intrstatus_bind esp_intr_get_intno
         esp_intr_set_in_iram esp_intr_mark_shared esp_intr_reserve esp_intr_ptr_in_isr_region ets_isr_mask
         ets_isr_unmask)
    list(APPEND DUNEOS_ARCH_LINK_WRAPS periph_rcc_enter periph_rcc_exit periph_rcc_acquire_enter periph_rcc_acquire_exit
         periph_rcc_release_enter periph_rcc_release_exit io_mux_enable_lp_io_clock
         io_mux_force_disable_lp_io_clock io_mux_is_lp_io_in_use)
    list(APPEND DUNEOS_ARCH_LINK_WRAPS periph_module_enable periph_module_disable periph_module_reset
         wifi_bt_common_module_enable wifi_bt_common_module_disable wifi_module_enable wifi_module_disable
         phy_module_enable phy_module_disable phy_module_has_clock_bits coex_module_enable coex_module_disable)
endif()
# The ESP32-P4's supply outputs, two of which feed the flash and the PSRAM: a wrong level can destroy the board.
# ESP-IDF's driver has them unless DUNEOS_HAL_LDO_BACKEND=ll asks for ll_ldo.c.
if("$ENV{DUNEOS_HAL_LDO_BACKEND}" STREQUAL "ll" AND IDF_TARGET STREQUAL "esp32p4" AND NOT _hal_chip_idf)
    set(_hal_ldo_ll ON)
    list(APPEND DUNEOS_KERNEL_SRCS "${CMAKE_CURRENT_LIST_DIR}/hal/ll_ldo.c")
    list(APPEND DUNEOS_ARCH_LINK_WRAPS ${LL_LDO_NAMES})
    message(WARNING "DUNEOS_HAL_LDO: ll_ldo.c drives the supply outputs")
else()
    set(_hal_ldo_ll OFF)
endif()
if(NOT "${_hal_ldo_ll}" STREQUAL "${DUNEOS_HAL_LDO_BUILT}")
    message(STATUS "DUNEOS_HAL_LDO ll: ${DUNEOS_HAL_LDO_BUILT} -> ${_hal_ldo_ll}")
endif()
set(DUNEOS_HAL_LDO_BUILT "${_hal_ldo_ll}" CACHE INTERNAL "Supply driver of the last configure")
if("$ENV{DUNEOS_HAL_CHIP_PROBE}" STREQUAL "1")
    set(_hal_chip_probe ON)
    list(APPEND DUNEOS_KERNEL_SRCS "${_DUNEOS_PORTABLE_HAL}/hal_chip_probe.c")
    # The read-out of the supplies stands in front of their driver, whichever it is.
    if(IDF_TARGET STREQUAL "esp32p4")
        list(APPEND DUNEOS_KERNEL_SRCS "${CMAKE_CURRENT_LIST_DIR}/hal/hal_ldo_probe.c")
        if(_hal_ldo_ll)
            set_source_files_properties("${CMAKE_CURRENT_LIST_DIR}/hal/hal_ldo_probe.c" PROPERTIES COMPILE_DEFINITIONS HAL_LDO_PROBE_LL=1)
            set_source_files_properties("${CMAKE_CURRENT_LIST_DIR}/hal/ll_ldo.c" PROPERTIES COMPILE_DEFINITIONS
                "__wrap_esp_ldo_acquire_channel=ll_probed_acquire_channel;__wrap_esp_ldo_release_channel=ll_probed_release_channel;__wrap_esp_ldo_channel_adjust_voltage=ll_probed_channel_adjust_voltage")
        else()
            list(APPEND DUNEOS_ARCH_LINK_WRAPS esp_ldo_acquire_channel esp_ldo_release_channel esp_ldo_channel_adjust_voltage)
        endif()
    endif()
else()
    set(_hal_chip_probe OFF)
endif()
if(NOT "${_hal_chip_idf}/${_hal_chip_probe}" STREQUAL "${DUNEOS_HAL_CHIP_BUILT}")
    message(STATUS "DUNEOS_HAL_CHIP idf/probe: ${DUNEOS_HAL_CHIP_BUILT} -> ${_hal_chip_idf}/${_hal_chip_probe}")
endif()
set(DUNEOS_HAL_CHIP_BUILT "${_hal_chip_idf}/${_hal_chip_probe}" CACHE INTERNAL "Lines, gates and probe of the last configure")
if(_hal_chip_idf OR _hal_chip_probe)
    message(WARNING "DUNEOS_HAL_CHIP: this is a comparison build, not a shipped image")
endif()

# /dev/dsp over the I2S peripheral (ADR 049), on the LL headers and ll_gdma.c, as on the S3.
# HAL-LL-01 comparison builds, never a shipped image: DUNEOS_HAL_PERIPH_BACKEND=idf in the environment of
# the configure builds hal_i2s_idf.c on ESP-IDF's driver, DUNEOS_HAL_PERIPH_PROBE=1 adds hal_i2s_probe.c
# (build it with DUNEOS_AUDIO_PA_HOLD_OFF=1: it plays).
if("$ENV{DUNEOS_HAL_PERIPH_BACKEND}" STREQUAL "idf")
    set(_hal_periph_idf ON)
else()
    set(_hal_periph_idf OFF)
endif()
if(DEFINED ENV{DUNEOS_HAL_PERIPH_PROBE} AND NOT "$ENV{DUNEOS_HAL_PERIPH_PROBE}" STREQUAL "0")
    set(_hal_periph_probe ON)
else()
    set(_hal_periph_probe OFF)
endif()
if(NOT "${_hal_periph_idf}/${_hal_periph_probe}" STREQUAL "${DUNEOS_HAL_PERIPH_BUILT}")
    message(STATUS "DUNEOS_HAL_PERIPH idf/probe: ${DUNEOS_HAL_PERIPH_BUILT} -> ${_hal_periph_idf}/${_hal_periph_probe}")
endif()
set(DUNEOS_HAL_PERIPH_BUILT "${_hal_periph_idf}/${_hal_periph_probe}" CACHE INTERNAL "I2S backend and probe of the last configure")
if(_hal_periph_idf OR _hal_periph_probe)
    message(WARNING "DUNEOS_HAL_PERIPH: this is a comparison build, not a shipped image")
endif()
if(CONFIG_DUNEOS_DRV_I2S)
    if(_hal_periph_idf)
        list(APPEND DUNEOS_KERNEL_SRCS "${_DUNEOS_PORTABLE_HAL}/hal_i2s_idf.c")
    else()
        # The AHB DMA is DuneOS's here. ESP-IDF code that asks for one of its channels fails the link
        # (nobody defines the __wrap_); the AXI DMA is another controller and stays ESP-IDF's.
        list(APPEND DUNEOS_KERNEL_SRCS "${_DUNEOS_PORTABLE_HAL}/hal_i2s.c" "${_DUNEOS_PORTABLE_HAL}/ll_gdma.c")
        list(APPEND DUNEOS_ARCH_LINK_WRAPS gdma_new_ahb_channel)
    endif()
    if(_hal_periph_probe)
        list(APPEND DUNEOS_KERNEL_SRCS "${_DUNEOS_PORTABLE_HAL}/hal_i2s_probe.c")
        set_source_files_properties(${_DUNEOS_PORTABLE_HAL}/hal_i2s_probe.c PROPERTIES COMPILE_DEFINITIONS HAL_PROBE_ALONE=1)
    endif()
endif()

if(CONFIG_DUNEOS_HAL_ADC)
    list(APPEND DUNEOS_KERNEL_SRCS "${_DUNEOS_PORTABLE_HAL}/hal_adc_idf.c")
endif()

# HAL-LL-01 LL-6 comparison builds, never a shipped image: DUNEOS_HAL_UART_BACKEND=idf in the
# environment of the configure builds the previous UART-driver backend (hal_uart_idf.c) instead of
# hal_uart.c, DUNEOS_HAL_UART_PROBE=1 adds the register read-back probe (hal_uart_probe.c). The
# environment is re-read on every configure and recorded in the cache, as the PWM one is.
if("$ENV{DUNEOS_HAL_UART_BACKEND}" STREQUAL "idf")
    set(_hal_uart_idf ON)
else()
    set(_hal_uart_idf OFF)
endif()
if(DEFINED ENV{DUNEOS_HAL_UART_PROBE} AND NOT "$ENV{DUNEOS_HAL_UART_PROBE}" STREQUAL "0")
    set(_hal_uart_probe ON)
else()
    set(_hal_uart_probe OFF)
endif()
if(NOT "${_hal_uart_idf}/${_hal_uart_probe}" STREQUAL "${DUNEOS_HAL_UART_BUILT}")
    message(STATUS "DUNEOS_HAL_UART idf/probe: ${DUNEOS_HAL_UART_BUILT} -> ${_hal_uart_idf}/${_hal_uart_probe}")
endif()
set(DUNEOS_HAL_UART_BUILT "${_hal_uart_idf}/${_hal_uart_probe}" CACHE INTERNAL "UART backend and probe of the last configure")
if(_hal_uart_idf OR _hal_uart_probe)
    message(WARNING "DUNEOS_HAL_UART: this is a comparison build, not a shipped image")
endif()
if(_hal_uart_idf)
    set(BOARD_CONFIG "${DUNEOS_BOARD_CONFIG_DIR}/board_config.h")
    include("${CMAKE_CURRENT_LIST_DIR}/uart_idf_guard.cmake")
    list(APPEND DUNEOS_KERNEL_SRCS "${_DUNEOS_PORTABLE_HAL}/hal_uart_idf.c")
else()
    list(APPEND DUNEOS_KERNEL_SRCS "${_DUNEOS_PORTABLE_HAL}/hal_uart.c")
endif()
if(_hal_uart_probe)
    list(APPEND DUNEOS_KERNEL_SRCS "${_DUNEOS_PORTABLE_HAL}/hal_uart_probe.c")
endif()

# HAL-LL-01 stage LL-7 comparison builds, never a shipped image: DUNEOS_HAL_GPIO_BACKEND=idf in the
# environment of the configure builds the previous GPIO-driver backend (hal_gpio_idf.c) instead of
# hal_gpio.c, DUNEOS_HAL_GPIO_PROBE=1 adds the register read-back probe (hal_gpio_probe.c).
# Same recording and warning as the PWM ones below.
if("$ENV{DUNEOS_HAL_GPIO_BACKEND}" STREQUAL "idf")
    set(_hal_gpio_idf ON)
else()
    set(_hal_gpio_idf OFF)
endif()
if(DEFINED ENV{DUNEOS_HAL_GPIO_PROBE} AND NOT "$ENV{DUNEOS_HAL_GPIO_PROBE}" STREQUAL "0")
    set(_hal_gpio_probe ON)
else()
    set(_hal_gpio_probe OFF)
endif()
if(NOT "${_hal_gpio_idf}/${_hal_gpio_probe}" STREQUAL "${DUNEOS_HAL_GPIO_BUILT}")
    message(STATUS "DUNEOS_HAL_GPIO idf/probe: ${DUNEOS_HAL_GPIO_BUILT} -> ${_hal_gpio_idf}/${_hal_gpio_probe}")
endif()
set(DUNEOS_HAL_GPIO_BUILT "${_hal_gpio_idf}/${_hal_gpio_probe}" CACHE INTERNAL "GPIO backend and probe of the last configure")
if(_hal_gpio_idf OR _hal_gpio_probe)
    message(WARNING "DUNEOS_HAL_GPIO: this is a comparison build, not a shipped image")
endif()
if(_hal_gpio_idf)
    list(APPEND DUNEOS_KERNEL_SRCS "${_DUNEOS_PORTABLE_HAL}/hal_gpio_idf.c")
else()
    list(APPEND DUNEOS_KERNEL_SRCS "${_DUNEOS_PORTABLE_HAL}/hal_gpio.c" "${_DUNEOS_PORTABLE_HAL}/hal_gpio_names.c")
    # DuneOS owns the GPIO interrupt: ESP-IDF code that still uses the driver's service (SDSPI,
    # esp_hosted) lands on hal_gpio.c's table, never on a second service that would take the line (hal_gpio.c).
    list(APPEND DUNEOS_ARCH_LINK_WRAPS ${LL_GPIO_NAMES})
endif()
if(_hal_gpio_probe)
    list(APPEND DUNEOS_KERNEL_SRCS "${_DUNEOS_PORTABLE_HAL}/hal_gpio_probe.c")
endif()

# The backlight driver's PWM output (LEDC is the same on every Espressif chip).
# HAL-LL-01 comparison builds, never a shipped image, read from the environment of the configure
# and recorded in the cache (as DUNEOS_WIFI_BLOB_TRACE is): DUNEOS_HAL_I2C_BACKEND=idf builds the
# previous esp_driver_i2c backend (hal_i2c_idf.c) instead of hal_i2c.c; DUNEOS_HAL_I2C_PROBE=1 and
# DUNEOS_HAL_PWM_PROBE=1 add the register read-back probes (hal_i2c_probe.c, hal_pwm_probe.c).
if("$ENV{DUNEOS_HAL_I2C_BACKEND}" STREQUAL "idf")
    set(_hal_i2c_idf ON)
else()
    set(_hal_i2c_idf OFF)
endif()
if(DEFINED ENV{DUNEOS_HAL_I2C_PROBE} AND NOT "$ENV{DUNEOS_HAL_I2C_PROBE}" STREQUAL "0")
    set(_hal_i2c_probe ON)
else()
    set(_hal_i2c_probe OFF)
endif()
if(DEFINED ENV{DUNEOS_HAL_PWM_PROBE} AND NOT "$ENV{DUNEOS_HAL_PWM_PROBE}" STREQUAL "0")
    set(_hal_pwm_probe ON)
else()
    set(_hal_pwm_probe OFF)
endif()
set(_hal_cmp "i2c-idf=${_hal_i2c_idf} i2c-probe=${_hal_i2c_probe} pwm-probe=${_hal_pwm_probe}")
if(NOT "${_hal_cmp}" STREQUAL "${DUNEOS_HAL_COMPARE_BUILT}")
    message(STATUS "DUNEOS_HAL comparison: ${DUNEOS_HAL_COMPARE_BUILT} -> ${_hal_cmp}")
endif()
set(DUNEOS_HAL_COMPARE_BUILT "${_hal_cmp}" CACHE INTERNAL "HAL comparison options of the last configure")
if(_hal_i2c_idf OR _hal_i2c_probe OR _hal_pwm_probe)
    message(WARNING "DUNEOS_HAL: this is a comparison build, not a shipped image")
endif()

# No ESP-IDF driver of a comparison build in the image: the rest of the GPIO library's names are traps.
if(NOT (_hal_gpio_idf OR _hal_periph_idf OR _hal_uart_idf OR _hal_i2c_idf))
    list(APPEND DUNEOS_ARCH_LINK_WRAPS ${LL_GPIO_TRAPS})
endif()

if(CONFIG_DUNEOS_DRV_I2C)
    if(_hal_i2c_idf)
        list(APPEND DUNEOS_KERNEL_SRCS "${_DUNEOS_PORTABLE_HAL}/hal_i2c_idf.c")
    else()
        list(APPEND DUNEOS_KERNEL_SRCS "${_DUNEOS_PORTABLE_HAL}/hal_i2c.c")
    endif()
    if(_hal_i2c_probe)
        list(APPEND DUNEOS_KERNEL_SRCS "${_DUNEOS_PORTABLE_HAL}/hal_i2c_probe.c")
        set_source_files_properties(${_DUNEOS_PORTABLE_HAL}/hal_i2c.c ${_DUNEOS_PORTABLE_HAL}/hal_i2c_idf.c ${_DUNEOS_PORTABLE_HAL}/hal_i2c_probe.c
            PROPERTIES COMPILE_DEFINITIONS HAL_I2C_PROBE_BUILD=1)
    endif()
endif()

if(CONFIG_DUNEOS_DRV_BACKLIGHT)
    list(APPEND DUNEOS_KERNEL_SRCS "${_DUNEOS_PORTABLE_HAL}/hal_pwm.c")
    if(_hal_pwm_probe)
        list(APPEND DUNEOS_KERNEL_SRCS "${_DUNEOS_PORTABLE_HAL}/hal_pwm_probe.c")
    endif()
endif()

# A MIPI-DSI panel behind /dev/fb0. DSI, the DPI scan-out and the PPA exist only on the P4, so
# this HAL is RISC-V code of the arch (arch/riscv32/hal/), not one of the portable files above.
# The comparison backend of the periph switch above is ESP-IDF's esp_lcd, PPA, 2D-DMA and AXI-DMA drivers;
# without it their first call is a link error, so none of them comes back beside ours.
if(CONFIG_DUNEOS_DRV_FB_DSI)
    if(_hal_periph_idf)
        list(APPEND DUNEOS_KERNEL_SRCS "${CMAKE_CURRENT_LIST_DIR}/hal/hal_dsi_display_idf.c")
    else()
        list(APPEND DUNEOS_KERNEL_SRCS "${CMAKE_CURRENT_LIST_DIR}/hal/hal_dsi_display.c"
                                       "${CMAKE_CURRENT_LIST_DIR}/hal/ll_ppa.c")
        list(APPEND DUNEOS_ARCH_LINK_WRAPS esp_lcd_new_dsi_bus ppa_register_client dma2d_acquire_pool dw_gdma_new_channel)
    endif()
    if(_hal_periph_probe)
        list(APPEND DUNEOS_KERNEL_SRCS "${CMAKE_CURRENT_LIST_DIR}/hal/hal_dsi_probe.c")
    endif()
    list(APPEND DUNEOS_ARCH_PRIV_INCLUDE_DIRS
        "${CMAKE_CURRENT_LIST_DIR}/../../lib/fb_xform/include"   # duneos/fb_xform.h
        "${CMAKE_CURRENT_LIST_DIR}/../../lib/st7701/include"     # duneos/st7701.h
    )
endif()

# The connector shared by USB-Serial-JTAG and the full-speed OTG controller (hal_usb.h): the PHY
# selector, the words that survive a reset and the low-power watchdog. Empty unless the board
# declares usb.otg_port (DUNEOS_USB_OTG_PHY).
if(CONFIG_DUNEOS_DRV_USB_CDC)
    list(APPEND DUNEOS_KERNEL_SRCS "${CMAKE_CURRENT_LIST_DIR}/hal/hal_usb.c")
endif()
if(CONFIG_DUNEOS_DRV_USB_MSC OR CONFIG_DUNEOS_DRV_USB_MTP OR CONFIG_DUNEOS_DRV_USB_CDC)
    list(APPEND DUNEOS_KERNEL_SRCS "${_DUNEOS_PORTABLE_HAL}/hal_usb_otg.c"
                                   "${_DUNEOS_PORTABLE_HAL}/hal_usb_dwc2.c")
endif()

list(APPEND DUNEOS_KERNEL_REQUIRES
    riscv               # the RISC-V counterpart of the `xtensa` component
    esp_hw_support
    esp_hal_uart        # hal_uart.c:24 (hal/uart_ll.h, hal/uart_periph.h)
    esp_hal_gpio        # hal_gpio.c (hal/gpio_ll.h, hal/rtc_io_ll.h)
    esp_driver_gpio     # ll_idf.h:32 (esp_private/gpio.h)
    esp_hal_i2c         # hal_i2c.c:22 (hal/i2c_periph.h, hal/i2c_ll.h)
    esp_hal_usb         # hal_usb_otg.c:20 (hal/usb_wrap_ll.h)
    esp_driver_spi      # hal_spi_idf.c
    esp_partition       # hal_flash_idf.c
    spi_flash           # kernel/duneos_kernel/src/diag/measure.c:43 (the measurement kernel; the Xtensa arch.cmake names it for its own flash driver)
    esp_driver_sdmmc    # kernel/duneos_kernel/src/drivers/storage/sd_slot_sdmmc.c (boards that declare it)
    sdmmc               # sd_pwr_ctrl_by_on_chip_ldo.h
    esp_adc             # hal_adc_idf.c
    esp_timer           # hal_time.c
    esp_hal_clock       # ll_gates.c:65 (hal/clk_gate_ll.h), the chips with a radio
    esp_hal_regi2c      # ll_analog.c:18 (esp_private/regi2c_ctrl.h)
    efuse               # ll_analog.c (esp_efuse_rtc_calib.h)
    esp_hal_timg        # hal_chip_probe.c:18 (hal/timer_ll.h)
    esp_hal_ledc        # hal_pwm.c:15 (hal/ledc_ll.h)
    esp_hal_i2s         # hal_i2s.c (hal/i2s_ll.h, hal/i2s_periph.h)
    esp_hal_dma         # ll_gdma.h (hal/ahb_dma_ll.h)
)

# hal_i2s.c is written on hal/i2s_ll.h; the I2S driver is only the comparison backend.
if(_hal_periph_idf)
    list(APPEND DUNEOS_KERNEL_REQUIRES esp_driver_i2s)  # hal_i2s_idf.c
    if(IDF_TARGET STREQUAL "esp32p4")
        list(APPEND DUNEOS_KERNEL_REQUIRES esp_lcd esp_driver_ppa)  # hal_dsi_display_idf.c
    endif()
endif()

# hal_uart.c is written on hal/uart_ll.h (esp_hal_uart); the UART driver is only the comparison backend.
if(_hal_uart_idf)
    list(APPEND DUNEOS_KERNEL_REQUIRES esp_driver_uart)  # hal_uart_idf.c:10
endif()

# hal_i2c.c is written on hal/i2c_ll.h (esp_hal_i2c); the I2C driver is only the comparison backend.
if(_hal_i2c_idf)
    list(APPEND DUNEOS_KERNEL_REQUIRES esp_driver_i2c)  # hal_i2c_idf.c:9
endif()

if(IDF_TARGET STREQUAL "esp32p4")
    list(APPEND DUNEOS_KERNEL_REQUIRES
        esp_hal_lcd     # hal_dsi_display.c (hal/mipi_dsi_ll.h)
        esp_hal_ppa     # ll_ppa.c (hal/ppa_ll.h)
        esp_mm          # ll_idf.h, hal_usb_otg.c: esp_cache_msync
    )
endif()

unset(_DUNEOS_PORTABLE_HAL)
