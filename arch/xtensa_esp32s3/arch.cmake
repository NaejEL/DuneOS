# arch/xtensa_esp32s3/arch.cmake
#
# Self-selecting arch module for Xtensa ESP32-S3 / ESP-IDF.
# Included automatically by duneos_kernel/CMakeLists.txt via file(GLOB).
# Returns immediately when building for a different architecture.
#
# To add a new architecture: create arch/<new_arch>/arch.cmake — zero changes
# to duneos_kernel/CMakeLists.txt or any other core file.
#
# Guard uses three independent variables to survive both ESP-IDF build phases:
#   CONFIG_IDF_TARGET_ARCH_XTENSA — set from sdkconfig.cmake in normal build phase
#   IDF_TARGET_ARCH                — set via __build_write_properties in the
#                                    requirements phase (sdkconfig.cmake is NOT
#                                    loaded there, so CONFIG_* vars are empty)
#   DUNEOS_ARCH                    — set by non-ESP-IDF toolchain plugins (dbt)
if(NOT CONFIG_IDF_TARGET_ARCH_XTENSA
   AND NOT IDF_TARGET_ARCH STREQUAL "xtensa"
   AND NOT DUNEOS_ARCH STREQUAL "xtensa_esp32s3"
   AND NOT DUNEOS_ARCH STREQUAL "xtensa_esp32")
    return()
endif()

# HAL source implementations.  Public headers live in duneos_kernel/include/duneos/
# with no ESP-IDF types; ESP-IDF is contained entirely in these .c files.
list(APPEND DUNEOS_KERNEL_SRCS
    "${CMAKE_CURRENT_LIST_DIR}/hal/hal_heap_map.c"  # the S3's idle RAM; empty on every other chip
    "${CMAKE_CURRENT_LIST_DIR}/hal/hal_time.c"
    "${CMAKE_CURRENT_LIST_DIR}/hal/hal_sleep.c"  # deep sleep (ADR 067); the neutral power code reaches ESP-IDF's sleep API only here
    "${CMAKE_CURRENT_LIST_DIR}/hal/hal_random.c"  # getentropy: esp_fill_random behind hal_random.h
    "${CMAKE_CURRENT_LIST_DIR}/hal/hal_wifi.c"  # WiFi HAL (the portable driver calls only hal_wifi.h)
    "${CMAKE_CURRENT_LIST_DIR}/hal/hal_usj.c"  # the USB Serial/JTAG port; stubs on the plain ESP32
)

# The block device under LittleFS. DuneOS drives the flash itself on the S3 and the ESP32, and ESP-IDF's callers
# (NVS) with it; the measurement kernel and DUNEOS_HAL_FLASH_BACKEND=idf (a comparison build, never a shipped
# image) stay on esp_partition. Recorded in the cache as the WiFi backend below is.
set(_hal_flash_idf ON)
if((IDF_TARGET STREQUAL "esp32s3" OR IDF_TARGET STREQUAL "esp32") AND NOT "$ENV{DUNEOS_HAL_FLASH_BACKEND}" STREQUAL "idf"
   AND ("$ENV{DUNEOS_MEASURE}" STREQUAL "" OR "$ENV{DUNEOS_MEASURE}" STREQUAL "0"))
    set(_hal_flash_idf OFF)
endif()
if(NOT "${_hal_flash_idf}" STREQUAL "${DUNEOS_HAL_FLASH_BUILT}")
    message(STATUS "DUNEOS_HAL_FLASH idf: ${DUNEOS_HAL_FLASH_BUILT} -> ${_hal_flash_idf}")
endif()
set(DUNEOS_HAL_FLASH_BUILT "${_hal_flash_idf}" CACHE INTERNAL "Flash backend of the last configure")
if(_hal_flash_idf)
    message(WARNING "DUNEOS_HAL_FLASH: this is a comparison build, not a shipped image")
    list(APPEND DUNEOS_KERNEL_SRCS "${CMAKE_CURRENT_LIST_DIR}/hal/hal_flash_idf.c")
else()
    list(APPEND DUNEOS_KERNEL_SRCS "${CMAKE_CURRENT_LIST_DIR}/hal/hal_flash.c"
                                   "${CMAKE_CURRENT_LIST_DIR}/hal/hal_flash_start.c")
    if(IDF_TARGET STREQUAL "esp32s3")
        list(APPEND DUNEOS_KERNEL_SRCS "${CMAKE_CURRENT_LIST_DIR}/hal/hal_cache.c")
    endif()
endif()

# What runs under hal_wifi.c (wifi_backend.h): DuneOS's adapter on the S3, ESP-IDF's esp_wifi wrapper on
# the plain ESP32. DUNEOS_HAL_WIFI_BACKEND=idf puts the wrapper back on the S3: a comparison build, never
# a shipped image, recorded in the cache as the ones below.
if("$ENV{DUNEOS_HAL_WIFI_BACKEND}" STREQUAL "idf")
    set(_hal_wifi_idf ON)
    message(WARNING "DUNEOS_HAL_WIFI: this is a comparison build, not a shipped image")
else()
    set(_hal_wifi_idf OFF)
endif()
if(NOT "${_hal_wifi_idf}" STREQUAL "${DUNEOS_HAL_WIFI_BUILT}")
    message(STATUS "DUNEOS_HAL_WIFI idf: ${DUNEOS_HAL_WIFI_BUILT} -> ${_hal_wifi_idf}")
endif()
set(DUNEOS_HAL_WIFI_BUILT "${_hal_wifi_idf}" CACHE INTERNAL "WiFi backend of the last configure")
if(IDF_TARGET STREQUAL "esp32s3" AND NOT _hal_wifi_idf)
    list(APPEND DUNEOS_KERNEL_SRCS
        "${CMAKE_CURRENT_LIST_DIR}/hal/wifi_blob.c"
        "${CMAKE_CURRENT_LIST_DIR}/hal/wifi_blob_osi.c"
        "${CMAKE_CURRENT_LIST_DIR}/hal/wifi_blob_osal.c"
        "${CMAKE_CURRENT_LIST_DIR}/hal/wifi_blob_events.c")
else()
    list(APPEND DUNEOS_KERNEL_SRCS "${CMAKE_CURRENT_LIST_DIR}/hal/hal_wifi_idf.c")
endif()

# NET-RAM-03 calibration build only (DUNEOS_NET_RAM_PROBE): the heap region walk behind
# duneos/hal_heap.h. A shipped image does not carry this file.
if(NOT "$ENV{DUNEOS_NET_RAM_PROBE}" STREQUAL "" AND NOT "$ENV{DUNEOS_NET_RAM_PROBE}" STREQUAL "0")
    list(APPEND DUNEOS_KERNEL_SRCS "${CMAKE_CURRENT_LIST_DIR}/hal/hal_heap.c")
    list(APPEND DUNEOS_ARCH_PRIV_INCLUDE_DIRS "${CMAKE_CURRENT_LIST_DIR}/../../../lib/heap/include")  # hal/hal_heap.c:10
endif()

# Unguarded: CONFIG_* is empty in the requirements phase.
list(APPEND DUNEOS_KERNEL_REQUIRES heap)  # hal/hal_heap_map.c:21 — esp_heap_caps.h (hal_heap.c:8 too)

if(CONFIG_DUNEOS_DIAG_OSAL_CONFORMANCE)
    list(APPEND DUNEOS_KERNEL_SRCS "${CMAKE_CURRENT_LIST_DIR}/hal/diag_irq.c")
endif()

# Peripheral HALs are gated on the symbol that already gates their sole consumer.
# The kernel component is registered WHOLE_ARCHIVE, so an unguarded SRCS entry is
# force-linked on every board and drags in the ESP-IDF component it calls together
# with that component's .init_array constructors — esp_adc's adc_hw_calibration()
# busy-waits forever under qemu-xtensa on a board that has no ADC at all.
# Guard SRCS only: CONFIG_* is empty during the ESP-IDF requirements phase, so the
# same guard on DUNEOS_KERNEL_REQUIRES would hide headers from boards that need them.
# HAL-LL-01 comparison builds of the encoder, the RMT users and the I2S, never a shipped image: DUNEOS_HAL_PERIPH_BACKEND=idf in
# the environment of the configure builds the previous ESP-IDF driver backends (hal_encoder_idf.c, hal_ir_idf.c, hal_ledstrip_idf.c, hal_i2s_idf.c),
# DUNEOS_HAL_PERIPH_PROBE=1 adds the probes, =enc, =rmt or =i2s one of them with its registers (the
# log does not hold the lines of all three and those of a boot). Recorded in the cache and warned about as the UART ones below.
if("$ENV{DUNEOS_HAL_PERIPH_BACKEND}" STREQUAL "idf")
    set(_hal_periph_idf ON)
    set(_hal_periph "_idf")
else()
    set(_hal_periph_idf OFF)
    set(_hal_periph "")
endif()
if(DEFINED ENV{DUNEOS_HAL_PERIPH_PROBE} AND NOT "$ENV{DUNEOS_HAL_PERIPH_PROBE}" STREQUAL "0")
    set(_hal_periph_probe "$ENV{DUNEOS_HAL_PERIPH_PROBE}")
else()
    set(_hal_periph_probe OFF)
endif()
if(NOT "${_hal_periph_idf}/${_hal_periph_probe}" STREQUAL "${DUNEOS_HAL_PERIPH_BUILT}")
    message(STATUS "DUNEOS_HAL_PERIPH idf/probe: ${DUNEOS_HAL_PERIPH_BUILT} -> ${_hal_periph_idf}/${_hal_periph_probe}")
endif()
set(DUNEOS_HAL_PERIPH_BUILT "${_hal_periph_idf}/${_hal_periph_probe}" CACHE INTERNAL "Encoder, RMT and I2S backend and probes of the last configure")
if(_hal_periph_idf OR NOT _hal_periph_probe STREQUAL "OFF")
    message(WARNING "DUNEOS_HAL_PERIPH: this is a comparison build, not a shipped image")
endif()

set(_hal_periph_dir ${CMAKE_CURRENT_LIST_DIR}/hal)
if(_hal_periph_probe MATCHES "^(enc|rmt|i2s)$")
    set(_hal_probe_names enc encoder rmt rmt i2s i2s)
    list(FIND _hal_probe_names ${_hal_periph_probe} _at)
    math(EXPR _at "${_at} + 1")
    list(GET _hal_probe_names ${_at} _hal_probe_file)
    set_property(SOURCE ${_hal_periph_dir}/hal_${_hal_probe_file}_probe.c APPEND PROPERTY COMPILE_DEFINITIONS HAL_PROBE_ALONE=1)
endif()

if(CONFIG_DUNEOS_DRV_LOGIC)
    list(APPEND DUNEOS_KERNEL_SRCS "${CMAKE_CURRENT_LIST_DIR}/hal/hal_logic.c")
endif()

if(CONFIG_DUNEOS_DRV_IR OR CONFIG_DUNEOS_DRV_SUBGHZ_RX)
    list(APPEND DUNEOS_KERNEL_SRCS "${CMAKE_CURRENT_LIST_DIR}/hal/hal_ir${_hal_periph}.c")
endif()

# Unguarded: the SD card, the panel and /dev/spidev use it, each under a condition of its own, and
# a board with none of them drops it at the link.
list(APPEND DUNEOS_KERNEL_SRCS "${CMAKE_CURRENT_LIST_DIR}/hal/hal_spi.c")

# HAL-LL-01: ll_intr.c owns the CPUs' interrupt lines, ll_gates.c the peripherals' clock and reset gates,
# ll_analog.c the analog bus, the SAR's power and the ADC units, ll_rtc_intr.c the RTC block's interrupt, for
# DuneOS's drivers and for the ESP-IDF code still in the image, whose names the link sends to them
# (ll_names.cmake). A name with no caller is sent to a __wrap_ nobody defines, so a new caller is a link error
# and not a second owner. Comparison builds, never a
# shipped image: DUNEOS_HAL_CHIP_BACKEND=idf in the environment of the configure keeps ESP-IDF's owners,
# DUNEOS_HAL_CHIP_PROBE=1 adds hal_chip_probe.c. Recorded in the cache and warned about as the others.
include("${CMAKE_CURRENT_LIST_DIR}/hal/ll_names.cmake")
if("$ENV{DUNEOS_HAL_CHIP_BACKEND}" STREQUAL "idf")
    set(_hal_chip_idf ON)
    list(APPEND DUNEOS_KERNEL_SRCS "${CMAKE_CURRENT_LIST_DIR}/hal/ll_chip_idf.c")
else()
    set(_hal_chip_idf OFF)
    list(APPEND DUNEOS_KERNEL_SRCS "${CMAKE_CURRENT_LIST_DIR}/hal/ll_intr.c" "${CMAKE_CURRENT_LIST_DIR}/hal/ll_gates.c"
         "${CMAKE_CURRENT_LIST_DIR}/hal/ll_analog.c" "${CMAKE_CURRENT_LIST_DIR}/hal/ll_rtc_intr.c")
    list(APPEND DUNEOS_ARCH_LINK_WRAPS ${LL_ANALOG_NAMES} ${LL_RTC_INTR_NAMES})
    list(APPEND DUNEOS_ARCH_LINK_WRAPS esp_intr_alloc esp_intr_alloc_intrstatus esp_intr_alloc_info esp_intr_free
         esp_intr_enable esp_intr_disable esp_intr_get_cpu esp_intr_noniram_disable esp_intr_noniram_enable
         esp_intr_enable_source esp_intr_disable_source esp_intr_dump)
    list(APPEND DUNEOS_ARCH_LINK_WRAPS esp_intr_alloc_bind esp_intr_alloc_intrstatus_bind esp_intr_get_intno
         esp_intr_set_in_iram esp_intr_mark_shared esp_intr_reserve esp_intr_ptr_in_isr_region ets_isr_mask
         ets_isr_unmask)
    list(APPEND DUNEOS_ARCH_LINK_WRAPS periph_rcc_enter periph_rcc_exit periph_rcc_acquire_enter periph_rcc_acquire_exit
         periph_rcc_release_enter periph_rcc_release_exit io_mux_enable_lp_io_clock
         io_mux_force_disable_lp_io_clock io_mux_is_lp_io_in_use
         periph_module_enable periph_module_reset wifi_bt_common_module_enable
         wifi_bt_common_module_disable wifi_module_enable wifi_module_disable phy_module_enable phy_module_disable
         phy_module_has_clock_bits)
    list(APPEND DUNEOS_ARCH_LINK_WRAPS periph_module_disable coex_module_enable coex_module_disable)
endif()
if("$ENV{DUNEOS_HAL_CHIP_PROBE}" STREQUAL "1")
    set(_hal_chip_probe ON)
    list(APPEND DUNEOS_KERNEL_SRCS "${CMAKE_CURRENT_LIST_DIR}/hal/hal_chip_probe.c")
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

# The OTG controller and the connector it shares with USB-Serial-JTAG (hal_usb.h).
if(CONFIG_DUNEOS_DRV_USB_MSC OR CONFIG_DUNEOS_DRV_USB_MTP OR CONFIG_DUNEOS_DRV_USB_CDC)
    list(APPEND DUNEOS_KERNEL_SRCS "${CMAKE_CURRENT_LIST_DIR}/hal/hal_usb.c"
                                   "${CMAKE_CURRENT_LIST_DIR}/hal/hal_usb_otg.c"
                                   "${CMAKE_CURRENT_LIST_DIR}/hal/hal_usb_dwc2.c")
endif()

# The general DMA of the ESP32-S3 has one allocator, ll_gdma.c. Every gdma_*() entry point of ESP-IDF is
# sent to a __wrap_ nobody defines, so ESP-IDF code that wants one fails the link instead of
# bringing a second allocator in. The comparison build keeps ESP-IDF's.
if(IDF_TARGET STREQUAL "esp32s3" AND NOT _hal_periph_idf)
    list(APPEND DUNEOS_KERNEL_SRCS "${CMAKE_CURRENT_LIST_DIR}/hal/ll_gdma.c")
    list(APPEND DUNEOS_ARCH_LINK_WRAPS gdma_new_ahb_channel gdma_del_channel gdma_get_group_channel_id
         gdma_connect gdma_disconnect gdma_config_transfer gdma_get_channel_alignment_constraints
         gdma_reset gdma_start
         gdma_stop gdma_append gdma_apply_strategy gdma_set_priority
         gdma_register_tx_event_callbacks gdma_register_rx_event_callbacks gdma_request_link_switch_event
         gdma_get_buffer_alignment_constraint gdma_get_free_m2m_trig_id_mask)
endif()

if(CONFIG_DUNEOS_DRV_I2S)
    list(APPEND DUNEOS_KERNEL_SRCS "${CMAKE_CURRENT_LIST_DIR}/hal/hal_i2s${_hal_periph}.c")
    if(NOT _hal_periph_probe STREQUAL "OFF")
        # The amplifiers of these boards have no switch: a probe build connects no pad, so it is silent.
        if(_hal_periph_probe MATCHES "^(1|i2s)$")
            list(APPEND DUNEOS_KERNEL_SRCS "${CMAKE_CURRENT_LIST_DIR}/hal/hal_i2s_probe.c")
        endif()
        set_property(SOURCE ${_hal_periph_dir}/hal_i2s${_hal_periph}.c ${_hal_periph_dir}/hal_i2s_probe.c APPEND PROPERTY COMPILE_DEFINITIONS HAL_I2S_NO_PADS=1)
    endif()
endif()

if(CONFIG_DUNEOS_DRV_LEDSTRIP)
    list(APPEND DUNEOS_KERNEL_SRCS "${CMAKE_CURRENT_LIST_DIR}/hal/hal_ledstrip${_hal_periph}.c")
endif()

if(CONFIG_DUNEOS_DRV_IR OR CONFIG_DUNEOS_DRV_SUBGHZ_RX OR CONFIG_DUNEOS_DRV_LEDSTRIP)
    if(NOT _hal_periph_idf)
        list(APPEND DUNEOS_KERNEL_SRCS "${CMAKE_CURRENT_LIST_DIR}/hal/ll_rmt.c")
    endif()
    if(_hal_periph_probe MATCHES "^(1|rmt)$")
        list(APPEND DUNEOS_KERNEL_SRCS "${CMAKE_CURRENT_LIST_DIR}/hal/hal_rmt_probe.c")
        if(NOT CONFIG_DUNEOS_DRV_IR_RX)  # the probe listens to its own transmitter on every board that has one
            set_source_files_properties(${_hal_periph_dir}/hal_ir${_hal_periph}.c
                PROPERTIES COMPILE_DEFINITIONS CONFIG_DUNEOS_DRV_IR_RX=1)
        endif()
    endif()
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
    list(APPEND DUNEOS_KERNEL_SRCS "${CMAKE_CURRENT_LIST_DIR}/hal/hal_uart_idf.c")
else()
    list(APPEND DUNEOS_KERNEL_SRCS "${CMAKE_CURRENT_LIST_DIR}/hal/hal_uart.c")
endif()
if(_hal_uart_probe)
    list(APPEND DUNEOS_KERNEL_SRCS "${CMAKE_CURRENT_LIST_DIR}/hal/hal_uart_probe.c")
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
    list(APPEND DUNEOS_KERNEL_SRCS "${CMAKE_CURRENT_LIST_DIR}/hal/hal_gpio_idf.c")
else()
    list(APPEND DUNEOS_KERNEL_SRCS "${CMAKE_CURRENT_LIST_DIR}/hal/hal_gpio.c" "${CMAKE_CURRENT_LIST_DIR}/hal/hal_gpio_names.c")
    # DuneOS owns the GPIO interrupt: ESP-IDF code that still uses the driver's service (SDSPI,
    # esp_hosted) lands on hal_gpio.c's table, never on a second service that would take the line (hal_gpio.c).
    list(APPEND DUNEOS_ARCH_LINK_WRAPS ${LL_GPIO_NAMES})
endif()
if(_hal_gpio_probe)
    list(APPEND DUNEOS_KERNEL_SRCS "${CMAKE_CURRENT_LIST_DIR}/hal/hal_gpio_probe.c")
endif()

# HAL-LL-01 comparison builds, never a shipped image, read from the environment of the configure
# and recorded in the cache (as DUNEOS_WIFI_BLOB_TRACE is): DUNEOS_HAL_I2C_BACKEND=idf builds the
# previous esp_driver_i2c backend (hal_i2c_idf.c) instead of hal_i2c.c; DUNEOS_HAL_I2C_PROBE=1 and
# DUNEOS_HAL_PWM_PROBE=1 add the register read-back probes (hal_i2c_probe.c, hal_pwm_probe.c);
# DUNEOS_HAL_ADC_BACKEND=idf builds the previous one-shot driver backend (hal_adc_idf.c).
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
if("$ENV{DUNEOS_HAL_ADC_BACKEND}" STREQUAL "idf")
    set(_hal_adc_idf ON)
else()
    set(_hal_adc_idf OFF)
endif()
set(_hal_cmp "i2c-idf=${_hal_i2c_idf} i2c-probe=${_hal_i2c_probe} pwm-probe=${_hal_pwm_probe} adc-idf=${_hal_adc_idf}")
if(NOT "${_hal_cmp}" STREQUAL "${DUNEOS_HAL_COMPARE_BUILT}")
    message(STATUS "DUNEOS_HAL comparison: ${DUNEOS_HAL_COMPARE_BUILT} -> ${_hal_cmp}")
endif()
set(DUNEOS_HAL_COMPARE_BUILT "${_hal_cmp}" CACHE INTERNAL "HAL comparison options of the last configure")
if(_hal_i2c_idf OR _hal_i2c_probe OR _hal_pwm_probe OR _hal_adc_idf)
    message(WARNING "DUNEOS_HAL: this is a comparison build, not a shipped image")
endif()

# No ESP-IDF driver of a comparison build in the image: the rest of the GPIO library's names are traps.
if(NOT (_hal_gpio_idf OR _hal_periph_idf OR _hal_uart_idf OR _hal_i2c_idf OR _hal_adc_idf))
    list(APPEND DUNEOS_ARCH_LINK_WRAPS ${LL_GPIO_TRAPS})
endif()

if(CONFIG_DUNEOS_DRV_I2C)
    if(_hal_i2c_idf)
        list(APPEND DUNEOS_KERNEL_SRCS "${CMAKE_CURRENT_LIST_DIR}/hal/hal_i2c_idf.c")
    else()
        list(APPEND DUNEOS_KERNEL_SRCS "${CMAKE_CURRENT_LIST_DIR}/hal/hal_i2c.c")
    endif()
    if(_hal_i2c_probe)
        list(APPEND DUNEOS_KERNEL_SRCS "${CMAKE_CURRENT_LIST_DIR}/hal/hal_i2c_probe.c")
        set(_hal_i2c_dir "${CMAKE_CURRENT_LIST_DIR}/hal")
        set_source_files_properties(${_hal_i2c_dir}/hal_i2c.c ${_hal_i2c_dir}/hal_i2c_idf.c ${_hal_i2c_dir}/hal_i2c_probe.c
            PROPERTIES COMPILE_DEFINITIONS HAL_I2C_PROBE_BUILD=1)
    endif()
endif()

if(CONFIG_DUNEOS_DRV_BACKLIGHT)
    list(APPEND DUNEOS_KERNEL_SRCS "${CMAKE_CURRENT_LIST_DIR}/hal/hal_pwm.c")
    if(_hal_pwm_probe)
        list(APPEND DUNEOS_KERNEL_SRCS "${CMAKE_CURRENT_LIST_DIR}/hal/hal_pwm_probe.c")
    endif()
endif()

# OSAL-04: the portable WiFi driver reaches IDF's lwIP start and the raw 802.11
# transmit (with the blob-internal frame-check override that -zmuldefs allows)
# only through these two files.
# NET-CORE-02a: netdev.c and netdev_ioctl.c build under CONFIG_DUNEOS_NET and call these, so an
# Ethernet-only image needs them too.
if(CONFIG_DUNEOS_NET)
    list(APPEND DUNEOS_KERNEL_SRCS "${CMAKE_CURRENT_LIST_DIR}/hal/lwip_start_idf.c"
                                   "${CMAKE_CURRENT_LIST_DIR}/hal/hal_lwip_dhcps.c")  # WIFI-AP-01: ESP-IDF's dhcpserver behind hal_lwip.h
endif()

if(CONFIG_DUNEOS_DRV_WIFI)
    # Tracing build, no shipped profile: DUNEOS_WIFI_BLOB_TRACE=1 in the environment of the
    # configure logs every NVS call and esp_event_post the WiFi stack makes (wifi_blob_trace.c).
    # The environment is re-read on every configure and recorded in the cache, so a
    # build directory that traced earlier says so instead of keeping it silently.
    if(DEFINED ENV{DUNEOS_WIFI_BLOB_TRACE} AND NOT "$ENV{DUNEOS_WIFI_BLOB_TRACE}" STREQUAL "0")
        set(_wifi_blob_trace ON)
    else()
        set(_wifi_blob_trace OFF)
    endif()
    if(NOT "${_wifi_blob_trace}" STREQUAL "${DUNEOS_WIFI_BLOB_TRACE_BUILT}")
        message(STATUS "DUNEOS_WIFI_BLOB_TRACE: ${DUNEOS_WIFI_BLOB_TRACE_BUILT} -> ${_wifi_blob_trace}")
    endif()
    set(DUNEOS_WIFI_BLOB_TRACE_BUILT "${_wifi_blob_trace}" CACHE INTERNAL "WiFi blob tracing of the last configure")
    if(_wifi_blob_trace)
        message(WARNING "DUNEOS_WIFI_BLOB_TRACE: this is a tracing build, not a shipped image")
        list(APPEND DUNEOS_KERNEL_SRCS "${CMAKE_CURRENT_LIST_DIR}/hal/wifi_blob_trace.c")
        list(APPEND DUNEOS_ARCH_LINK_WRAPS esp_event_post nvs_open nvs_close nvs_commit
             nvs_erase_key nvs_erase_all
             nvs_set_i8 nvs_set_u8 nvs_set_i16 nvs_set_u16 nvs_set_i32 nvs_set_u32
             nvs_set_i64 nvs_set_u64 nvs_set_str nvs_set_blob
             nvs_get_i8 nvs_get_u8 nvs_get_i16 nvs_get_u16 nvs_get_i32 nvs_get_u32
             nvs_get_i64 nvs_get_u64 nvs_get_str nvs_get_blob)
    endif()
endif()

# Measurement build, no shipped profile: DUNEOS_WIFI_TIMES=1 in the environment of the configure logs how long an
# association and its cryptography take (wifi_times.c). Recorded in the cache as the ones above.
if(NOT "$ENV{DUNEOS_WIFI_TIMES}" STREQUAL "" AND NOT "$ENV{DUNEOS_WIFI_TIMES}" STREQUAL "0")
    set(_wifi_times ON)
else()
    set(_wifi_times OFF)
endif()
if(NOT "${_wifi_times}" STREQUAL "${DUNEOS_WIFI_TIMES_BUILT}")
    message(STATUS "DUNEOS_WIFI_TIMES: ${DUNEOS_WIFI_TIMES_BUILT} -> ${_wifi_times}")
endif()
set(DUNEOS_WIFI_TIMES_BUILT "${_wifi_times}" CACHE INTERNAL "WiFi timing of the last configure")
if(CONFIG_DUNEOS_DRV_WIFI AND _wifi_times)
    message(WARNING "DUNEOS_WIFI_TIMES: this is a measurement build, not a shipped image")
    list(APPEND DUNEOS_KERNEL_SRCS "${CMAKE_CURRENT_LIST_DIR}/hal/wifi_times.c")
    list(APPEND DUNEOS_ARCH_LINK_WRAPS esp_wifi_connect esp_event_post pbkdf2_sha1 sae_derive_pt sae_prepare_commit
         sae_prepare_commit_pt sae_process_commit sae_check_confirm wpa_auth_sta_associated)
endif()

if(CONFIG_DUNEOS_DRV_RAW80211)
    list(APPEND DUNEOS_KERNEL_SRCS "${CMAKE_CURRENT_LIST_DIR}/hal/hal_raw80211.c")
endif()

if(CONFIG_DUNEOS_HAL_ADC)
    if(_hal_adc_idf)
        list(APPEND DUNEOS_KERNEL_SRCS "${CMAKE_CURRENT_LIST_DIR}/hal/hal_adc_idf.c")
    else()
        list(APPEND DUNEOS_KERNEL_SRCS "${CMAKE_CURRENT_LIST_DIR}/hal/hal_adc.c")
    endif()
endif()

if(CONFIG_DUNEOS_DRV_INPUT_ENCODER)
    list(APPEND DUNEOS_KERNEL_SRCS "${CMAKE_CURRENT_LIST_DIR}/hal/hal_encoder${_hal_periph}.c")
    if(_hal_periph_probe MATCHES "^(1|enc)$")
        list(APPEND DUNEOS_KERNEL_SRCS "${CMAKE_CURRENT_LIST_DIR}/hal/hal_encoder_probe.c")
    endif()
endif()

# ESP-IDF component deps required by the HAL implementations above.
# These are ARCH-SCOPED: a RISC-V arch.cmake would list different deps here.
# The `driver` umbrella was dropped here: every driver/*.h consumer below is
# already covered by a named esp_driver_* component.
list(APPEND DUNEOS_KERNEL_REQUIRES
    xtensa              # kernel/duneos_kernel/src/supervisor.c:55
    esp_hw_support      # hal/hal_logic.c:16 — esp_cpu cycle counter + esp_clk_cpu_freq; hal/hal_sleep.c — esp_sleep.h
    esp_hal_uart        # hal/hal_uart.c:24 (hal/uart_ll.h, hal/uart_periph.h)
    esp_hal_gpio        # hal/hal_gpio.c:34 (hal/gpio_ll.h); hal/hal_sleep.c:18 (hal/rtc_io_ll.h)
    esp_driver_gpio     # hal/ll_idf.h:32 (esp_private/gpio.h)
    esp_hal_i2c         # hal/hal_i2c.c:22 (hal/i2c_periph.h, hal/i2c_ll.h)
    esp_hal_usb         # hal/hal_usb_otg.c:20 (hal/usb_wrap_ll.h)
    esp_hal_gpspi       # hal/hal_spi.c:34 (soc/spi_periph.h), hal/ll_spi_xfer.h:30 (hal/spi_ll.h)
    esp_hal_i2s         # hal/hal_i2s.c:21 (hal/i2s_ll.h, hal/i2s_periph.h)
    esp_hal_dma         # hal/ll_gdma.h:21 (hal/gdma_ll.h)
    esp_partition       # hal/hal_flash_idf.c:8
    spi_flash           # hal/ll_flash.h:20 (esp_private/cache_utils.h, esp_flash.h)
    esp_mm              # hal/ll_flash.h:19 (esp_cache.h); hal/hal_cache.c:11
    esp_hal_ledc        # hal/hal_pwm.c:15 (hal/ledc_ll.h)
    esp_hal_clock       # hal/ll_gates.c:65 (hal/clk_gate_ll.h)
    esp_hal_regi2c      # hal/ll_analog.c:18 (esp_private/regi2c_ctrl.h)
    efuse               # hal/ll_analog.c:250 (esp_efuse_rtc_calib.h)
    esp_hal_timg        # hal/hal_chip_probe.c:20 (hal/timer_ll.h)
    esp_hal_pcnt        # hal/hal_encoder.c:33 (hal/pcnt_periph.h, hal/pcnt_ll.h)
    esp_hal_rmt         # hal/ll_rmt.c:15 (hal/rmt_periph.h, hal/rmt_ll.h)
    esp_hal_ana_conv    # hal/hal_adc.c:13 (hal/adc_ll.h)
    esp_adc             # hal/ll_idf.h:124 (esp_adc/adc_cali.h)
    esp_timer           # hal/hal_time.c:10
    wpa_supplicant      # hal/wifi_blob.c:16 (esp_wpa.h)
)

# The plain ESP32's own MAC (IDF_TARGET is set in the requirements phase, CONFIG_* is not).
if(IDF_TARGET STREQUAL "esp32")
    list(APPEND DUNEOS_KERNEL_REQUIRES esp_hal_emac)  # ../xtensa_esp32/hal/hal_eth.c:27
endif()

# The encoder, the infrared, the strips and the I2S are written on the LL headers; the drivers are only
# the comparison backends.
if(_hal_periph_idf)
    list(APPEND DUNEOS_KERNEL_REQUIRES
        esp_driver_pcnt  # hal/hal_encoder_idf.c:44
        esp_driver_rmt   # hal/hal_ir_idf.c:22
        esp_driver_i2s)  # hal/hal_i2s_idf.c:9
endif()

# hal_uart.c is written on hal/uart_ll.h (esp_hal_uart); the UART driver is only the comparison backend.
if(_hal_uart_idf)
    list(APPEND DUNEOS_KERNEL_REQUIRES esp_driver_uart)  # hal/hal_uart_idf.c:10
endif()

# hal_i2c.c is written on hal/i2c_ll.h (esp_hal_i2c); the I2C driver is only the comparison backend.
if(_hal_i2c_idf)
    list(APPEND DUNEOS_KERNEL_REQUIRES esp_driver_i2c)  # hal/hal_i2c_idf.c:9
endif()
