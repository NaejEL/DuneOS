# The component `esp_libc` of every ESP-IDF image: DuneOS's few hooks under its own build of PicoLibc
# (project_include.cmake), in the place of ESP-IDF's. It has the same name, so ESP-IDF's is not in the build; its public
# headers are read, no line of its code is compiled. What the images do not call is not here: the link says so.
set(IDF_LIBC "$ENV{IDF_PATH}/components/esp_libc")
idf_build_get_property(non_os_build NON_OS_BUILD)
if(non_os_build)
    idf_component_register(INCLUDE_DIRS "${IDF_LIBC}/platform_include")
    return()
endif()

get_filename_component(ROOT "${CMAKE_CURRENT_LIST_DIR}/../../.." ABSOLUTE)

# PicoLibc's CMake build leaves these out; its meson build has them. The second one is empty on a processor whose
# atomics the compiler may use.
set(STREAM_DIR "${DUNEOS_PICOLIBC_SOURCES}/newlib/libc/tinystdio")
set(STREAM_SRCS "${STREAM_DIR}/flockfile_init.c" "${STREAM_DIR}/atomic_load.c")

idf_component_register(
    SRCS
        "abort.c"
        "atomic.c"
        "clock.c"
        "lock.c"
        "system.c"
        ${STREAM_SRCS}
    INCLUDE_DIRS
        "${IDF_LIBC}/platform_include"
    PRIV_INCLUDE_DIRS
        "."
    PRIV_REQUIRES soc spi_flash
    LDFRAGMENTS "linker.lf"
)
# The OSAL's headers. Not among the PRIV_INCLUDE_DIRS: ESP-IDF would ask for a dependency on the kernel, which has one
# on this component.
target_include_directories(${COMPONENT_LIB} PRIVATE
    "${ROOT}/kernel/duneos_kernel/include/duneos/backend/esp_idf"
    "${ROOT}/kernel/duneos_kernel/include")
set_source_files_properties(${STREAM_SRCS} PROPERTIES
    INCLUDE_DIRECTORIES "${STREAM_DIR}"
    COMPILE_OPTIONS "-U_GNU_SOURCE")        # they define their own

target_compile_options(${COMPONENT_LIB} PRIVATE "-Os")
if(CONFIG_STDATOMIC_S32C1I_SPIRAM_WORKAROUND)
    set_source_files_properties("atomic.c" PROPERTIES COMPILE_OPTIONS "-mno-disable-hardware-atomics")
endif()

# The library needs the hooks and the hooks need the library, so each appears on both sides. By its path, not as `c`:
# another library then links the image again.
idf_component_get_property(esp_libc esp_libc COMPONENT_LIB)
target_link_libraries(${COMPONENT_LIB} INTERFACE "${CMAKE_BINARY_DIR}/duneos_libc/libc.a" ${CONFIG_COMPILER_RT_LIB_NAME} "$<TARGET_FILE:${esp_libc}>"
                      "-u esp_libc_start_included" "-u abort" "-u __assert_func" "-u __flockfile_init" "-u __atomic_load_ungetc")

# <sys/socket.h> of lwIP, for whoever asks for this component.
idf_component_optional_requires(PUBLIC lwip)
