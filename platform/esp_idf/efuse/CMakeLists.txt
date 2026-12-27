# ESP-IDF's component `efuse` with its headers, its field tables and its start-up checks, and DuneOS's reads
# (hal_efuse.c) in place of its functions. No function writes an eFuse; a caller of one does not link.
idf_build_get_property(target IDF_TARGET)
idf_build_get_property(non_os_build NON_OS_BUILD)
set(IDF_EFUSE "$ENV{IDF_PATH}/components/efuse")
get_filename_component(ROOT "${CMAKE_CURRENT_LIST_DIR}/../../.." ABSOLUTE)

set(srcs "${ROOT}/arch/xtensa_esp32s3/hal/hal_efuse.c"
         "${IDF_EFUSE}/src/esp_efuse_startup.c"
         "${IDF_EFUSE}/${target}/esp_efuse_table.c")
if(EXISTS "${IDF_EFUSE}/${target}/esp_efuse_rtc_calib.c")
    list(APPEND srcs "${IDF_EFUSE}/${target}/esp_efuse_rtc_calib.c")
endif()

idf_component_register(
    SRCS ${srcs}
    INCLUDE_DIRS "${IDF_EFUSE}/include" "${IDF_EFUSE}/${target}/include"
    PRIV_INCLUDE_DIRS "${IDF_EFUSE}/private_include" "${IDF_EFUSE}/${target}/private_include"
    LDFRAGMENTS "linker.lf"
    PRIV_REQUIRES bootloader_support soc spi_flash esp_system esp_partition esp_app_format esp_hal_security)

foreach(option CONFIG_EFUSE_VIRTUAL CONFIG_SECURE_BOOT CONFIG_SECURE_FLASH_ENC_ENABLED CONFIG_SECURE_DISABLE_ROM_DL_MODE
               CONFIG_SECURE_ENABLE_SECURE_ROM_DL_MODE CONFIG_BOOTLOADER_APP_ANTI_ROLLBACK)
    if(${option})
        message(FATAL_ERROR "${option} needs eFuse writes, which DuneOS does not have (arch/xtensa_esp32s3/hal/hal_efuse.c).")
    endif()
endforeach()

# As in ESP-IDF: nothing refers to esp_efuse_startup.c.
target_link_libraries(${COMPONENT_LIB} INTERFACE "-u esp_efuse_startup_include_func")
