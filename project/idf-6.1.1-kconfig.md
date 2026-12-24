# ESP-IDF 6.0.1 to 6.1.1: every `sdkconfig` line that differs

Read on 2026-12-24 from the `build-<board>/sdkconfig` of the base commit cded498b on 6.0.1 and of
this branch on 6.1.1, for the ten boards of `boards/`. `-` means the symbol does not exist in that
version, `n` that it is not set. A symbol with two rows has different values on different boards.

Boards: CP m5stack-cardputer (149 lines), TE lilygo-t-embed-cc1101 (154), Core m5stack-core (128),
Gui guition-jc4880p443c (111), A16 kincony-A16 (128), C3 esp32c3-devkitc (143), P4 esp32p4-devkitm
(233), S3 esp32s3-devkitc (153), Q esp32s3-qemu (150), QP esp32s3-qemu-psram (155).

`CONFIG_ESP_SYSTEM_MEMPROT` does not appear because it has the same value in both: "is not set" on
every ESP32-S3, C3 and P4 board. The plain ESP32 has no such option.

On an ESP32-P4 the `ESP_WIFI_*` radio settings follow their `WIFI_RMT_*` twins, which 6.1 offers on
every P4. bspgen therefore repeats the values of `sdkconfig.defaults` under those names, the OWE
soft AP included, on the Guition and on the radio-less devkit: without it the settings kept other
values and dbt refused every build of the board after the first.

| Symbol | 6.0.1 | 6.1.1 | Boards | Verdict |
| --- | --- | --- | --- | --- |
| `APP_BUILD_MINIMIZE_BINARY_CHANGES` | - | n | all | no effect: off |
| `BOOTLOADER_RECOVERY_ENABLE` | - | n | Gui, P4 | no effect: the feature is not used, or the option only names its default |
| `BT_BLE_LOG_UHCI_OUT_ENABLED` | n | - | all | no effect: the feature is not used, or the option only names its default |
| `BT_LOG_CRITICAL_ONLY` | - | n | all | no effect: the feature is not used, or the option only names its default |
| `ESP32_WIFI_DYNAMIC_RX_BUFFER_NUM` | - | 8 | P4 | no effect: 6.1 offers the remote radio on every P4; this board declares none and links no WiFi object |
| `ESP32_WIFI_DYNAMIC_TX_BUFFER_NUM` | - | 8 | P4 | no effect: 6.1 offers the remote radio on every P4; this board declares none and links no WiFi object |
| `ESP32_WIFI_ENABLE_WPA3_OWE_STA` | - | y | P4 | no effect: 6.1 offers the remote radio on every P4; this board declares none and links no WiFi object |
| `ESP32_WIFI_ENABLE_WPA3_SAE` | - | y | P4 | no effect: 6.1 offers the remote radio on every P4; this board declares none and links no WiFi object |
| `ESP32_WIFI_MGMT_SBUF_NUM` | - | 8 | P4 | no effect: 6.1 offers the remote radio on every P4; this board declares none and links no WiFi object |
| `ESP32_WIFI_NVS_ENABLED` | - | y | P4 | no effect: 6.1 offers the remote radio on every P4; this board declares none and links no WiFi object |
| `ESP32_WIFI_SOFTAP_BEACON_MAX_LEN` | - | 752 | P4 | no effect: 6.1 offers the remote radio on every P4; this board declares none and links no WiFi object |
| `ESP32_WIFI_STATIC_RX_BUFFER_NUM` | - | 4 | P4 | no effect: 6.1 offers the remote radio on every P4; this board declares none and links no WiFi object |
| `ESP32_WIFI_TX_BUFFER_TYPE` | - | 1 | P4 | no effect: 6.1 offers the remote radio on every P4; this board declares none and links no WiFi object |
| `ESPTOOLPY_FLASHFREQ_120M` | - | n | Gui, P4 | no effect: describes the chip, its ROM or the tool |
| `ESPTOOLPY_FLASHMODE_VAL` | - | 3 | all | no effect: describes the chip, its ROM or the tool |
| `ESP_DEBUG_INCLUDE_OCD_STUB_BINS` | - | n | Gui | no effect: off |
| `ESP_EVENT_LOOP_IN_EXT_RAM` | - | n | TE, Gui, P4, S3, QP | no effect: off |
| `ESP_EVENT_POST_FROM_ISR_SIZE` | - | 4 | all | accepted: names the size that was fixed |
| `ESP_HTTPS_OTA_VERIFY_SPI_MODE` | - | y | all | no effect: the feature is not used, or the option only names its default |
| `ESP_HTTPS_SERVER_EVENT_POST_TIMEOUT` | 2000 | - | all | no effect: the feature is not used, or the option only names its default |
| `ESP_HTTP_CLIENT_STRICT_HEADER_BUFFER` | - | y | all | no effect: the feature is not used, or the option only names its default |
| `ESP_INT_WDT_TIMEOUT_MS` | 300 | 800 | TE, Gui, P4, S3, QP | accepted: 800 ms with PSRAM (ADR 008 addendum) |
| `ESP_LDO_VOLTAGE_STABLE_DELAY_US` | - | 200 | Gui, P4 | accepted: a wait after the on-chip LDO starts |
| `ESP_PHY_ENABLE_VERSION_PRINT` | - | y | CP, TE, Core, A16, C3, S3, Q, QP | accepted: one log line at radio start (same as before) |
| `ESP_ROM_BOOTLOADER_OFFSET_FLASH` | - | 0x0 | CP, TE, C3, S3, Q, QP | no effect: describes the chip, its ROM or the tool |
| `ESP_ROM_BOOTLOADER_OFFSET_FLASH` | - | 0x1000 | Core, A16 | no effect: describes the chip, its ROM or the tool |
| `ESP_ROM_BOOTLOADER_OFFSET_FLASH` | - | 0x2000 | Gui, P4 | no effect: describes the chip, its ROM or the tool |
| `ESP_ROM_CACHE_WRITEBACK_NEEDS_SYNC_TWICE_MAP` | - | y | Gui, P4 | no effect: describes the chip, its ROM or the tool |
| `ESP_ROM_ECDSA_VERIFY_PATCH` | - | y | Gui, P4 | no effect: describes the chip, its ROM or the tool |
| `ESP_ROM_HAS_REGI2C_IMPL` | - | y | CP, TE, Core, A16, C3, S3, Q, QP | no effect: describes the chip, its ROM or the tool |
| `ESP_ROM_SYSTIMER_INIT_PATCH` | y | - | Gui, P4 | no effect: describes the chip, its ROM or the tool |
| `ESP_ROM_WDT_CONFIG_STAGE_PATCH` | - | y | Gui, P4 | no effect: describes the chip, its ROM or the tool |
| `ESP_ROM_WITHOUT_REGI2C` | y | - | Gui, P4 | no effect: describes the chip, its ROM or the tool |
| `ESP_SLEEP_SET_FLASH_DPD` | - | n | CP, TE, Core, A16, C3, P4, S3, Q, QP | no effect: DuneOS enters no sleep mode |
| `ESP_SLEEP_SET_FLASH_DPD` | - | y | Gui | no effect: DuneOS enters no sleep mode |
| `ESP_SLEEP_SPI_FLASH_ENTER_DPD_MODE_DELAY` | - | 25 | Gui | no effect: DuneOS enters no sleep mode |
| `ESP_SLEEP_SPI_FLASH_EXIT_DPD_MODE_DELAY` | - | 40 | Gui | no effect: DuneOS enters no sleep mode |
| `ESP_STDIO_MAX_VFS_ENTRIES` | - | 2 | all | accepted: size of the console sink table, 32 B |
| `ESP_TLS_USE_SECURE_ELEMENT` | n | - | all | no effect: the feature is not used, or the option only names its default |
| `ESP_TRACE_TRANSPORT_USB_SERIAL_JTAG` | - | n | Q, QP | no effect: off |
| `ESP_WIFI_BSS_MAX_IDLE_SUPPORT` | - | y | P4 | no effect: 6.1 offers the remote radio on every P4; this board declares none and links no WiFi object |
| `ESP_WIFI_DYNAMIC_RX_BUFFER_NUM` | - | 8 | P4 | no effect: 6.1 offers the remote radio on every P4; this board declares none and links no WiFi object |
| `ESP_WIFI_DYNAMIC_RX_MGMT_BUF` | - | 0 | P4 | no effect: 6.1 offers the remote radio on every P4; this board declares none and links no WiFi object |
| `ESP_WIFI_DYNAMIC_TX_BUFFER_NUM` | - | 8 | P4 | no effect: 6.1 offers the remote radio on every P4; this board declares none and links no WiFi object |
| `ESP_WIFI_ENABLE_ROAMING_APP` | - | n | CP, TE, Core, A16, C3, S3, Q, QP | no effect: off |
| `ESP_WIFI_ENABLE_SAE_H2E` | - | y | P4 | no effect: 6.1 offers the remote radio on every P4; this board declares none and links no WiFi object |
| `ESP_WIFI_ENABLE_SAE_PK` | - | y | P4 | no effect: 6.1 offers the remote radio on every P4; this board declares none and links no WiFi object |
| `ESP_WIFI_ENABLE_WPA3_OWE_SOFTAP` | - | n | CP, TE, Core, A16, C3, S3, Q, QP | set by DuneOS (`sdkconfig.defaults`; on an ESP32-P4 through `WIFI_RMT_ENABLE_WPA3_OWE_SOFTAP`) |
| `ESP_WIFI_ENABLE_WPA3_OWE_STA` | - | y | P4 | no effect: 6.1 offers the remote radio on every P4; this board declares none and links no WiFi object |
| `ESP_WIFI_ENABLE_WPA3_SAE` | - | y | P4 | no effect: 6.1 offers the remote radio on every P4; this board declares none and links no WiFi object |
| `ESP_WIFI_ENTERPRISE_SUPPORT` | - | y | P4 | no effect: 6.1 offers the remote radio on every P4; this board declares none and links no WiFi object |
| `ESP_WIFI_ESPNOW_MAX_ENCRYPT_NUM` | - | 7 | P4 | no effect: 6.1 offers the remote radio on every P4; this board declares none and links no WiFi object |
| `ESP_WIFI_EXTRA_IRAM_OPT` | - | y | P4 | no effect: 6.1 offers the remote radio on every P4; this board declares none and links no WiFi object |
| `ESP_WIFI_GMAC_SUPPORT` | - | y | P4 | no effect: 6.1 offers the remote radio on every P4; this board declares none and links no WiFi object |
| `ESP_WIFI_MBEDTLS_CRYPTO` | - | y | P4 | no effect: 6.1 offers the remote radio on every P4; this board declares none and links no WiFi object |
| `ESP_WIFI_MBEDTLS_TLS_CLIENT` | - | y | P4 | no effect: 6.1 offers the remote radio on every P4; this board declares none and links no WiFi object |
| `ESP_WIFI_MGMT_SBUF_NUM` | - | 8 | P4 | no effect: 6.1 offers the remote radio on every P4; this board declares none and links no WiFi object |
| `ESP_WIFI_NVS_ENABLED` | - | y | P4 | no effect: 6.1 offers the remote radio on every P4; this board declares none and links no WiFi object |
| `ESP_WIFI_PASN_SUPPORT` | - | n | CP, TE, Core, A16, C3, S3, Q, QP | no effect: off |
| `ESP_WIFI_PRIVACY_ENHANCEMENTS_ENABLED` | - | n | CP, TE, Core, A16, C3, S3, Q, QP | no effect: off |
| `ESP_WIFI_REMOTE_EAP_ENABLED` | - | y | CP, TE, Core, A16, C3, P4, S3, Q, QP | no effect where no remote object is linked (every board but the Guition); there accepted, or set by bspgen |
| `ESP_WIFI_REMOTE_ENABLED` | - | y | CP, TE, Core, A16, C3, P4, S3, Q, QP | no effect where no remote object is linked (every board but the Guition); there accepted, or set by bspgen |
| `ESP_WIFI_REMOTE_IN_IDF` | - | y | all | no effect where no remote object is linked (every board but the Guition); there accepted, or set by bspgen |
| `ESP_WIFI_REMOTE_LIBRARY_CUSTOM` | - | n | CP, TE, Core, A16, C3, P4, S3, Q, QP | no effect where no remote object is linked (every board but the Guition); there accepted, or set by bspgen |
| `ESP_WIFI_REMOTE_LIBRARY_EPPP` | - | n | CP, TE, Core, A16, C3, P4, S3, Q, QP | no effect where no remote object is linked (every board but the Guition); there accepted, or set by bspgen |
| `ESP_WIFI_REMOTE_LIBRARY_HOSTED` | - | y | CP, TE, Core, A16, C3, P4, S3, Q, QP | no effect where no remote object is linked (every board but the Guition); there accepted, or set by bspgen |
| `ESP_WIFI_RX_MGMT_BUF_NUM_DEF` | - | 5 | P4 | no effect: 6.1 offers the remote radio on every P4; this board declares none and links no WiFi object |
| `ESP_WIFI_SLP_DEFAULT_MAX_ACTIVE_TIME` | - | 10 | P4 | no effect: 6.1 offers the remote radio on every P4; this board declares none and links no WiFi object |
| `ESP_WIFI_SLP_DEFAULT_MIN_ACTIVE_TIME` | - | 50 | P4 | no effect: 6.1 offers the remote radio on every P4; this board declares none and links no WiFi object |
| `ESP_WIFI_SLP_DEFAULT_WAIT_BROADCAST_DATA_TIME` | - | 15 | P4 | no effect: 6.1 offers the remote radio on every P4; this board declares none and links no WiFi object |
| `ESP_WIFI_SLP_IRAM_OPT` | - | y | P4 | no effect: 6.1 offers the remote radio on every P4; this board declares none and links no WiFi object |
| `ESP_WIFI_SOFTAP_BEACON_MAX_LEN` | - | 752 | P4 | no effect: 6.1 offers the remote radio on every P4; this board declares none and links no WiFi object |
| `ESP_WIFI_SOFTAP_SAE_SUPPORT` | - | y | P4 | no effect: 6.1 offers the remote radio on every P4; this board declares none and links no WiFi object |
| `ESP_WIFI_SOFTAP_SUPPORT` | - | y | P4 | no effect: 6.1 offers the remote radio on every P4; this board declares none and links no WiFi object |
| `ESP_WIFI_STATIC_RX_BUFFER_NUM` | - | 4 | P4 | no effect: 6.1 offers the remote radio on every P4; this board declares none and links no WiFi object |
| `ESP_WIFI_STA_DISCONNECTED_PM_ENABLE` | - | y | P4 | no effect: 6.1 offers the remote radio on every P4; this board declares none and links no WiFi object |
| `ESP_WIFI_TX_BUFFER_TYPE` | - | 1 | P4 | no effect: 6.1 offers the remote radio on every P4; this board declares none and links no WiFi object |
| `ESP_WIFI_TX_HETB_QUEUE_NUM` | - | 3 | P4 | no effect: 6.1 offers the remote radio on every P4; this board declares none and links no WiFi object |
| `ESP_WIFI_WPA3_COMPATIBLE_SUPPORT` | - | y | P4 | no effect: 6.1 offers the remote radio on every P4; this board declares none and links no WiFi object |
| `ETH_CLOCK_ADJTIME_PERIOD_MS` | - | 1000 | Gui, P4 | no effect: the feature is not used, or the option only names its default |
| `ETH_CLOCK_ADJTIME_SLEWLIMIT_PPB` | - | 500000 | Gui, P4 | no effect: the feature is not used, or the option only names its default |
| `ETH_EMAC_PHY_REF_CLK_SRC_AUTO` | - | y | Gui, P4 | no effect: the feature is not used, or the option only names its default |
| `FATFS_ALLOC_PREFER_ALIGNED_WORK_BUFFERS` | - | n | CP, Core, A16, C3, Q | set by DuneOS so FatFs buffers stay where 6.0.1 put them: `y` with PSRAM (bspgen), `n` without (`sdkconfig.defaults`) |
| `FATFS_ALLOC_PREFER_ALIGNED_WORK_BUFFERS` | - | y | TE, Gui, P4, S3, QP | set by DuneOS so FatFs buffers stay where 6.0.1 put them: `y` with PSRAM (bspgen), `n` without (`sdkconfig.defaults`) |
| `FREERTOS_SMP` | n | - | CP, TE, C3, S3, Q, QP | no effect: was off; offered on the plain ESP32 only (ADR 078) |
| `HTTPD_ENABLE_EVENTS` | - | y | all | no effect: the feature is not used, or the option only names its default |
| `IDF_INIT_VERSION` | "6.0.1" | "6.1.1" | all | accepted: the version itself |
| `INT_WDT_TIMEOUT_MS` | 300 | 800 | TE, Gui, P4, S3, QP | accepted: old name of the same option |
| `LCD_RGB_RESTART_IN_VSYNC` | n | - | Gui, P4 | no effect: the feature is not used, or the option only names its default |
| `MBEDTLS_BIGNUM_C` | y | - | all | no effect: renamed, removed or off |
| `MBEDTLS_CERTIFICATE_BUNDLE_CROSS_SIGNED_VERIFY` | n | y | all | accepted: new default, the bundle is not linked |
| `MBEDTLS_CONSTANT_TIME_PRIME_GEN` | - | n | all | no effect: renamed, removed or off |
| `MBEDTLS_PSA_ITS_CUSTOM_STORAGE_BACKEND` | - | n | all | no effect: renamed, removed or off |
| `MBEDTLS_SECURE_ELEMENT_DRIVER_ENABLED` | - | n | all | no effect: renamed, removed or off |
| `MBEDTLS_TLS_DISABLED` | n | - | all | no effect: renamed, removed or off |
| `MBEDTLS_X509_TRUSTED_CERT_CALLBACK` | n | y | all | accepted: selected by the certificate bundle, not linked |
| `PM_SLEEP_CLK_ICG_ENABLE` | - | y | Gui, P4 | accepted: sleep only; DuneOS enters no sleep mode |
| `PM_SLEEP_FUNC_IN_IRAM` | n | y | P4 | no effect: DuneOS enters no sleep mode |
| `PM_SLP_DEFAULT_PARAMS_OPT` | - | y | P4 | no effect: DuneOS enters no sleep mode |
| `PM_SLP_IRAM_OPT` | n | y | P4 | no effect: DuneOS enters no sleep mode |
| `PM_SLP_SPIRAM_HALFSLEEP_ENABLED` | - | y | TE, Gui, P4, S3, QP | no effect: DuneOS enters no sleep mode |
| `PM_SLP_SPIRAM_HALFSLEEP_EXIT_WAIT_DELAY` | - | 150 | TE, Gui, P4, S3, QP | no effect: DuneOS enters no sleep mode |
| `SD_READY_POLL_PERIOD_START_US` | - | 100 | all | accepted: first delay between two busy polls of a card |
| `SECURE_BOOT_IMAGE_DIGEST_LEN` | - | 32 | all | no effect: the feature is not used, or the option only names its default |
| `SECURE_BOOT_ROM_FAST_WAKE_RESERVE_SIZE` | - | 0 | all | no effect: the feature is not used, or the option only names its default |
| `SECURE_BOOT_V2_ECDSA_INSECURE` | - | y | Gui, P4 | no effect: secure boot is off |
| `SLAVE_FREERTOS_UNICORE` | - | y | P4 | no effect where no remote object is linked (every board but the Guition); there accepted, or set by bspgen |
| `SLAVE_IDF_TARGET_ARCH_RISCV` | - | y | P4 | no effect where no remote object is linked (every board but the Guition); there accepted, or set by bspgen |
| `SLAVE_IDF_TARGET_ARCH_XTENSA` | - | y | CP, TE, Core, A16, C3, S3, Q, QP | no effect where no remote object is linked (every board but the Guition); there accepted, or set by bspgen |
| `SLAVE_IDF_TARGET_ESP32` | - | y | CP, TE, Core, A16, C3, S3, Q, QP | no effect where no remote object is linked (every board but the Guition); there accepted, or set by bspgen |
| `SLAVE_IDF_TARGET_ESP32` | - | n | P4 | no effect where no remote object is linked (every board but the Guition); there accepted, or set by bspgen |
| `SLAVE_IDF_TARGET_ESP32C2` | - | n | CP, TE, Core, A16, C3, P4, S3, Q, QP | no effect where no remote object is linked (every board but the Guition); there accepted, or set by bspgen |
| `SLAVE_IDF_TARGET_ESP32C3` | - | n | CP, TE, Core, A16, C3, P4, S3, Q, QP | no effect where no remote object is linked (every board but the Guition); there accepted, or set by bspgen |
| `SLAVE_IDF_TARGET_ESP32C5` | - | n | CP, TE, Core, A16, C3, P4, S3, Q, QP | no effect where no remote object is linked (every board but the Guition); there accepted, or set by bspgen |
| `SLAVE_IDF_TARGET_ESP32C6` | - | n | CP, TE, Core, A16, C3, S3, Q, QP | no effect where no remote object is linked (every board but the Guition); there accepted, or set by bspgen |
| `SLAVE_IDF_TARGET_ESP32C6` | - | y | P4 | no effect where no remote object is linked (every board but the Guition); there accepted, or set by bspgen |
| `SLAVE_IDF_TARGET_ESP32C61` | - | n | CP, TE, Core, A16, C3, P4, S3, Q, QP | no effect where no remote object is linked (every board but the Guition); there accepted, or set by bspgen |
| `SLAVE_IDF_TARGET_ESP32S2` | - | n | CP, TE, Core, A16, C3, P4, S3, Q, QP | no effect where no remote object is linked (every board but the Guition); there accepted, or set by bspgen |
| `SLAVE_IDF_TARGET_ESP32S3` | - | n | CP, TE, Core, A16, C3, P4, S3, Q, QP | no effect where no remote object is linked (every board but the Guition); there accepted, or set by bspgen |
| `SLAVE_IDF_TARGET_ESP32S31` | - | n | all | no effect where no remote object is linked (every board but the Guition); there accepted, or set by bspgen |
| `SLAVE_SOC_WIFI_CSI_SUPPORT` | - | y | CP, TE, Core, A16, C3, P4, S3, Q, QP | no effect where no remote object is linked (every board but the Guition); there accepted, or set by bspgen |
| `SLAVE_SOC_WIFI_FTM_SUPPORT` | - | y | P4 | no effect where no remote object is linked (every board but the Guition); there accepted, or set by bspgen |
| `SLAVE_SOC_WIFI_GCMP_SUPPORT` | - | y | P4 | no effect where no remote object is linked (every board but the Guition); there accepted, or set by bspgen |
| `SLAVE_SOC_WIFI_HE_SUPPORT` | - | y | P4 | no effect where no remote object is linked (every board but the Guition); there accepted, or set by bspgen |
| `SLAVE_SOC_WIFI_HW_TSF` | - | y | P4 | no effect where no remote object is linked (every board but the Guition); there accepted, or set by bspgen |
| `SLAVE_SOC_WIFI_LIGHT_SLEEP_CLK_WIDTH` | - | 12 | P4 | no effect where no remote object is linked (every board but the Guition); there accepted, or set by bspgen |
| `SLAVE_SOC_WIFI_MAC_VERSION_NUM` | - | 2 | P4 | no effect where no remote object is linked (every board but the Guition); there accepted, or set by bspgen |
| `SLAVE_SOC_WIFI_MESH_SUPPORT` | - | y | CP, TE, Core, A16, C3, P4, S3, Q, QP | no effect where no remote object is linked (every board but the Guition); there accepted, or set by bspgen |
| `SLAVE_SOC_WIFI_NAN_SUPPORT` | - | y | CP, TE, Core, A16, C3, S3, Q, QP | no effect where no remote object is linked (every board but the Guition); there accepted, or set by bspgen |
| `SLAVE_SOC_WIFI_SUPPORTED` | - | y | CP, TE, Core, A16, C3, P4, S3, Q, QP | no effect where no remote object is linked (every board but the Guition); there accepted, or set by bspgen |
| `SLAVE_SOC_WIFI_SUPPORT_VARIABLE_BEACON_WINDOW` | - | y | CP, TE, Core, A16, C3, S3, Q, QP | no effect where no remote object is linked (every board but the Guition); there accepted, or set by bspgen |
| `SLAVE_SOC_WIFI_TXOP_SUPPORT` | - | y | P4 | no effect where no remote object is linked (every board but the Guition); there accepted, or set by bspgen |
| `SLAVE_SOC_WIFI_WAPI_SUPPORT` | - | y | CP, TE, Core, A16, C3, P4, S3, Q, QP | no effect where no remote object is linked (every board but the Guition); there accepted, or set by bspgen |
| `SOC_ANA_CMPR_CAN_DISTINGUISH_EDGE` | y | - | Gui, P4 | no effect: describes the chip, its ROM or the tool |
| `SOC_ANA_CMPR_NUM` | 2 | - | Gui, P4 | no effect: describes the chip, its ROM or the tool |
| `SOC_ANA_CMPR_SUPPORT_AUTO_SCAN` | - | y | Gui, P4 | no effect: describes the chip, its ROM or the tool |
| `SOC_DEBUG_HAVE_OCD_STUB_BINS` | - | y | Gui, P4 | no effect: describes the chip, its ROM or the tool |
| `SOC_DEBUG_PROBE_NUM_UNIT` | 1 | 2 | Gui, P4 | no effect: describes the chip, its ROM or the tool |
| `SOC_EMAC_REF_CLK_FROM_APLL` | - | y | Core, A16 | no effect: describes the chip, its ROM or the tool |
| `SOC_EMAC_REF_CLK_FROM_MPLL` | - | y | Gui, P4 | no effect: describes the chip, its ROM or the tool |
| `SOC_GDMA_EXT_MEM_ENC_ALIGNMENT` | 16 | - | Gui, P4 | no effect: describes the chip, its ROM or the tool |
| `SOC_GPIO_HP_PERIPH_PD_SLEEP_WAKEABLE_MASK` | - | 0 | CP, TE, Core, A16, S3, Q, QP | no effect: describes the chip, its ROM or the tool |
| `SOC_GPIO_HP_PERIPH_PD_SLEEP_WAKEABLE_PIN_CNT` | 16 | - | Gui, P4 | no effect: describes the chip, its ROM or the tool |
| `SOC_GPIO_HP_PERIPH_PD_SLEEP_WAKEABLE_PIN_CNT` | 6 | - | C3 | no effect: describes the chip, its ROM or the tool |
| `SOC_GPIO_SUPPORT_HP_PERIPH_PD_SLEEP_WAKEUP` | - | y | CP, TE, Core, A16, S3, Q, QP | no effect: describes the chip, its ROM or the tool |
| `SOC_GP_LDO_NUM_UNITS` | - | 4 | Gui, P4 | no effect: describes the chip, its ROM or the tool |
| `SOC_H264_ENCODER_SUPPORTED` | - | y | Gui, P4 | no effect: describes the chip, its ROM or the tool |
| `SOC_I3C_MASTER_ADDRESS_TABLE_NUM` | 12 | - | Gui, P4 | no effect: describes the chip, its ROM or the tool |
| `SOC_I3C_MASTER_COMMAND_TABLE_NUM` | 12 | - | Gui, P4 | no effect: describes the chip, its ROM or the tool |
| `SOC_I3C_MASTER_PERIPH_NUM` | y | - | Gui, P4 | no effect: describes the chip, its ROM or the tool |
| `SOC_KEY_MANAGER_SUPPORTED` | y | - | Gui, P4 | no effect: describes the chip, its ROM or the tool |
| `SOC_LP_CORE_HW_AUTO_CLRWAKEUPCAUSE` | - | y | Gui, P4 | no effect: describes the chip, its ROM or the tool |
| `SOC_LP_CORE_LP_UART_WAKEUP_KEEP_TRIGGERED` | - | y | Gui, P4 | no effect: describes the chip, its ROM or the tool |
| `SOC_LP_CORE_SUPPORT_I2C` | - | y | Gui, P4 | no effect: describes the chip, its ROM or the tool |
| `SOC_LP_SPI_MAXIMUM_BUFFER_SIZE` | 64 | - | Gui, P4 | no effect: describes the chip, its ROM or the tool |
| `SOC_MAIN_POWER_CONTROL_SUPPORTED` | - | y | Gui, P4 | no effect: describes the chip, its ROM or the tool |
| `SOC_MEMSPI_SUPPORT_CONTROL_DUMMY_OUT` | - | y | CP, TE, Gui, C3, P4, S3, Q, QP | no effect: describes the chip, its ROM or the tool |
| `SOC_PM_RETENTION_MODULE_NUM` | 64 | - | Gui, P4 | no effect: describes the chip, its ROM or the tool |
| `SOC_PM_RTC_NOT_SUPPORT_UART2_WAKEUP` | - | y | CP, TE, Core, A16, S3, Q, QP | no effect: describes the chip, its ROM or the tool |
| `SOC_PM_SLEEP_CLK_ICG_USE_REGDMA` | - | y | Gui, P4 | no effect: describes the chip, its ROM or the tool |
| `SOC_PM_SUPPORT_PMU_CLK_ICG` | - | y | Gui, P4 | no effect: describes the chip, its ROM or the tool |
| `SOC_PM_SUPPORT_USB_WAKEUP` | - | 1 | Gui, P4 | no effect: describes the chip, its ROM or the tool |
| `SOC_PM_SUPPORT_WIFI_WAKEUP` | y | - | Gui, P4 | no effect: describes the chip, its ROM or the tool |
| `SOC_PSRAM_MEMSPI_IS_INDEPENDENT` | - | y | Gui, P4 | no effect: describes the chip, its ROM or the tool |
| `SOC_RECOVERY_BOOTLOADER_SUPPORTED` | - | y | Gui, P4 | no effect: describes the chip, its ROM or the tool |
| `SOC_REGI2C_SUPPORTED` | - | y | all | no effect: describes the chip, its ROM or the tool |
| `SOC_RTC_GPIO_EDGE_WAKEUP_SUPPORTED` | - | y | Gui, P4 | no effect: describes the chip, its ROM or the tool |
| `SOC_RTC_TIMER_SUPPORTED` | - | y | all | no effect: describes the chip, its ROM or the tool |
| `SOC_RTC_TIMER_V1` | - | y | CP, TE, Core, A16, C3, S3, Q, QP | no effect: describes the chip, its ROM or the tool |
| `SOC_RTC_TIMER_V1_SUPPORTED` | y | - | CP, TE, Core, A16, C3, S3, Q, QP | no effect: describes the chip, its ROM or the tool |
| `SOC_RTC_TIMER_V2` | - | y | Gui, P4 | no effect: describes the chip, its ROM or the tool |
| `SOC_RTC_TIMER_V2_SUPPORTED` | y | - | Gui, P4 | no effect: describes the chip, its ROM or the tool |
| `SOC_RTC_WDT_SUPPORTED` | - | y | all | no effect: describes the chip, its ROM or the tool |
| `SOC_SPI_AS_CS_SUPPORTED` | y | - | Core, A16 | no effect: describes the chip, its ROM or the tool |
| `SOC_SPI_DMA_CHAN_NUM` | 2 | - | Core, A16 | no effect: describes the chip, its ROM or the tool |
| `SOC_SPI_EXTERNAL_NOR_FLASH_SUPPORTED` | - | y | all | no effect: describes the chip, its ROM or the tool |
| `SOC_SPI_MAX_CS_NUM` | 6 | - | CP, TE, Gui, C3, P4, S3, Q, QP | no effect: describes the chip, its ROM or the tool |
| `SOC_SPI_MAX_CS_NUM` | 3 | - | Core, A16 | no effect: describes the chip, its ROM or the tool |
| `SOC_SPI_MAX_PRE_DIVIDER` | 16 | - | CP, TE, Gui, C3, P4, S3, Q, QP | no effect: describes the chip, its ROM or the tool |
| `SOC_SPI_MAX_PRE_DIVIDER` | 8192 | - | Core, A16 | no effect: describes the chip, its ROM or the tool |
| `SOC_SPI_PERIPH_SUPPORT_CONTROL_DUMMY_OUT` | y | - | CP, TE, Gui, C3, P4, S3, Q, QP | no effect: describes the chip, its ROM or the tool |
| `SOC_SPI_SCT_BUFFER_NUM_MAX` | y | - | CP, TE, C3, S3, Q, QP | no effect: describes the chip, its ROM or the tool |
| `SOC_SPI_SCT_CONF_BITLEN_MAX` | 0x3FFFA | - | CP, TE, C3, S3, Q, QP | no effect: describes the chip, its ROM or the tool |
| `SOC_SPI_SCT_REG_NUM` | 14 | - | CP, TE, C3, S3, Q, QP | no effect: describes the chip, its ROM or the tool |
| `SOC_SPI_SCT_SUPPORTED` | y | - | CP, TE, C3, S3, Q, QP | no effect: describes the chip, its ROM or the tool |
| `SOC_SPI_SLAVE_SUPPORT_SEG_TRANS` | y | - | CP, TE, Gui, C3, P4, S3, Q, QP | no effect: describes the chip, its ROM or the tool |
| `SOC_SPI_SUPPORT_CD_SIG` | y | - | CP, TE, Gui, C3, P4, S3, Q, QP | no effect: describes the chip, its ROM or the tool |
| `SOC_SPI_SUPPORT_CLK_APB` | y | - | CP, TE, Core, A16, C3, S3, Q, QP | no effect: describes the chip, its ROM or the tool |
| `SOC_SPI_SUPPORT_CLK_RC_FAST` | y | - | Gui, P4 | no effect: describes the chip, its ROM or the tool |
| `SOC_SPI_SUPPORT_CLK_XTAL` | y | - | CP, TE, Gui, C3, P4, S3, Q, QP | no effect: describes the chip, its ROM or the tool |
| `SOC_SPI_SUPPORT_CONTINUOUS_TRANS` | y | - | CP, TE, C3, S3, Q, QP | no effect: describes the chip, its ROM or the tool |
| `SOC_SPI_SUPPORT_DDRCLK` | y | - | CP, TE, Gui, C3, P4, S3, Q, QP | no effect: describes the chip, its ROM or the tool |
| `SOC_SYSTIMER_ALARM_MISS_COMPENSATE` | y | - | CP, TE, Gui, C3, P4, S3, Q, QP | no effect: describes the chip, its ROM or the tool |
| `SOC_SYSTIMER_ALARM_NUM` | 3 | - | CP, TE, Gui, C3, P4, S3, Q, QP | no effect: describes the chip, its ROM or the tool |
| `SOC_SYSTIMER_BIT_WIDTH_HI` | 20 | - | CP, TE, Gui, C3, P4, S3, Q, QP | no effect: describes the chip, its ROM or the tool |
| `SOC_SYSTIMER_BIT_WIDTH_LO` | 32 | - | CP, TE, Gui, C3, P4, S3, Q, QP | no effect: describes the chip, its ROM or the tool |
| `SOC_SYSTIMER_COUNTER_NUM` | 2 | - | CP, TE, Gui, C3, P4, S3, Q, QP | no effect: describes the chip, its ROM or the tool |
| `SOC_SYSTIMER_FIXED_DIVIDER` | y | - | CP, TE, Gui, C3, P4, S3, Q, QP | no effect: describes the chip, its ROM or the tool |
| `SOC_SYSTIMER_INT_LEVEL` | y | - | CP, TE, Gui, C3, P4, S3, Q, QP | no effect: describes the chip, its ROM or the tool |
| `SOC_SYSTIMER_SUPPORT_RC_FAST` | y | - | Gui, P4 | no effect: describes the chip, its ROM or the tool |
| `SOC_UHCI_NUM` | 1 | - | CP, TE, Gui, C3, P4, S3, Q, QP | no effect: describes the chip, its ROM or the tool |
| `SOC_USB_DFU_SUPPORTED` | - | y | CP, TE, Gui, P4, S3, Q, QP | no effect: describes the chip, its ROM or the tool |
| `SOC_USB_FSLS_PHY_NUM` | - | 1 | CP, TE, Gui, P4, S3, Q, QP | no effect: describes the chip, its ROM or the tool |
| `SOC_USB_OTG_CONSOLE_SUPPORTED` | - | y | CP, TE, S3, Q, QP | no effect: describes the chip, its ROM or the tool |
| `SOC_USB_OTG_NEED_SOFTWARE_SUSPEND_BEFORE_SLEEP` | - | y | Gui, P4 | no effect: describes the chip, its ROM or the tool |
| `SOC_USB_OTG_PSRAM_DMA_CAPABLE` | - | y | Gui, P4 | no effect: describes the chip, its ROM or the tool |
| `SOC_USB_UTMI_PHY_NO_POWER_OFF_ISO` | y | - | Gui, P4 | no effect: describes the chip, its ROM or the tool |
| `SPIRAM_ENC_EXEMPT` | - | n | Gui, P4 | no effect: off |
| `SPI_FLASH_SUPPORT_MXIC_OPI_CHIP` | y | n | CP, TE, Q, QP | set by DuneOS: `flash_mode: quad` in `board.yaml` (bspgen) |
| `UHCI_RECV_FUNC_IN_IRAM` | - | n | all | no effect: the feature is not used, or the option only names its default |
| `WIFI_RMT_11KV_SUPPORT` | - | n | CP, TE, Core, A16, C3, P4, S3, Q, QP | no effect where no remote object is linked (every board but the Guition); there accepted, or set by bspgen |
| `WIFI_RMT_11R_SUPPORT` | - | n | CP, TE, Core, A16, C3, P4, S3, Q, QP | no effect where no remote object is linked (every board but the Guition); there accepted, or set by bspgen |
| `WIFI_RMT_AMPDU_RX_ENABLED` | - | y | CP, TE, Core, A16, C3, S3, Q, QP | no effect where no remote object is linked (every board but the Guition); there accepted, or set by bspgen |
| `WIFI_RMT_AMPDU_RX_ENABLED` | - | n | P4 | no effect where no remote object is linked (every board but the Guition); there accepted, or set by bspgen |
| `WIFI_RMT_AMPDU_TX_ENABLED` | - | y | CP, TE, Core, A16, C3, S3, Q, QP | no effect where no remote object is linked (every board but the Guition); there accepted, or set by bspgen |
| `WIFI_RMT_AMPDU_TX_ENABLED` | - | n | P4 | no effect where no remote object is linked (every board but the Guition); there accepted, or set by bspgen |
| `WIFI_RMT_BSS_MAX_IDLE_SUPPORT` | - | n | CP, TE, Core, A16, C3, S3, Q, QP | no effect where no remote object is linked (every board but the Guition); there accepted, or set by bspgen |
| `WIFI_RMT_BSS_MAX_IDLE_SUPPORT` | - | y | P4 | no effect where no remote object is linked (every board but the Guition); there accepted, or set by bspgen |
| `WIFI_RMT_CSI_ENABLED` | - | n | CP, TE, Core, A16, C3, P4, S3, Q, QP | no effect where no remote object is linked (every board but the Guition); there accepted, or set by bspgen |
| `WIFI_RMT_DEBUG_PRINT` | - | n | CP, TE, Core, A16, C3, P4, S3, Q, QP | no effect where no remote object is linked (every board but the Guition); there accepted, or set by bspgen |
| `WIFI_RMT_DPP_SUPPORT` | - | n | CP, TE, Core, A16, C3, P4, S3, Q, QP | no effect where no remote object is linked (every board but the Guition); there accepted, or set by bspgen |
| `WIFI_RMT_DYNAMIC_RX_BUFFER_NUM` | - | 32 | CP, TE, Core, A16, C3, S3, Q, QP | no effect where no remote object is linked (every board but the Guition); there accepted, or set by bspgen |
| `WIFI_RMT_DYNAMIC_RX_BUFFER_NUM` | - | 8 | P4 | no effect where no remote object is linked (every board but the Guition); there accepted, or set by bspgen |
| `WIFI_RMT_DYNAMIC_RX_MGMT_BUF` | - | 0 | CP, TE, Core, A16, C3, P4, S3, Q, QP | no effect where no remote object is linked (every board but the Guition); there accepted, or set by bspgen |
| `WIFI_RMT_DYNAMIC_RX_MGMT_BUFFER` | - | n | CP, TE, Core, A16, C3, P4, S3, Q, QP | no effect where no remote object is linked (every board but the Guition); there accepted, or set by bspgen |
| `WIFI_RMT_DYNAMIC_TX_BUFFER` | - | y | CP, TE, Core, A16, C3, P4, S3, Q, QP | no effect where no remote object is linked (every board but the Guition); there accepted, or set by bspgen |
| `WIFI_RMT_DYNAMIC_TX_BUFFER_NUM` | - | 32 | CP, TE, Core, A16, C3, S3, Q, QP | no effect where no remote object is linked (every board but the Guition); there accepted, or set by bspgen |
| `WIFI_RMT_DYNAMIC_TX_BUFFER_NUM` | - | 8 | P4 | no effect where no remote object is linked (every board but the Guition); there accepted, or set by bspgen |
| `WIFI_RMT_ENABLE_ROAMING_APP` | - | n | all | no effect where no remote object is linked (every board but the Guition); there accepted, or set by bspgen |
| `WIFI_RMT_ENABLE_SAE_H2E` | - | y | CP, TE, Core, A16, C3, P4, S3, Q, QP | no effect where no remote object is linked (every board but the Guition); there accepted, or set by bspgen |
| `WIFI_RMT_ENABLE_SAE_PK` | - | y | CP, TE, Core, A16, C3, P4, S3, Q, QP | no effect where no remote object is linked (every board but the Guition); there accepted, or set by bspgen |
| `WIFI_RMT_ENABLE_WIFI_RX_STATS` | - | n | P4 | no effect where no remote object is linked (every board but the Guition); there accepted, or set by bspgen |
| `WIFI_RMT_ENABLE_WIFI_TX_STATS` | - | n | P4 | no effect where no remote object is linked (every board but the Guition); there accepted, or set by bspgen |
| `WIFI_RMT_ENABLE_WPA3_OWE_SOFTAP` | - | y | CP, TE, Core, A16, C3, S3, Q, QP | set by DuneOS on an ESP32-P4 (bspgen); no effect elsewhere |
| `WIFI_RMT_ENABLE_WPA3_OWE_SOFTAP` | - | n | Gui, P4 | set by DuneOS on an ESP32-P4 (bspgen); no effect elsewhere |
| `WIFI_RMT_ENABLE_WPA3_OWE_STA` | - | y | CP, TE, Core, A16, C3, P4, S3, Q, QP | no effect where no remote object is linked (every board but the Guition); there accepted, or set by bspgen |
| `WIFI_RMT_ENABLE_WPA3_SAE` | - | y | CP, TE, Core, A16, C3, P4, S3, Q, QP | no effect where no remote object is linked (every board but the Guition); there accepted, or set by bspgen |
| `WIFI_RMT_ENTERPRISE_SUPPORT` | - | y | CP, TE, Core, A16, C3, P4, S3, Q, QP | no effect where no remote object is linked (every board but the Guition); there accepted, or set by bspgen |
| `WIFI_RMT_ENT_FREE_DYNAMIC_BUFFER` | - | n | CP, TE, Core, A16, C3, P4, S3, Q, QP | no effect where no remote object is linked (every board but the Guition); there accepted, or set by bspgen |
| `WIFI_RMT_ESPNOW_MAX_ENCRYPT_NUM` | - | 7 | CP, TE, Core, A16, C3, P4, S3, Q, QP | no effect where no remote object is linked (every board but the Guition); there accepted, or set by bspgen |
| `WIFI_RMT_EXTRA_IRAM_OPT` | - | n | CP, TE, Core, A16, C3, S3, Q, QP | no effect where no remote object is linked (every board but the Guition); there accepted, or set by bspgen |
| `WIFI_RMT_EXTRA_IRAM_OPT` | - | y | P4 | no effect where no remote object is linked (every board but the Guition); there accepted, or set by bspgen |
| `WIFI_RMT_FTM_ENABLE` | - | n | P4 | no effect where no remote object is linked (every board but the Guition); there accepted, or set by bspgen |
| `WIFI_RMT_GCMP_SUPPORT` | - | n | P4 | no effect where no remote object is linked (every board but the Guition); there accepted, or set by bspgen |
| `WIFI_RMT_GMAC_SUPPORT` | - | y | CP, TE, Core, A16, C3, P4, S3, Q, QP | no effect where no remote object is linked (every board but the Guition); there accepted, or set by bspgen |
| `WIFI_RMT_IRAM_OPT` | - | y | CP, TE, Core, A16, C3, S3, Q, QP | no effect where no remote object is linked (every board but the Guition); there accepted, or set by bspgen |
| `WIFI_RMT_IRAM_OPT` | - | n | P4 | no effect where no remote object is linked (every board but the Guition); there accepted, or set by bspgen |
| `WIFI_RMT_MBEDTLS_CRYPTO` | - | y | CP, TE, Core, A16, C3, P4, S3, Q, QP | no effect where no remote object is linked (every board but the Guition); there accepted, or set by bspgen |
| `WIFI_RMT_MBEDTLS_TLS_CLIENT` | - | y | CP, TE, Core, A16, C3, P4, S3, Q, QP | no effect where no remote object is linked (every board but the Guition); there accepted, or set by bspgen |
| `WIFI_RMT_MBO_SUPPORT` | - | n | CP, TE, Core, A16, C3, P4, S3, Q, QP | no effect where no remote object is linked (every board but the Guition); there accepted, or set by bspgen |
| `WIFI_RMT_MGMT_SBUF_NUM` | - | 32 | CP, TE, Core, A16, C3, S3, Q, QP | no effect where no remote object is linked (every board but the Guition); there accepted, or set by bspgen |
| `WIFI_RMT_MGMT_SBUF_NUM` | - | 8 | P4 | no effect where no remote object is linked (every board but the Guition); there accepted, or set by bspgen |
| `WIFI_RMT_NAN_SYNC_ENABLE` | - | n | CP, TE, Core, A16, C3, S3, Q, QP | no effect where no remote object is linked (every board but the Guition); there accepted, or set by bspgen |
| `WIFI_RMT_NVS_ENABLED` | - | y | CP, TE, Core, A16, C3, P4, S3, Q, QP | no effect where no remote object is linked (every board but the Guition); there accepted, or set by bspgen |
| `WIFI_RMT_PASN_SUPPORT` | - | n | all | no effect where no remote object is linked (every board but the Guition); there accepted, or set by bspgen |
| `WIFI_RMT_PASSIVE_HIDDEN_AP_SUPPORT` | - | n | CP, TE, Core, A16, C3, P4, S3, Q, QP | no effect where no remote object is linked (every board but the Guition); there accepted, or set by bspgen |
| `WIFI_RMT_PRIVACY_ENHANCEMENTS_ENABLED` | - | n | all | no effect where no remote object is linked (every board but the Guition); there accepted, or set by bspgen |
| `WIFI_RMT_RX_BA_WIN` | - | 6 | CP, TE, Core, A16, C3, S3, Q, QP | no effect where no remote object is linked (every board but the Guition); there accepted, or set by bspgen |
| `WIFI_RMT_RX_IRAM_OPT` | - | y | CP, TE, Core, A16, C3, S3, Q, QP | no effect where no remote object is linked (every board but the Guition); there accepted, or set by bspgen |
| `WIFI_RMT_RX_IRAM_OPT` | - | n | P4 | no effect where no remote object is linked (every board but the Guition); there accepted, or set by bspgen |
| `WIFI_RMT_RX_MGMT_BUF_NUM_DEF` | - | 5 | CP, TE, Core, A16, C3, P4, S3, Q, QP | no effect where no remote object is linked (every board but the Guition); there accepted, or set by bspgen |
| `WIFI_RMT_SLP_BEACON_LOST_OPT` | - | n | CP, TE, Core, A16, C3, P4, S3, Q, QP | no effect where no remote object is linked (every board but the Guition); there accepted, or set by bspgen |
| `WIFI_RMT_SLP_DEFAULT_MAX_ACTIVE_TIME` | - | 10 | CP, TE, Core, A16, C3, P4, S3, Q, QP | no effect where no remote object is linked (every board but the Guition); there accepted, or set by bspgen |
| `WIFI_RMT_SLP_DEFAULT_MIN_ACTIVE_TIME` | - | 50 | CP, TE, Core, A16, C3, P4, S3, Q, QP | no effect where no remote object is linked (every board but the Guition); there accepted, or set by bspgen |
| `WIFI_RMT_SLP_DEFAULT_WAIT_BROADCAST_DATA_TIME` | - | 15 | CP, TE, Core, A16, C3, P4, S3, Q, QP | no effect where no remote object is linked (every board but the Guition); there accepted, or set by bspgen |
| `WIFI_RMT_SLP_IRAM_OPT` | - | n | CP, TE, Core, A16, C3, S3, Q, QP | no effect where no remote object is linked (every board but the Guition); there accepted, or set by bspgen |
| `WIFI_RMT_SLP_IRAM_OPT` | - | y | P4 | no effect where no remote object is linked (every board but the Guition); there accepted, or set by bspgen |
| `WIFI_RMT_SOFTAP_BEACON_MAX_LEN` | - | 752 | CP, TE, Core, A16, C3, P4, S3, Q, QP | no effect where no remote object is linked (every board but the Guition); there accepted, or set by bspgen |
| `WIFI_RMT_SOFTAP_SAE_SUPPORT` | - | y | CP, TE, Core, A16, C3, P4, S3, Q, QP | no effect where no remote object is linked (every board but the Guition); there accepted, or set by bspgen |
| `WIFI_RMT_SOFTAP_SUPPORT` | - | y | CP, TE, Core, A16, C3, P4, S3, Q, QP | no effect where no remote object is linked (every board but the Guition); there accepted, or set by bspgen |
| `WIFI_RMT_STATIC_RX_BUFFER_NUM` | - | 10 | CP, TE, Core, A16, C3, S3, Q, QP | no effect where no remote object is linked (every board but the Guition); there accepted, or set by bspgen |
| `WIFI_RMT_STATIC_RX_BUFFER_NUM` | - | 4 | P4 | no effect where no remote object is linked (every board but the Guition); there accepted, or set by bspgen |
| `WIFI_RMT_STATIC_RX_MGMT_BUFFER` | - | y | CP, TE, Core, A16, C3, P4, S3, Q, QP | no effect where no remote object is linked (every board but the Guition); there accepted, or set by bspgen |
| `WIFI_RMT_STATIC_TX_BUFFER` | - | n | CP, TE, Core, A16, C3, P4, S3, Q, QP | no effect where no remote object is linked (every board but the Guition); there accepted, or set by bspgen |
| `WIFI_RMT_STA_DISCONNECTED_PM_ENABLE` | - | y | CP, TE, Core, A16, C3, P4, S3, Q, QP | no effect where no remote object is linked (every board but the Guition); there accepted, or set by bspgen |
| `WIFI_RMT_SUITE_B_192` | - | n | P4 | no effect where no remote object is linked (every board but the Guition); there accepted, or set by bspgen |
| `WIFI_RMT_TASK_PINNED_TO_CORE_0` | - | y | CP, TE, Core, A16, C3, S3, Q, QP | no effect where no remote object is linked (every board but the Guition); there accepted, or set by bspgen |
| `WIFI_RMT_TASK_PINNED_TO_CORE_1` | - | n | CP, TE, Core, A16, C3, S3, Q, QP | no effect where no remote object is linked (every board but the Guition); there accepted, or set by bspgen |
| `WIFI_RMT_TX_BA_WIN` | - | 6 | CP, TE, Core, A16, C3, S3, Q, QP | no effect where no remote object is linked (every board but the Guition); there accepted, or set by bspgen |
| `WIFI_RMT_TX_BUFFER_TYPE` | - | 1 | CP, TE, Core, A16, C3, P4, S3, Q, QP | no effect where no remote object is linked (every board but the Guition); there accepted, or set by bspgen |
| `WIFI_RMT_TX_HETB_QUEUE_NUM` | - | 3 | P4 | no effect where no remote object is linked (every board but the Guition); there accepted, or set by bspgen |
| `WIFI_RMT_WAPI_PSK` | - | n | CP, TE, Core, A16, C3, P4, S3, Q, QP | no effect where no remote object is linked (every board but the Guition); there accepted, or set by bspgen |
| `WIFI_RMT_WPA3_COMPATIBLE_SUPPORT` | - | y | CP, TE, Core, A16, C3, P4, S3, Q, QP | no effect where no remote object is linked (every board but the Guition); there accepted, or set by bspgen |
| `WIFI_RMT_WPS_PASSPHRASE` | - | n | CP, TE, Core, A16, C3, P4, S3, Q, QP | no effect where no remote object is linked (every board but the Guition); there accepted, or set by bspgen |
| `WIFI_RMT_WPS_RECONNECT_ON_FAIL` | - | n | CP, TE, Core, A16, C3, P4, S3, Q, QP | no effect where no remote object is linked (every board but the Guition); there accepted, or set by bspgen |
| `WIFI_RMT_WPS_SOFTAP_REGISTRAR` | - | n | CP, TE, Core, A16, C3, P4, S3, Q, QP | no effect where no remote object is linked (every board but the Guition); there accepted, or set by bspgen |
| `WIFI_RMT_WPS_STRICT` | - | n | CP, TE, Core, A16, C3, P4, S3, Q, QP | no effect where no remote object is linked (every board but the Guition); there accepted, or set by bspgen |
| `WPA_MBEDTLS_CRYPTO` | - | y | P4 | no effect: 6.1 offers the remote radio on every P4; this board declares none and links no WiFi object |
| `WPA_MBEDTLS_TLS_CLIENT` | - | y | P4 | no effect: 6.1 offers the remote radio on every P4; this board declares none and links no WiFi object |
