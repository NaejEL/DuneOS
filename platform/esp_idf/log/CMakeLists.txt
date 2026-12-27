# The component `log` of the ESP-IDF build: it takes the place of ESP-IDF's, with the same headers and options, and
# compiles none of its code but the hex dump. The bootloader is a project of its own and keeps ESP-IDF's.
idf_build_get_property(non_os_build NON_OS_BUILD)
set(IDF_LOG "$ENV{IDF_PATH}/components/log")
if(non_os_build)
    idf_component_register(INCLUDE_DIRS "${IDF_LOG}/include")
    return()
endif()

get_filename_component(ROOT "${CMAKE_CURRENT_LIST_DIR}/../../.." ABSOLUTE)
idf_component_register(
    SRCS "idf_log.c" "log_line.c" "${IDF_LOG}/src/buffer/log_buffers.c" "${IDF_LOG}/src/util.c"
    INCLUDE_DIRS "${IDF_LOG}/include"
    PRIV_INCLUDE_DIRS
        "${IDF_LOG}/include/esp_private"
        "${ROOT}/kernel/duneos_kernel/include/duneos/backend/esp_idf"
        "${ROOT}/kernel/duneos_kernel/include"
    PRIV_REQUIRES hal soc esp_hw_support esp_system esp_timer esp_rom
)
target_link_libraries(${COMPONENT_LIB} INTERFACE "-u duneos_log_include")
