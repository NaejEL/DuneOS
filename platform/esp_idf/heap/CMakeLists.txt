# The component `heap` of every ESP-IDF image: DuneOS's heap (lib/heap) in the place of ESP-IDF's. It has the same name,
# so ESP-IDF's is not in the build; its public headers are read, no line of its code is compiled. What the images do
# not call is not here: the link says so.
idf_build_get_property(non_os_build NON_OS_BUILD)
if(non_os_build)
    idf_component_register()
    return()
endif()

get_filename_component(ROOT "${CMAKE_CURRENT_LIST_DIR}/../../.." ABSOLUTE)
set(CHIP_TABLES
    "${ROOT}/arch/xtensa_esp32/hal"
    "${ROOT}/arch/xtensa_esp32s3/hal"
    "${ROOT}/arch/riscv32/hal"
)

idf_component_register(
    SRCS
        "heap_caps.c"
        "heap_start.c"
        "${ROOT}/lib/heap/dheap.c"
        "${ROOT}/lib/heap/dheap_plan.c"
        "${ROOT}/lib/heap/dheap_regions.c"
        "${ROOT}/lib/heap/multi_heap_dheap.c"
    INCLUDE_DIRS
        "$ENV{IDF_PATH}/components/heap/include"
    PRIV_INCLUDE_DIRS
        "${ROOT}/lib/heap/include"
        "${ROOT}/lib/heap"
        ${CHIP_TABLES}
    PRIV_REQUIRES soc
    # init_heap() of heap_start.c is found by the linker script, not by a call: without this the file is left out and
    # the image has no memory to give.
    WHOLE_ARCHIVE
)

# duneos/heap_map.h. Not among the PRIV_INCLUDE_DIRS: ESP-IDF would ask for a dependency on the kernel, which has one on
# this component.
target_include_directories(${COMPONENT_LIB} PRIVATE "${ROOT}/kernel/duneos_kernel/include")

# For size, whatever the project's setting: an allocation that finds the instruction cache cold costs one read of
# the flash per line of code.
target_compile_options(${COMPONENT_LIB} PRIVATE "-Os")
if(CONFIG_DUNEOS_HEAP_DEBUG)
    target_compile_definitions(${COMPONENT_LIB} PRIVATE DHEAP_DEBUG)
endif()
if(CONFIG_SOC_CPU_CORES_NUM EQUAL 1)
    target_compile_definitions(${COMPONENT_LIB} PRIVATE DHEAP_ONE_CORE)
endif()
