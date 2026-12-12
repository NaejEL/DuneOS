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
   AND NOT DUNEOS_ARCH STREQUAL "xtensa_esp32s3")
    return()
endif()

# Yield to arch/xtensa_esp32/ for non-IDF dbt builds targeting plain ESP32.
# IDF builds: both arch.cmake files fire and complement each other — no conflict.
if(DUNEOS_ARCH STREQUAL "xtensa_esp32")
    return()
endif()

# HAL source implementations.  Public headers live in duneos_kernel/include/duneos/
# with no ESP-IDF types; ESP-IDF is contained entirely in these .c files.
list(APPEND DUNEOS_KERNEL_SRCS
    "${CMAKE_CURRENT_LIST_DIR}/hal/hal_uart.c"
    "${CMAKE_CURRENT_LIST_DIR}/hal/hal_gpio.c"
    "${CMAKE_CURRENT_LIST_DIR}/hal/hal_time.c"
    "${CMAKE_CURRENT_LIST_DIR}/hal/hal_wifi.c"  # Phase 27 N1 — WiFi control-plane HAL (dead-but-compiled; esp_wifi/esp_event deps already in kernel REQUIRES)
)

# Peripheral HALs are gated on the symbol that already gates their sole consumer.
# The kernel component is registered WHOLE_ARCHIVE, so an unguarded SRCS entry is
# force-linked on every board and drags in the ESP-IDF component it calls together
# with that component's .init_array constructors — esp_adc's adc_hw_calibration()
# busy-waits forever under qemu-xtensa on a board that has no ADC at all.
# Guard SRCS only: CONFIG_* is empty during the ESP-IDF requirements phase, so the
# same guard on DUNEOS_KERNEL_REQUIRES would hide headers from boards that need them.
if(CONFIG_DUNEOS_DRV_LOGIC)
    list(APPEND DUNEOS_KERNEL_SRCS "${CMAKE_CURRENT_LIST_DIR}/hal/hal_logic.c")
endif()

if(CONFIG_DUNEOS_DRV_IR)
    list(APPEND DUNEOS_KERNEL_SRCS "${CMAKE_CURRENT_LIST_DIR}/hal/hal_ir.c")
endif()

if(CONFIG_DUNEOS_DRV_I2C)
    list(APPEND DUNEOS_KERNEL_SRCS "${CMAKE_CURRENT_LIST_DIR}/hal/hal_i2c.c")
endif()

if(CONFIG_DUNEOS_DRV_SPI)
    list(APPEND DUNEOS_KERNEL_SRCS "${CMAKE_CURRENT_LIST_DIR}/hal/hal_spi.c")
endif()

if(CONFIG_DUNEOS_DRV_I2S)
    list(APPEND DUNEOS_KERNEL_SRCS "${CMAKE_CURRENT_LIST_DIR}/hal/hal_i2s.c")
endif()

if(CONFIG_DUNEOS_DRV_BATTERY_ADC_SIMPLE)
    list(APPEND DUNEOS_KERNEL_SRCS "${CMAKE_CURRENT_LIST_DIR}/hal/hal_adc.c")
endif()

if(CONFIG_DUNEOS_DRV_INPUT_ENCODER)
    list(APPEND DUNEOS_KERNEL_SRCS "${CMAKE_CURRENT_LIST_DIR}/hal/hal_encoder.c")
endif()

# ESP-IDF component deps required by the HAL implementations above.
# These are ARCH-SCOPED: a RISC-V arch.cmake would list different deps here.
# Phase 26: esp_driver_spi + esp_driver_sdspi removable once vfs.c SD init
#           migrates from direct SPI to hal_spi/hal_gpio.
# The `driver` umbrella was dropped here: every driver/*.h consumer below is
# already covered by a named esp_driver_* component. esp_netif was a duplicate
# of the unconditional entry in kernel/duneos_kernel/CMakeLists.txt.
list(APPEND DUNEOS_KERNEL_REQUIRES
    xtensa              # kernel/duneos_kernel/src/supervisor.c:55
    esp_hw_support      # hal/hal_logic.c:16 — esp_cpu cycle counter + esp_clk_cpu_freq
    esp_driver_uart     # hal/hal_uart.c:9
    esp_driver_gpio     # hal/hal_gpio.c:9
    esp_driver_i2c      # hal/hal_i2c.c:9
    esp_driver_spi      # hal/hal_spi.c:9
    esp_driver_i2s      # hal/hal_i2s.c:8
    esp_driver_sdspi    # kernel/duneos_kernel/src/vfs.c:263
    esp_driver_pcnt     # hal/hal_encoder.c:22
    esp_driver_rmt      # hal/hal_ir.c:12
    esp_adc             # hal/hal_adc.c:12
    esp_timer           # hal/hal_time.c:10
    esp_eth             # ../xtensa_esp32/hal/hal_eth.c:19 — headers for all Xtensa
)                       # targets; the RMII impl is plain-ESP32 only

# esp_netif used to be an unconditional entry in duneos_kernel/CMakeLists.txt,
# but Phase 27 N3 took it off the WiFi IP path: drv_wifi.c now owns its lwIP
# struct netif directly (ADR 013). The one remaining user is the plain-ESP32
# Ethernet HAL (../xtensa_esp32/hal/hal_eth.c), so esp_netif moves in with the
# other Ethernet-header deps and is gated to that target only — the ESP32-S3
# WiFi boards (cardputer, t-embed) no longer pull it. IDF_TARGET is a build
# property, available in the requirements phase like IDF_TARGET_ARCH above.
if(IDF_TARGET STREQUAL "esp32")
    list(APPEND DUNEOS_KERNEL_REQUIRES esp_netif) # ../xtensa_esp32/hal/hal_eth.c:23
endif()
