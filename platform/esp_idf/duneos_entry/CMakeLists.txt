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
