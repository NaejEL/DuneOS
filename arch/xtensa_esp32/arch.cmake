# arch/xtensa_esp32/arch.cmake
#
# Self-selecting arch module for plain ESP32 (Xtensa LX6) / ESP-IDF.
# Adds ESP32-specific HAL implementations not shared with ESP32-S3.
#
# Standard HAL files (uart/gpio/i2c/spi/adc/time/encoder) and their REQUIRES
# live only in xtensa_esp32s3/arch.cmake, which also serves DUNEOS_ARCH=xtensa_esp32
# and fires for all Xtensa IDF builds via CONFIG_IDF_TARGET_ARCH_XTENSA /
# IDF_TARGET_ARCH.
#
# Guard: CONFIG_IDF_TARGET_ESP32 (normal build phase) or DUNEOS_ARCH (dbt / Phase 28+).
# NOTE: CONFIG_IDF_TARGET_ESP32 is not available in the requirements phase;
# xtensa_esp32s3/arch.cmake adds esp_eth for all Xtensa targets and, for
# IDF_TARGET esp32, esp_netif, so the Ethernet headers are present at
# configure time.

if(NOT CONFIG_IDF_TARGET_ESP32
   AND NOT DUNEOS_ARCH STREQUAL "xtensa_esp32")
    return()
endif()

# ----- ESP32-specific: RMII Ethernet HAL -----
# Only compiled when the Ethernet driver is enabled. The plain ESP32 has an
# integrated RMII MAC; ESP32-S3 does not (SPI Ethernet, future separate impl).
if(CONFIG_DUNEOS_DRV_ETH)
    list(APPEND DUNEOS_KERNEL_SRCS
        "${CMAKE_CURRENT_LIST_DIR}/hal/hal_eth.c"
        "${CMAKE_CURRENT_LIST_DIR}/hal/hal_phy.c"
    )
endif()

# The exec pool's IRAM-only range, reserved from the heap (duneos/hal_exec_ram.h).
list(APPEND DUNEOS_KERNEL_SRCS "${CMAKE_CURRENT_LIST_DIR}/hal/hal_exec_ram.c")
list(APPEND DUNEOS_KERNEL_REQUIRES heap)  # hal/hal_exec_ram.c:6 — heap_memory_layout.h

# Unguarded on purpose, to keep the no-CONFIG-guard-on-REQUIRES rule one rule
# with no exception worth arguing about. It costs nothing: idf_component.yml
# publishes all four only for target esp32, which is also the only target that
# gets past the guard at the head of this file.
list(APPEND DUNEOS_KERNEL_REQUIRES
    espressif__lan87xx   # hal/hal_phy.c:13
    espressif__ksz80xx   # hal/hal_phy.c:14
    espressif__rtl8201   # hal/hal_phy.c:15
    espressif__ip101     # hal/hal_phy.c:16
)
