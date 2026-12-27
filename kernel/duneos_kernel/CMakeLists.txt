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

# ── Phase 26 (VFS natif): replace esp_vfs with duneos_vfs ──────────────────
# LittleFS is third_party/littlefs, compiled in place (S4); FatFS is the IDF
# component's core with no vfs_fat.c. `vfs` stays for the console passthrough.
list(APPEND DUNEOS_KERNEL_REQUIRES
    fatfs                # src/vfs/vfs_fat.c:21
    vfs                  # platform/esp_idf/duneos_entry/vfs_esp.c:13 — the console devices
)

# ── Phase 27 N3 (ADR 013): the WiFi path owns its lwIP interface ───────────
# drv_wifi.c brings lwIP up through hal_lwip_start and wifi_netif.c registers the STA
# struct netif itself, so esp_netif is off the WiFi path and `lwip` is a direct
# dependency (its headers used to resolve through esp_netif). The plain-ESP32
# Ethernet HAL still uses esp_netif: arch/xtensa_esp32s3/arch.cmake adds it there.
# arch/xtensa_esp32s3/hal/hal_wifi.c, lwip_start_idf.c, hal_raw80211.c, wifi_netif.c
list(APPEND DUNEOS_KERNEL_REQUIRES
    nvs_flash           # arch/xtensa_esp32s3/hal/hal_wifi.c:17
    esp_wifi            # arch/xtensa_esp32s3/hal/hal_wifi.c:14
    esp_event           # arch/xtensa_esp32s3/hal/wifi_blob.c:11
    lwip                # src/drivers/net/wifi_netif.c:22
)

# ── WiFi through a companion chip (PORT-P4-05) ─────────────────────────────
# hal_wifi_hosted.c calls esp_hosted_init(), which lives in the managed components
# platform/esp_idf/duneos_hosted pulls in. The symbol is not available in this phase,
# so the board's generated fragment is read as text, as platform/esp_idf/setup.cmake does.
file(STRINGS "${DUNEOS_BOARD_CONFIG_DIR}/sdkconfig.board" _duneos_hosted_line
     REGEX "^CONFIG_DUNEOS_WIFI_TRANSPORT_ESP_HOSTED_SDIO=y$")
if(_duneos_hosted_line)
    list(APPEND DUNEOS_KERNEL_REQUIRES duneos_hosted) # arch/xtensa_esp32s3/hal/hal_wifi_hosted.c:206
endif()
unset(_duneos_hosted_line)

# ── MEASURE-01 measurement build only (specs/SPEC-measure-01.md) ───────────
# The environment is visible in the requirements phase, a
# CONFIG_* symbol is not. Absent, the default build does not even see these components.
if(NOT "$ENV{DUNEOS_MEASURE}" STREQUAL "" AND NOT "$ENV{DUNEOS_MEASURE}" STREQUAL "0")
    list(APPEND DUNEOS_KERNEL_REQUIRES
        esp_driver_gptimer  # src/diag/measure.c:37
        spi_flash           # src/diag/measure.c:40
    )
endif()
if(NOT "$ENV{DUNEOS_CPU_TRIAL}" STREQUAL "" AND NOT "$ENV{DUNEOS_CPU_TRIAL}" STREQUAL "0")
    list(APPEND DUNEOS_KERNEL_REQUIRES esp_pm) # src/diag/cpu_trial.c:7
endif()

# The SDK-neutral source list (ADR 065). It comes after the REQUIRES above because
# the arch modules it includes append to DUNEOS_KERNEL_REQUIRES.
include("${CMAKE_CURRENT_LIST_DIR}/sources.cmake")
list(APPEND DUNEOS_KERNEL_SRCS "src/osal_esp_idf.c")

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

# What the SD card and the panel's bus deliver, in klog at boot, never a shipped image:
# DUNEOS_IO_BENCH=1 in the environment of the configure (src/diag/io_bench.c).
if(DEFINED ENV{DUNEOS_IO_BENCH} AND NOT "$ENV{DUNEOS_IO_BENCH}" STREQUAL "0")
    set(_io_bench ON)
    list(APPEND DUNEOS_KERNEL_SRCS "src/diag/io_bench.c")
else()
    set(_io_bench OFF)
endif()
set(DUNEOS_IO_BENCH_BUILT "${_io_bench}" CACHE INTERNAL "I/O bench of the last configure")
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

# VFS-NATIVE-01 S1 (ADR 062): every libc file call reaches duneos_vfs. The vfs
# component defines _open_r and the rest strongly (vfs_calls.c), so a second
# strong definition would not link; --wrap sends each reference to
# vfs/vfs_posix.c and keeps the original as __real_ for the console passthrough
# (platform/esp_idf/duneos_entry/vfs_esp.c), the only user of esp_vfs left
# (VFS-NATIVE-01 S5). INTERFACE: the references that need redirecting sit in
# esp_libc and the other components, which only the final link sees.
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
