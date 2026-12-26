# arch/riscv_hazard3/arch.cmake
#
# Self-selecting arch module for the Hazard3 RISC-V cores of the RP2350. As for arch/arm_cortex_m,
# the pico-sdk plugin builds without CMake: this file only keeps the arch/*/arch.cmake discovery uniform.
if(NOT DUNEOS_ARCH STREQUAL "riscv_hazard3")
    return()
endif()
