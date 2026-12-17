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

# --- Core sources (always compiled) ----------------------------------------
set(DUNEOS_KERNEL_SRCS
    "src/klog.c"
    "src/klog_ring.c"
    "src/task.c"
    "src/vfs.c"
    "src/vfs_tmp.c"
    "src/vfs_dev.c"
    "src/vfs_poll.c"
    "src/vfs/vfs_mount.c"
    "src/vfs/vfs_fdtable.c"
    "src/vfs/vfs_wait.c"
    "src/vfs/vfs_dispatch.c"
    "src/vfs/vfs_posix.c"
    "src/vfs/vfs_esp.c"
    "src/vfs/vfs_lfs.c"
    "src/vfs/vfs_fat.c"
    "src/vfs/vfs_fat_map.c"
    "${CMAKE_CURRENT_LIST_DIR}/../../third_party/littlefs/lfs.c"
    "${CMAKE_CURRENT_LIST_DIR}/../../third_party/littlefs/lfs_util.c"
    "src/symbols.c"
    "src/supervisor.c"
    "src/supervisor_policy.c"
    "src/init.c"
    "src/api.c"
    "src/osal_freertos.c"
    "src/fs_perm.c"
    "src/settime.c"
    "src/posix_time.c"
    "src/posix_env.c"
    "src/posix_signal.c"
    "src/spawn_core.c"
    "src/sd_admin.c"
    "src/drivers/storage/drv_sdctl.c"
    "src/drivers/display/drv_shot.c"
    "src/captured_state.c"
    "src/app_heap.c"
    "src/captured_pool.c"
    "src/child_table.c"
    "src/stdout_relay.c"
    "src/stack_stash.c"
    "src/liveness.c"
    "src/liveness_guard.c"
    "src/twdt_report.c"
    "src/drivers/usb/msc_guard.c"
    "src/drivers/drv_null.c"
    "src/drivers/drv_uart.c"
    "src/drivers/termios_dev.c"
    "src/drivers/drv_klog.c"
    "src/drivers/drv_shellpipe.c"
)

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
# drv_fb_st7789.c, drv_usb_cdc.c
# esp_ringbuf was here for a klog ring buffer that no longer exists: the tree
# has no Ringbuffer call left (drv_usb_cdc.c uses xStreamBuffer).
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
    vfs                  # src/vfs/vfs_esp.c:13 — the console devices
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
    esp_event           # arch/xtensa_esp32s3/hal/hal_wifi.c:15
    lwip                # src/drivers/net/wifi_netif.c:22
)

# ── TinyUSB: ESP32-S2/S3/P4 only (no USB OTG on plain ESP32/C3/H2) ─────────
# The one REQUIRES append in this tree that is allowed to sit under a
# CONFIG_DUNEOS_* guard, and the test that forbids the pattern names it
# explicitly: idf_component.yml gates espressif/esp_tinyusb on the target, so
# on esp32/esp32c3 the component does not exist and an unconditional REQUIRES
# is a hard configure error. Its headers are only reached from sources guarded
# by the same two symbols.
if(CONFIG_DUNEOS_DRV_USB_MSC OR CONFIG_DUNEOS_DRV_USB_MTP OR CONFIG_DUNEOS_DRV_USB_CDC)
    list(APPEND DUNEOS_KERNEL_REQUIRES espressif__esp_tinyusb) # src/drivers/usb/drv_usb.c:28
endif()

# ESP-IDF's requirements phase re-runs this file through `cmake -P`, where
# CONFIGURE_DEPENDS is a hard error ("invalid for script and find package
# modes") — and where there is no build system to re-generate, so it would buy
# nothing. Carry it on the real configure pass only.
if(CMAKE_SCRIPT_MODE_FILE)
    set(_DUNEOS_GLOB_DEPENDS "")
else()
    set(_DUNEOS_GLOB_DEPENDS CONFIGURE_DEPENDS)
endif()

# ── BLE-01 measurement build only (docs/audit-ble-cost-2026-12.md) ─────────
# Guarded on the same environment variable the root CMakeLists.txt reads to
# apply sdkconfig.ble-probe, because the environment, unlike CONFIG_*, is
# visible in the requirements phase too. Absent, the default build does not
# even see the bt component's headers.
if(NOT "$ENV{DUNEOS_BLE_PROBE}" STREQUAL "" AND NOT "$ENV{DUNEOS_BLE_PROBE}" STREQUAL "0")
    list(APPEND DUNEOS_KERNEL_REQUIRES bt) # src/diag/ble_probe.c:24
endif()

# --- Arch discovery ----------------------------------------------------------
# Each arch/*/arch.cmake self-selects via CONFIG_IDF_TARGET_ARCH_* and appends
# its HAL sources + ESP-IDF component deps to DUNEOS_KERNEL_SRCS/REQUIRES.
# Adding a new architecture = creating arch/<new_arch>/arch.cmake only.
# Zero changes to this file.
file(GLOB _DUNEOS_ARCH_MAKEFILES ${_DUNEOS_GLOB_DEPENDS} "${DUNEOS_ROOT}/arch/*/arch.cmake")
foreach(_ARCH_CMAKE ${_DUNEOS_ARCH_MAKEFILES})
    include("${_ARCH_CMAKE}")
endforeach()
unset(_DUNEOS_ARCH_MAKEFILES)
unset(_ARCH_CMAKE)

# --- Conditional driver sources --------------------------------------------
# Each driver compiled only when CONFIG_DUNEOS_DRV_*=y is set in the board's
# sdkconfig.defaults (generated by duneos-bspgen or edited manually).

if(CONFIG_DUNEOS_DRV_GPIO)
    list(APPEND DUNEOS_KERNEL_SRCS "src/drivers/gpio/drv_gpio.c")
endif()

if(CONFIG_DUNEOS_DRV_GPIOCHIP_SX1509)
    list(APPEND DUNEOS_KERNEL_SRCS "src/drivers/gpio/drv_gpiochip_sx1509.c")
endif()

if(CONFIG_DUNEOS_DRV_GPIOCHIP_PCF8574)
    list(APPEND DUNEOS_KERNEL_SRCS "src/drivers/gpio/drv_gpiochip_pcf8574.c")
endif()

if(CONFIG_DUNEOS_DRV_GPIOCHIP_MCP23017)
    list(APPEND DUNEOS_KERNEL_SRCS "src/drivers/gpio/drv_gpiochip_mcp23017.c")
endif()

if(CONFIG_DUNEOS_DRV_LOGIC)
    list(APPEND DUNEOS_KERNEL_SRCS "src/drivers/logic/drv_logic.c")
endif()

if(CONFIG_DUNEOS_DRV_IR)
    list(APPEND DUNEOS_KERNEL_SRCS "src/drivers/ir/drv_ir.c")
    list(APPEND DUNEOS_KERNEL_SRCS "src/drivers/ir/ir_mode2.c")
endif()

if(CONFIG_DUNEOS_DRV_I2C)
    list(APPEND DUNEOS_KERNEL_SRCS "src/drivers/i2c_bus.c")
    list(APPEND DUNEOS_KERNEL_SRCS "src/drivers/drv_i2c.c")
endif()

if(CONFIG_DUNEOS_DRV_I2S)
    list(APPEND DUNEOS_KERNEL_SRCS "src/drivers/audio/drv_i2s.c")
    # OSS parameter negotiation, host-tested by tests/host/test_pcm_params.
    list(APPEND DUNEOS_KERNEL_SRCS "src/drivers/audio/pcm_params.c")
endif()

if(CONFIG_DUNEOS_DRV_BATTERY_ADC_SIMPLE)
    list(APPEND DUNEOS_KERNEL_SRCS "src/drivers/battery/drv_battery_adc_simple.c"
                                   "src/drivers/battery/battery_math.c")
endif()

if(CONFIG_DUNEOS_DRV_SPI)
    list(APPEND DUNEOS_KERNEL_SRCS "src/drivers/drv_spi.c" "src/drivers/spidev_msg.c")
endif()

if(CONFIG_DUNEOS_DRV_INPUT)
    list(APPEND DUNEOS_KERNEL_SRCS "src/drivers/input/drv_input.c")
    # Screen inactivity policy (PWR-01): pure state machine + kernel glue.
    list(APPEND DUNEOS_KERNEL_SRCS "src/power/screen_idle.c")
    list(APPEND DUNEOS_KERNEL_SRCS "src/power/screen_power.c")
endif()

if(CONFIG_DUNEOS_DRV_INPUT_ENCODER)
    list(APPEND DUNEOS_KERNEL_SRCS "src/drivers/input/enc_quadrature.c")
    # Count -> detent decode shared by the PCNT backend and the fallback (ENC-01).
    list(APPEND DUNEOS_KERNEL_SRCS "src/drivers/input/enc_decode.c")
    # GPIO polling fallback (weak symbols); overridden by arch hal_encoder.c when available.
    list(APPEND DUNEOS_KERNEL_SRCS "src/drivers/input/hal_encoder_fallback.c")
endif()

# st7789_hw.c is the shared low-level ST7789 hardware module. Kept only
# for drv_fb_st7789.c (PSRAM back-buffer / /dev/fb0). Non-PSRAM boards
# drive the display from userspace libst7789 via /dev/spidev<B>.<C> — no kernel
# driver involved.
if(CONFIG_DUNEOS_DRV_FB)
    list(APPEND DUNEOS_KERNEL_SRCS "src/drivers/display/st7789_hw.c")
    # ADR 043: the command layer shared with sdk/display/libst7789.c.
    list(APPEND DUNEOS_KERNEL_SRCS "${DUNEOS_ROOT}/lib/st7789/st7789_seq.c")
    list(APPEND DUNEOS_KERNEL_SRCS "src/drivers/display/drv_fb_st7789.c")
endif()

# SETTINGS-04 (ADR 056): /dev/backlight0, the single owner of the display's BL
# line. backlight_level.c is the pure percent -> hardware mapping, host-tested.
if(CONFIG_DUNEOS_DRV_BACKLIGHT)
    list(APPEND DUNEOS_KERNEL_SRCS "src/drivers/backlight/drv_backlight.c"
                                   "src/drivers/backlight/backlight_level.c")
endif()

if(CONFIG_DUNEOS_DRV_ETH)
    list(APPEND DUNEOS_KERNEL_SRCS "src/drivers/net/drv_eth.c")
endif()

if(CONFIG_DUNEOS_DRV_WIFI)
    list(APPEND DUNEOS_KERNEL_SRCS "src/drivers/net/drv_wifi.c"
                                   "src/drivers/net/wifi_netif.c")
    # VFS-NATIVE-01 S3: sockets as native fds (the only socket code that calls lwip_*),
    # and the compile-time freeze of duneos/socket.h against the lwIP linked (NET-LWIP-01 P4).
    list(APPEND DUNEOS_KERNEL_SRCS "src/vfs/vfs_socket.c"
                                   "src/drivers/net/socket_abi_freeze.c")
endif()

if(CONFIG_DUNEOS_DRV_RAW80211)
    list(APPEND DUNEOS_KERNEL_SRCS "src/drivers/net/drv_raw80211.c")
endif()

# drv_usb.c is always compiled when either USB class is enabled (it owns the
# TinyUSB driver install and descriptor tables).
if(CONFIG_DUNEOS_DRV_USB_MSC OR CONFIG_DUNEOS_DRV_USB_MTP OR CONFIG_DUNEOS_DRV_USB_CDC)
    list(APPEND DUNEOS_KERNEL_SRCS "src/drivers/usb/drv_usb.c")
endif()

if(CONFIG_DUNEOS_DRV_USB_MTP)
    # SD-BUSY-01: the MTP responder (pure, host-tested) and its TinyUSB transport.
    list(APPEND DUNEOS_KERNEL_SRCS "src/drivers/usb/mtp.c"
                                   "src/drivers/usb/mtp_index.c"
                                   "src/drivers/usb/drv_usb_mtp.c")
endif()

if(CONFIG_DUNEOS_DRV_USB_MSC)
    # USB-04: the sector callbacks esp_tinyusb ships, replaced (see the --wrap below).
    list(APPEND DUNEOS_KERNEL_SRCS "src/drivers/usb/drv_usb_msc_io.c")
endif()

if(CONFIG_DUNEOS_DRV_USB_CDC)
    list(APPEND DUNEOS_KERNEL_SRCS "src/drivers/usb/drv_usb_cdc.c")
    # SPEC-usb-01: pure download-bit / USB-mode-flag logic (host-testable).
    list(APPEND DUNEOS_KERNEL_SRCS "src/drivers/usb/usb_boot_mode.c")
    # RESET-01: pure 1200/2400-baud touch trigger (host-testable).
    list(APPEND DUNEOS_KERNEL_SRCS "src/drivers/usb/usb_touch.c")
endif()

if(CONFIG_DUNEOS_DIAG_BLE_PROBE)
    list(APPEND DUNEOS_KERNEL_SRCS "src/diag/ble_probe.c")
    list(APPEND DUNEOS_KERNEL_SRCS "src/diag/ble_probe_model.c")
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
        "include"
        "${DUNEOS_BOARD_CONFIG_DIR}"
    PRIV_INCLUDE_DIRS
        # Private headers shared between driver files (e.g. i2c_bus.h, drv_usb_cdc_priv.h).
        "src/drivers"
        "src/drivers/usb"
        "${DUNEOS_ROOT}/lib/st7789/include"
        "${DUNEOS_ROOT}/third_party/littlefs"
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

# VFS-NATIVE-01 S1 (ADR 062): every libc file call reaches duneos_vfs. The vfs
# component defines _open_r and the rest strongly (vfs_calls.c), so a second
# strong definition would not link; --wrap sends each reference to
# vfs/vfs_posix.c and keeps the original as __real_ for the esp_vfs passthrough
# (vfs/vfs_esp.c). INTERFACE: the references that need redirecting sit in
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

# USB-04: esp_tinyusb defines tud_msc_read10_cb/write10_cb strongly, takes its
# storage lock with portMAX_DELAY and defers every write so a failure never
# reaches the host. --wrap sends TinyUSB's references to drv_usb_msc_io.c.
if(CONFIG_DUNEOS_DRV_USB_MSC)
    target_link_libraries(${COMPONENT_LIB} INTERFACE
        "-Wl,--wrap=tud_msc_read10_cb"
        "-Wl,--wrap=tud_msc_write10_cb")
endif()

# ieee80211_raw_frame_sanity_check in hal_raw80211.c shadows the symbol from
# the closed-source WiFi library — requires muldefs to resolve the conflict.
if(CONFIG_DUNEOS_DRV_RAW80211)
    target_link_libraries(${COMPONENT_LIB} INTERFACE "-Wl,-zmuldefs")
endif()
