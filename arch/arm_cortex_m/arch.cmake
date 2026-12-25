# arch/arm_cortex_m/arch.cmake
#
# Self-selecting arch module for the Arm Cortex-M cores (RP2350 first). The pico-sdk plugin
# builds without CMake, so this file only keeps the arch/*/arch.cmake discovery (the CI
# matrix, kernel/duneos_kernel/sources.cmake's file(GLOB)) uniform: it returns at once
# unless a non-IDF plugin selected this architecture, and adds no kernel source.
if(NOT DUNEOS_ARCH STREQUAL "arm_cortex_m")
    return()
endif()
