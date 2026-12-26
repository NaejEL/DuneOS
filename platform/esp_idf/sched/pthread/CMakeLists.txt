# POSIX threads and semaphores of the images on DuneOS's own scheduler: kernel/duneos_posix, as on the RP2350, in the
# place of ESP-IDF's component. The types are the toolchain's, which are the same.
idf_build_get_property(non_os_build NON_OS_BUILD)
if(non_os_build)
    idf_component_register()
    return()
endif()

get_filename_component(ROOT "${CMAKE_CURRENT_LIST_DIR}/../../../.." ABSOLUTE)
idf_component_register(
    SRCS
        "posix_time.c"
        "${ROOT}/kernel/duneos_posix/src/pthread.c"
        "${ROOT}/kernel/duneos_posix/src/semaphore.c"
    PRIV_INCLUDE_DIRS
        "${ROOT}/kernel/duneos_kernel/include/duneos/backend/esp_idf_dsched"
        "${ROOT}/kernel/duneos_kernel/include"
        "${ROOT}/kernel/duneos_posix/src"
    PRIV_REQUIRES freertos
    # The constructor of pthread.c gives the scheduler the end of each task, and nothing names it.
    WHOLE_ARCHIVE
)
idf_build_set_property(COMPILE_DEFINITIONS "_POSIX_READER_WRITER_LOCKS" APPEND)
