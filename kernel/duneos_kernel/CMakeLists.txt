# During the ESP-IDF requirements phase the top-level CMakeLists' variables
# are not in scope, so DUNEOS_BOARD set at the project level is invisible
# here. Read .duneos_board directly — same source of truth in both phases.
if(NOT DEFINED DUNEOS_BOARD)
    if(EXISTS "${CMAKE_CURRENT_LIST_DIR}/../../.duneos_board")
        file(READ "${CMAKE_CURRENT_LIST_DIR}/../../.duneos_board" DUNEOS_BOARD)
        string(STRIP "${DUNEOS_BOARD}" DUNEOS_BOARD)
    else()
        set(DUNEOS_BOARD "esp32s3-devkitc")
    endif()
endif()

# CMAKE_SOURCE_DIR is unreliable during the requirements phase — it may point
# to the build directory. Navigate from the component's own directory instead.
set(DUNEOS_BOARD_CONFIG_DIR "${CMAKE_CURRENT_LIST_DIR}/../../boards/${DUNEOS_BOARD}")
set(DUNEOS_ROOT             "${CMAKE_CURRENT_LIST_DIR}/../..")

if(NOT EXISTS "${DUNEOS_BOARD_CONFIG_DIR}/board_config.h")
    message(FATAL_ERROR
        "No board_config.h found for board '${DUNEOS_BOARD}'.\n"
        "Expected: ${DUNEOS_BOARD_CONFIG_DIR}/board_config.h\n"
        "Run: python tools/duneos-bspgen.py boards/${DUNEOS_BOARD}.yaml\n"
        "Or create it manually from an existing board template."
    )
endif()

# --- REQUIRES ---------------------------------------------------------------
# Grouped by removal phase to make the ESP-IDF decoupling roadmap visible.
#
# NOTE: CONFIG_DUNEOS_DRV_* Kconfig values are NOT available during the
# component-graph resolution phase in ESP-IDF.  SRCS are conditional on them,
# but REQUIRES entries for most platform deps must stay unconditional.
# Exception: CONFIG_IDF_TARGET_ARCH_* IS available (derived from IDF_TARGET
# before CMake runs), so arch-specific HAL deps can be gated on it.

# ── Phase 27 (OSAL): replace with duneos_osal.h + freertos_osal.c ──────────
# supervisor.c, task.c, symbols.c, klog.c, api.c, drv_input.c, input backends,
# drv_fb_st7789.c
# esp_ringbuf was here for a klog ring buffer that no longer exists: the tree
# has no Ringbuffer call left.
set(DUNEOS_KERNEL_REQUIRES
    freertos            # src/klog.c:23
    pthread             # src/api.c:22
    esp_system          # src/api.c:29 — esp_restart, esp_get_free_heap_size → hal_sys.h (Phase 27)
    esp_libc            # src/klog.c:79 (vsnprintf)
)

# ── Phase 27 N3 (ADR 013): the WiFi path owns its lwIP interface ───────────
# drv_wifi.c brings lwIP up through hal_lwip_start and wifi_netif.c registers the STA
# struct netif itself, so esp_netif is off the WiFi path and `lwip` is a direct
# dependency (its headers used to resolve through esp_netif). Nothing
# of DuneOS includes esp_netif.
# arch/xtensa_esp32s3/hal/hal_wifi.c, lwip_start_idf.c, hal_raw80211.c, wifi_netif.c
list(APPEND DUNEOS_KERNEL_REQUIRES
    nvs_flash           # arch/xtensa_esp32s3/hal/hal_wifi.c:17
    esp_wifi            # arch/xtensa_esp32s3/hal/hal_wifi.c:14
    esp_event           # arch/xtensa_esp32s3/hal/wifi_blob.c:11
    lwip                # src/drivers/net/wifi_netif.c:22
)


# ── MEASURE-01 measurement build only (specs/SPEC-measure-01.md) ───────────
# The environment is visible in the requirements phase, a
# CONFIG_* symbol is not. Absent, the default build does not even see these components.
if(NOT "$ENV{DUNEOS_MEASURE}" STREQUAL "" AND NOT "$ENV{DUNEOS_MEASURE}" STREQUAL "0")
    list(APPEND DUNEOS_KERNEL_REQUIRES
        esp_driver_gptimer  # src/diag/measure.c:37
    )
endif()
if(NOT "$ENV{DUNEOS_CPU_TRIAL}" STREQUAL "" AND NOT "$ENV{DUNEOS_CPU_TRIAL}" STREQUAL "0")
    list(APPEND DUNEOS_KERNEL_REQUIRES esp_pm) # src/diag/cpu_trial.c:7
endif()

# The SDK-neutral source list (ADR 065). It comes after the REQUIRES above because
# the arch modules it includes append to DUNEOS_KERNEL_REQUIRES.
include("${CMAKE_CURRENT_LIST_DIR}/sources.cmake")
list(APPEND DUNEOS_KERNEL_SRCS "src/osal_esp_idf.c")

# The conformance image times a wake between two cores (src/diag/osal_wake.c), on either scheduler.
set(_wake OFF)
if(CONFIG_DUNEOS_DIAG_OSAL_CONFORMANCE AND CONFIG_IDF_TARGET_ARCH_XTENSA AND NOT CONFIG_FREERTOS_UNICORE)
    set(_wake ON)
    if(NOT "$ENV{DUNEOS_SCHED}" STREQUAL "dsched")
        list(APPEND DUNEOS_KERNEL_SRCS "src/diag/osal_wake_freertos.S")
    endif()
endif()

# DuneOS's own scheduler (dbt flash kernel --sched dsched): the `freertos` component of
# platform/esp_idf/sched compiles osal_dsched.c with the scheduler core.
set(_osal_backend "esp_idf")
if("$ENV{DUNEOS_SCHED}" STREQUAL "dsched")
    set(_osal_backend "esp_idf_dsched")
    list(REMOVE_ITEM DUNEOS_KERNEL_SRCS "src/osal_freertos.c" "src/osal_freertos_esp.c")
endif()
if(CONFIG_DUNEOS_DRV_USB_CDC)
    # MAIN-FIX-02: the pure CDC TX policy (host-testable), beside drv_usb_cdc.c.
    list(APPEND DUNEOS_KERNEL_SRCS "src/drivers/usb/cdc_tx.c")
endif()

# TinyUSB's device stack, from the submodule, on DuneOS's OS layer (src/drivers/usb/tusb). Its
# controller driver is compiled by arch/xtensa_esp32s3/hal/hal_usb_dwc2.c.
if(CONFIG_DUNEOS_DRV_USB_MSC OR CONFIG_DUNEOS_DRV_USB_MTP OR CONFIG_DUNEOS_DRV_USB_CDC)
    set(_tinyusb "${DUNEOS_ROOT}/third_party/tinyusb/src")
    if(NOT EXISTS "${_tinyusb}/tusb.h")
        message(FATAL_ERROR "third_party/tinyusb is not checked out (git submodule update --init).")
    endif()
    list(APPEND DUNEOS_KERNEL_SRCS "src/drivers/usb/tusb/tusb_osal.c"
                                   "${_tinyusb}/tusb.c"
                                   "${_tinyusb}/common/tusb_fifo.c"
                                   "${_tinyusb}/device/usbd.c"
                                   "${_tinyusb}/device/usbd_control.c")
    if(CONFIG_DUNEOS_DRV_USB_CDC)
        list(APPEND DUNEOS_KERNEL_SRCS "${_tinyusb}/class/cdc/cdc_device.c")
    endif()
    if(CONFIG_DUNEOS_DRV_USB_MSC)
        list(APPEND DUNEOS_KERNEL_SRCS "${_tinyusb}/class/msc/msc_device.c")
    endif()
    list(APPEND DUNEOS_ARCH_PRIV_INCLUDE_DIRS "src/drivers/usb/tusb" "${_tinyusb}")
endif()
# What the SD card and the panel's bus deliver, in klog at boot, never a shipped image:
# DUNEOS_IO_BENCH=1 in the environment of the configure (src/diag/io_bench.c).
if(DEFINED ENV{DUNEOS_IO_BENCH} AND NOT "$ENV{DUNEOS_IO_BENCH}" STREQUAL "0")
    set(_io_bench ON)
    list(APPEND DUNEOS_KERNEL_SRCS "src/diag/io_bench.c")
else()
    set(_io_bench OFF)
endif()
set(DUNEOS_IO_BENCH_BUILT "${_io_bench}" CACHE INTERNAL "I/O bench of the last configure")

# ---------------------------------------------------------------------------
# First-boot provisioning blobs (optional).
# Place pre-built .dap files under firmware/blobs/ to embed them in the
# firmware image.  At first boot, vfs.c copies any missing blob to /bin/.
# ---------------------------------------------------------------------------

file(GLOB DUNEOS_FIRMWARE_BLOBS ${_DUNEOS_GLOB_DEPENDS} "${CMAKE_SOURCE_DIR}/firmware/blobs/*.dap")

# Always generate blobs_gen.c; table is empty when no blobs are present.
set(BLOBS_GEN_C "${CMAKE_CURRENT_BINARY_DIR}/blobs_gen.c")
set(_BLOBS_EXTERN "")
set(_BLOBS_ENTRIES "")
foreach(BLOB_PATH ${DUNEOS_FIRMWARE_BLOBS})
    get_filename_component(BLOB_FNAME "${BLOB_PATH}" NAME)
    string(MAKE_C_IDENTIFIER "${BLOB_FNAME}" BLOB_SYM)
    string(APPEND _BLOBS_EXTERN
        "extern const uint8_t _binary_${BLOB_SYM}_start[];\n"
        "extern const uint8_t _binary_${BLOB_SYM}_end[];\n")
    string(APPEND _BLOBS_ENTRIES
        "    { \"${BLOB_FNAME}\", _binary_${BLOB_SYM}_start, (size_t)(_binary_${BLOB_SYM}_end - _binary_${BLOB_SYM}_start) },\n")
endforeach()
file(WRITE "${BLOBS_GEN_C}"
    "#include \"duneos/vfs.h\"\n\n"
    "${_BLOBS_EXTERN}\n"
    "const duneos_blob_entry_t g_duneos_blobs[] = {\n"
    "${_BLOBS_ENTRIES}"
    "};\n"
    "const int g_duneos_blob_count = (int)(sizeof(g_duneos_blobs) / sizeof(g_duneos_blobs[0]));\n"
)
list(APPEND DUNEOS_KERNEL_SRCS "${BLOBS_GEN_C}")

# ---------------------------------------------------------------------------

idf_component_register(
    SRCS
        ${DUNEOS_KERNEL_SRCS}
    INCLUDE_DIRS
        # First: it shadows include/duneos/osal_backend.h with the FreeRTOS one (osal.h is
        # hermetic and takes its backend header from the include path).
        "include/duneos/backend/${_osal_backend}"
        "include"
        "${DUNEOS_BOARD_CONFIG_DIR}"
    PRIV_INCLUDE_DIRS
        # Private headers shared between driver files (e.g. i2c_bus.h, drv_usb_cdc_priv.h).
        "src/drivers"
        "src/drivers/usb"
        "${DUNEOS_ROOT}/lib/st7789/include"
        "${DUNEOS_ROOT}/third_party/littlefs"
        "${DUNEOS_ROOT}/third_party/fatfs"
        "src/vfs/fat"
        # Include directories an arch module needs (arch/*/arch.cmake appends to it).
        ${DUNEOS_ARCH_PRIV_INCLUDE_DIRS}
    REQUIRES
        ${DUNEOS_KERNEL_REQUIRES}
    EMBED_FILES
        ${DUNEOS_FIRMWARE_BLOBS}
    # Phase 24.9: WHOLE_ARCHIVE forces every kernel .o to be linked,
    # even ones whose only contribution is a GCC constructor from
    # DUNEOS_DRIVER_REGISTER. Without this, drivers whose register
    # function isn't externally referenced (because vfs_dev.c no longer
    # imports them by name) would be skipped from the static archive.
    WHOLE_ARCHIVE
)

# The LittleFS core logs through printf unless told not to; vfs_lfs.c reports the
# error a mount returns, which is what the old component's ESP_LOG lines gave.
target_compile_definitions(${COMPONENT_LIB} PRIVATE LFS_NO_DEBUG LFS_NO_WARN LFS_NO_ERROR)

if(_wake)
    if("$ENV{DUNEOS_SCHED}" STREQUAL "dsched")
        set_property(SOURCE src/diag/osal_wake.c APPEND PROPERTY COMPILE_DEFINITIONS DUNEOS_OSAL_WAKE_DSCHED)
        set(_points dsched_port_ipi dsched_on_ipi dsched_switch)
    else()
        set(_points esp_crosscore_int_send_yield _frxt_setup_switch _frxt_int_enter vTaskSwitchContext)
    endif()
    foreach(_sym ${_points})
        target_link_libraries(${COMPONENT_LIB} INTERFACE "-Wl,--wrap=${_sym}")
    endforeach()
endif()

# SD lost-write probe, never a shipped image: DUNEOS_SD_PROBE=1 in the environment of the configure
# makes the first CMD25 after boot fail before it reaches the card (tests/board/sd-lost-write.yaml).
# Re-read on every configure and recorded in the cache, as DUNEOS_WIFI_BLOB_TRACE is; `dbt release`
# refuses a build directory that carries it.
if(DEFINED ENV{DUNEOS_SD_PROBE} AND NOT "$ENV{DUNEOS_SD_PROBE}" STREQUAL "0")
    set(_sd_probe ON)
else()
    set(_sd_probe OFF)
endif()
set(DUNEOS_SD_PROBE_BUILT "${_sd_probe}" CACHE INTERNAL "SD lost-write probe of the last configure")
if(_sd_probe)
    message(WARNING "DUNEOS_SD_PROBE: this is a probe build, not a shipped image")
    target_compile_definitions(${COMPONENT_LIB} PRIVATE SDPROBE_FAIL_CMD25=1)
endif()

# A kernel that never writes to the card, never a shipped image: DUNEOS_SD_READ_ONLY=1 in the
# environment of the configure. For the first run of a new card driver on a card that matters.
if(DEFINED ENV{DUNEOS_SD_READ_ONLY} AND NOT "$ENV{DUNEOS_SD_READ_ONLY}" STREQUAL "0")
    set(_sd_read_only ON)
else()
    set(_sd_read_only OFF)
endif()
if(NOT "${_sd_read_only}" STREQUAL "${DUNEOS_SD_READ_ONLY_BUILT}")
    message(STATUS "DUNEOS_SD_READ_ONLY: ${DUNEOS_SD_READ_ONLY_BUILT} -> ${_sd_read_only}")
endif()
set(DUNEOS_SD_READ_ONLY_BUILT "${_sd_read_only}" CACHE INTERNAL "Read-only SD card of the last configure")
if(_sd_read_only)
    message(WARNING "DUNEOS_SD_READ_ONLY: this kernel never writes to the SD card, not a shipped image")
    target_compile_definitions(${COMPONENT_LIB} PRIVATE SDSLOT_READ_ONLY=1)
endif()

if(NOT DUNEOS_SDMMC_DRIVER STREQUAL "idf")
    target_compile_definitions(${COMPONENT_LIB} PRIVATE SDSLOT_NATIVE=1)
    if(DUNEOS_SDMMC_DRIVER STREQUAL "ll-companion")
        target_compile_definitions(${COMPONENT_LIB} PRIVATE SDSLOT_UNTOUCHED=1)
    endif()
endif()

if(_io_bench)
    message(WARNING "DUNEOS_IO_BENCH: this is a bench build, not a shipped image")
    target_compile_definitions(${COMPONENT_LIB} PRIVATE IO_BENCH=1)
endif()

if(DUNEOS_NET_COUNTERS)
    target_compile_definitions(${COMPONENT_LIB} PRIVATE NETMEM_LWIPSTATS=1)
endif()

if(DUNEOS_NET_BRINGUP_PROBE)
    target_compile_definitions(${COMPONENT_LIB} PRIVATE NETMEM_BRINGUP_PROBE=1)
endif()

# Every libc file call reaches duneos_vfs (ADR 062): vfs/vfs_posix.c. The C library's own
# answers are weak ones that refuse, and lwIP's are for a system without files. INTERFACE:
# the references that need redirecting sit in esp_libc and the other components, which only
# the final link sees.
foreach(_sym _open_r _close_r _read_r _write_r _lseek_r _fstat_r _fcntl_r _stat_r
             _unlink_r _rename_r mkdir rmdir opendir readdir closedir ioctl fsync
             select poll)
    target_link_libraries(${COMPONENT_LIB} INTERFACE "-Wl,--wrap=${_sym}")
endforeach()
unset(_sym)

# Link-time substitutions an arch module asks for (arch/*/arch.cmake appends to
# DUNEOS_ARCH_LINK_WRAPS), each defined as __wrap_<name> by that arch's sources.
foreach(_sym ${DUNEOS_ARCH_LINK_WRAPS})
    target_link_libraries(${COMPONENT_LIB} INTERFACE "-Wl,--wrap=${_sym}")
endforeach()
unset(_sym)

# lwIP's report of the bytes read goes through drivers/net/lwip_window.c, which saves most of them.
if(CONFIG_DUNEOS_NET)
    foreach(_sym netconn_tcp_recvd netconn_shutdown netconn_prepare_delete)
        target_link_libraries(${COMPONENT_LIB} INTERFACE "-Wl,--wrap=${_sym}")
    endforeach()
    unset(_sym)
endif()

# C10 (ADR 050): ESP-IDF's two-core xTaskPriorityInherit() donates a waiter's priority to a
# mutex holder without asking the holder's core to switch; osal_freertos_esp.c wraps it to ask.
if(CONFIG_FREERTOS_NUMBER_OF_CORES GREATER 1 AND _osal_backend STREQUAL "esp_idf")
    target_link_libraries(${COMPONENT_LIB} INTERFACE "-Wl,--wrap=xTaskPriorityInherit")
endif()

# ieee80211_raw_frame_sanity_check in hal_raw80211.c shadows the symbol from
# the closed-source WiFi library — requires muldefs to resolve the conflict.
if(CONFIG_DUNEOS_DRV_RAW80211)
    target_link_libraries(${COMPONENT_LIB} INTERFACE "-Wl,-zmuldefs")
endif()

# MEASURE-01: the measurement kernel times each flash write, erase and stop window by wrapping
# the ESP-IDF calls (src/diag/measure.c defines the __wrap_ functions). Present only when the
# symbol is set, so the other kernels link the real calls untouched.
if(CONFIG_DUNEOS_DIAG_MEASURE)
    foreach(_sym spi_flash_disable_interrupts_caches_and_other_cpu
                 spi_flash_enable_interrupts_caches_and_other_cpu
                 esp_flash_write esp_flash_erase_region esp_flash_erase_chip)
        target_link_libraries(${COMPONENT_LIB} INTERFACE "-Wl,--wrap=${_sym}")
    endforeach()
    unset(_sym)
endif()

# hal_flash.c answers ESP-IDF's writers of the main flash (NVS through esp_partition), hal_cache.c its drivers
# (arch/xtensa_esp32s3/arch.cmake, which leaves _hal_flash_idf unset on the chips that keep ESP-IDF's).
if(DEFINED _hal_flash_idf AND NOT _hal_flash_idf)
    target_include_directories(${COMPONENT_LIB} PRIVATE "${DUNEOS_ROOT}/lib/norflash/include")
    set(_flash_wraps esp_flash_read esp_flash_write esp_flash_erase_region)
    if(IDF_TARGET STREQUAL "esp32s3")
        list(APPEND _flash_wraps esp_cache_msync)
    endif()
    foreach(_sym ${_flash_wraps})
        target_link_libraries(${COMPONENT_LIB} INTERFACE "-Wl,--wrap=${_sym}")
    endforeach()
    unset(_sym)
    unset(_flash_wraps)

    # DUNEOS_FLASH_READ_ONLY=1 builds a kernel that never writes to its flash: the first runs of a board compare
    # every partition with ESP-IDF's driver, =scratch also writes one blank sector. Read on every configure and
    # recorded in the cache, as the backends of arch.cmake are.
    if(DEFINED ENV{DUNEOS_FLASH_READ_ONLY} AND NOT "$ENV{DUNEOS_FLASH_READ_ONLY}" STREQUAL "0")
        set(_flash_read_only "$ENV{DUNEOS_FLASH_READ_ONLY}")
    else()
        set(_flash_read_only OFF)
    endif()
    if(NOT "${_flash_read_only}" STREQUAL "${DUNEOS_FLASH_READ_ONLY_BUILT}")
        message(STATUS "DUNEOS_FLASH_READ_ONLY: ${DUNEOS_FLASH_READ_ONLY_BUILT} -> ${_flash_read_only}")
    endif()
    set(DUNEOS_FLASH_READ_ONLY_BUILT "${_flash_read_only}" CACHE INTERNAL "Read-only flash build of the last configure")

    # ESP-IDF's own flash driver is started in a read-only build, to compare, and with
    # DUNEOS_HAL_FLASH_BACKEND=both, idle beside ours: neither is a shipped image.
    if(NOT _flash_read_only AND NOT "$ENV{DUNEOS_HAL_FLASH_BACKEND}" STREQUAL "both")
        foreach(_sym esp_flash_init_main memspi_host_init_pointers spi_flash_chip_list_check
                     esp_flash_app_enable_os_functions esp_flash_app_init_os_functions)
            target_link_libraries(${COMPONENT_LIB} INTERFACE "-Wl,--wrap=${_sym}")
        endforeach()
        unset(_sym)
        # ESP-IDF's esp_partition maps the table through its own spi_flash_mmap.
        target_compile_definitions(${COMPONENT_LIB} PRIVATE FLASH_IDF_PARTITIONS=1)
    endif()
    if(_flash_read_only)
        message(WARNING "DUNEOS_FLASH_READ_ONLY: this kernel never writes to its flash, not a shipped image")
        target_compile_definitions(${COMPONENT_LIB} PRIVATE FLASH_READ_ONLY=1 FLASH_COMPARE_IDF=1)
        if(_flash_read_only STREQUAL "scratch")
            target_compile_definitions(${COMPONENT_LIB} PRIVATE FLASH_SCRATCH=1)
        endif()
    endif()
endif()
