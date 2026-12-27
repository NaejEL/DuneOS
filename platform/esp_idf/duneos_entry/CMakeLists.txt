get_filename_component(DUNEOS_ROOT "${CMAKE_CURRENT_LIST_DIR}/../../.." ABSOLUTE)

# The entry point of the ESP-IDF build (ADR 065): app_main, the platform hooks and the
# console passthrough, plus the SDK-neutral boot core (kernel/duneos_boot), compiled in
# place the way lib/elf is.
#
# WHOLE_ARCHIVE: the kernel's VFS calls duneos_platform_console_backend() from an archive
# that is linked before this one, and ESP-IDF links no group — every object here has to
# be in the image rather than pulled in by a reference.
idf_component_register(
    SRCS "entry.c"
         "platform.c"
         "vfs_esp.c"
         "console_log.c"
         "jtag_port.c"
         "${DUNEOS_ROOT}/kernel/duneos_boot/duneos_boot.c"
    PRIV_INCLUDE_DIRS "${DUNEOS_ROOT}/kernel/duneos_boot/include"
    REQUIRES
        duneos_kernel                # kernel/duneos_boot/duneos_boot.c:22
        duneos_loader                # kernel/duneos_boot/duneos_boot.c:24
        esp_driver_usb_serial_jtag   # platform.c:15
    WHOLE_ARCHIVE
)

# A TCP socket reads writable as soon as one byte of its send buffer is free. lwIP's default
# (opt.h) is TCP_SNDLOWAT = TCP_SND_BUF - 1, which with the 2880 B send buffer means "empty":
# a sender of small blocks then waits for the peer's delayed ACK every round (ADR 013, options
# record). ESP-IDF has no Kconfig for it; opt.h honours a definition, and a compile definition
# on the lwIP component is the documented way to give one.
# duneos_kernel requires lwip, so its target exists by the time this file is read.
idf_component_get_property(duneos_lwip_lib lwip COMPONENT_LIB)
if(NOT duneos_lwip_lib)
    message(FATAL_ERROR "duneos_entry: the lwip component is not part of this build")
endif()
target_compile_definitions(${duneos_lwip_lib} PRIVATE TCP_SNDLOWAT=0)

# lwIP tells drivers/net/lwip_window.c of each segment through its hook.
target_compile_definitions(${duneos_lwip_lib} PRIVATE "ESP_IDF_LWIP_HOOK_FILENAME=\"duneos/lwip_window.h\"")

# lwIP's operating system layer is DuneOS's (drivers/net/lwip_sys_arch.c over duneos/osal.h), not
# ESP-IDF's, which calls FreeRTOS: its source leaves the library, and the directory of our
# arch/sys_arch.h comes first for lwIP and for all that includes it.
get_target_property(_lwip_srcs ${duneos_lwip_lib} SOURCES)
set(_lwip_kept ${_lwip_srcs})
list(FILTER _lwip_kept EXCLUDE REGEX "port/freertos/sys_arch\\.c$")
if(_lwip_kept STREQUAL _lwip_srcs)
    message(FATAL_ERROR "duneos_entry: port/freertos/sys_arch.c is not in the lwip component any more")
endif()
set_property(TARGET ${duneos_lwip_lib} PROPERTY SOURCES ${_lwip_kept})
idf_component_get_property(_kernel_lib duneos_kernel COMPONENT_LIB)
target_include_directories(${duneos_lwip_lib} BEFORE PUBLIC
    "${DUNEOS_ROOT}/kernel/duneos_kernel/include/duneos/backend/lwip"
    $<TARGET_PROPERTY:${_kernel_lib},INTERFACE_INCLUDE_DIRECTORIES>)
