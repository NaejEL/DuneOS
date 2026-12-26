# arch/arm_cortex_m/arch.cmake
#
# The Arm Cortex-M cores (RP2350 first). Selected by DUNEOS_ARCH alone: this architecture's kernel is built by
# dbt from kernel/dsched_kernel.cmake, never by ESP-IDF.
if(NOT DUNEOS_ARCH STREQUAL "arm_cortex_m")
    return()
endif()

list(APPEND DUNEOS_KERNEL_SRCS
    "${DUNEOS_ROOT}/arch/arm_cortex_m/reloc/loader_reloc_arm.c"
    "${DUNEOS_ROOT}/arch/arm_cortex_m/sched/dsched_port_armv8m.c"
    "${DUNEOS_ROOT}/arch/arm_cortex_m/kernel/arm_app_fault.c"
)
list(APPEND DUNEOS_ARCH_PRIV_INCLUDE_DIRS
    "${DUNEOS_ROOT}/arch/arm_cortex_m/reloc"
    "${DUNEOS_ROOT}/arch/arm_cortex_m/sched"
    "${DUNEOS_ROOT}/arch/arm_cortex_m/sched/include"
)
