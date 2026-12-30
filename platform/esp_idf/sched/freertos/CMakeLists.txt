# The component `freertos` of the images that run on DuneOS's own scheduler: it takes the place of ESP-IDF's, with the
# same headers, and compiles no line of FreeRTOS's kernel. In the build only when platform/esp_idf/setup.cmake adds
# this directory (dbt flash kernel --sched dsched).
idf_build_get_property(non_os_build NON_OS_BUILD)
if(non_os_build)
    idf_component_register()
    return()
endif()

get_filename_component(ROOT "${CMAKE_CURRENT_LIST_DIR}/../../../.." ABSOLUTE)
set(IDF_RTOS "$ENV{IDF_PATH}/components/freertos")
set(SCHED "${ROOT}/lib/sched")
set(LX7 "${ROOT}/arch/xtensa_lx7/sched")
set(S3 "${ROOT}/arch/xtensa_esp32s3/sched")

idf_component_register(
    SRCS
        "boot_guard.c"
        "boot_guard_s3.c"
        "check.c"
        "chip_start_s3.c"
        "fault_record.c"
        "flash_stop.c"
        "libc.c"
        "rtos_port.c"
        "rtos_port_asm.S"
        "rtos_queue.c"
        "rtos_task.c"
        "start.c"
        "system.c"
        "${ROOT}/kernel/duneos_kernel/src/osal_dsched.c"
        "${SCHED}/dsched.c"
        "${SCHED}/dsched_class.c"
        "${SCHED}/dsched_service.c"
        "${SCHED}/dsched_sync.c"
        "${SCHED}/dsched_timer.c"
        "${LX7}/dsched_port_xtensa.c"
        "${LX7}/dsched_vectors_xtensa.S"
        "${ROOT}/arch/rp2350/sched/dsched_ticket_lock.c"
        "${S3}/dsched_esp32s3.c"
        # ESP-IDF's allocator for the kernel's objects.
        "${IDF_RTOS}/heap_idf.c"
    INCLUDE_DIRS
        "include"
        "${SCHED}/include"
        "${LX7}/include"
        "${S3}/include"
        "${IDF_RTOS}/config/include"
        "${IDF_RTOS}/config/include/freertos"
        "${IDF_RTOS}/config/xtensa/include"
        "${IDF_RTOS}/FreeRTOS-Kernel/include"
        "${IDF_RTOS}/FreeRTOS-Kernel/portable/xtensa/include"
        "${IDF_RTOS}/FreeRTOS-Kernel/portable/xtensa/include/freertos"
        "${IDF_RTOS}/esp_additions/include"
    PRIV_INCLUDE_DIRS
        "${ROOT}/kernel/duneos_kernel/include/duneos/backend/esp_idf_dsched"
        "${ROOT}/kernel/duneos_kernel/include"
        "${SCHED}"
        "${LX7}"
        "${S3}"
        "${ROOT}/arch/xtensa_esp32s3/hal"
        "${IDF_RTOS}/FreeRTOS-Kernel/include/freertos"
        "$ENV{IDF_PATH}/components/esp_system/port/include"
        "$ENV{IDF_PATH}/components/esp_system/port/include/private"
    LDFRAGMENTS "linker.lf"
    PRIV_REQUIRES bootloader_support esp_hal_systimer esp_hal_wdt esp_mm esp_psram esp_timer log spi_flash
)
idf_component_set_property(freertos ORIG_INCLUDE_PATH "${IDF_RTOS}/FreeRTOS-Kernel/include/freertos/")

# Of the two owners of the interrupt lines only ll_intr.c keeps every handler at the level the scheduler masks.
if("$ENV{DUNEOS_HAL_CHIP_BACKEND}" STREQUAL "idf")
    message(FATAL_ERROR "DUNEOS_HAL_CHIP_BACKEND=idf does not combine with --sched dsched")
endif()

target_compile_definitions(${COMPONENT_LIB} PRIVATE DSCHED_XTENSA_CHAIN)
if(CONFIG_DUNEOS_DIAG_OSAL_CONFORMANCE)
    target_compile_definitions(${COMPONENT_LIB} PRIVATE DSCHED_XTENSA_STAMP)      # for osal_wake.c
endif()
# The first C code of the chip: ESP-IDF's cpu_start.c, or DuneOS's own (chip_start_s3.c) with DUNEOS_OWN_CHIP_START=1 in the
# environment of the configure, which dbt gives a build directory of its own. The own start does not run on a real ESP32-S3
# yet, and has no way to tune external RAM.
if("$ENV{DUNEOS_OWN_CHIP_START}" STREQUAL "1")
    if(CONFIG_SPIRAM)
        message(FATAL_ERROR "DUNEOS_OWN_CHIP_START=1 does not combine with external RAM: ESP-IDF's start tunes it")
    endif()
    target_compile_definitions(${COMPONENT_LIB} PRIVATE DUNEOS_OWN_CHIP_START=1)
    target_link_libraries(${COMPONENT_LIB} INTERFACE "-Wl,-e,rtos_chip_start0" "-Wl,--wrap=g_startup_time")
else()
    target_compile_definitions(${COMPONENT_LIB} PRIVATE DUNEOS_OWN_CHIP_START=0)
    target_link_libraries(${COMPONENT_LIB} INTERFACE "-u rtos_start_core")
endif()
# ESP-IDF forces its level 4 handler into every image, and with it the vectors that call FreeRTOS.
function(duneos_drop_idf_level4)
    idf_component_get_property(_lib esp_system COMPONENT_LIB)
    get_property(_links TARGET ${_lib} PROPERTY INTERFACE_LINK_LIBRARIES)
    list(REMOVE_ITEM _links "-u ld_include_highint_hdl")
    set_property(TARGET ${_lib} PROPERTY INTERFACE_LINK_LIBRARIES "${_links}")
endfunction()
cmake_language(DEFER DIRECTORY "${CMAKE_SOURCE_DIR}" CALL duneos_drop_idf_level4)
# DUNEOS_SCHED_TRIAL_FAULT=1, 2 or 3 in the environment of the configure: the image loses its scheduler on purpose, to see
# the chip come back (boot_guard_s3.c). `dbt release` never builds this variant.
if(DEFINED ENV{DUNEOS_SCHED_TRIAL_FAULT})
    message(WARNING "DUNEOS_SCHED_TRIAL_FAULT: this is a probe build")
    target_compile_definitions(${COMPONENT_LIB} PRIVATE DUNEOS_SCHED_TRIAL_FAULT=$ENV{DUNEOS_SCHED_TRIAL_FAULT})
endif()
# DUNEOS_SCHED_TRIAL_REGS, likewise: the image prints the registers its first C code left (chip_state.c).
if(DEFINED ENV{DUNEOS_SCHED_TRIAL_REGS})
    message(WARNING "DUNEOS_SCHED_TRIAL_REGS: this is a probe build")
    target_sources(${COMPONENT_LIB} PRIVATE chip_state.c)
    target_compile_definitions(${COMPONENT_LIB} PRIVATE DUNEOS_SCHED_TRIAL_REGS)
endif()
# For size, whatever the project's setting: most of it sits in internal RAM.
target_compile_options(${COMPONENT_LIB} PRIVATE "-Os")
target_link_libraries(${COMPONENT_LIB} INTERFACE "-u app_main")
foreach(_sym esp_panic_handler panic_print_registers panic_soc_fill_info _invalid_pc_placeholder
             esp_ipc_isr_stall_other_cpu esp_ipc_isr_stall_other_cpu_safe esp_ipc_isr_release_other_cpu
             esp_ipc_isr_stall_pause esp_ipc_isr_stall_resume esp_ipc_isr_stall_abort
             esp_register_freertos_tick_hook esp_register_freertos_tick_hook_for_cpu
             esp_task_wdt_print_triggered_tasks esp_register_shutdown_handler esp_restart
             esp_apb_backup_dma_lock_init
             spi_flash_init_lock spi_flash_disable_interrupts_caches_and_other_cpu
             spi_flash_enable_interrupts_caches_and_other_cpu
             # The last one has no caller left; wrapped, it does not bring ESP-IDF's tasks back in.
             esp_ipc_call_blocking esp_ipc_call esp_ipc_call_nonblocking
             usleep)
    target_link_libraries(${COMPONENT_LIB} INTERFACE "-Wl,--wrap=${_sym}")
endforeach()
