# WiFi blob inventory and RAM baseline

What the Espressif WiFi blob asks of its surroundings, and what DuneOS links around it today.
Policy: [ADR 078](../docs/adr/078-third-party-stacks.md), class B. Spec:
`specs/SPEC-wifi-blob-01-blob-only-wifi.md`. Manifest: `third_party/DEPENDENCIES.yaml`.

Regenerate a table with `python3 tools/dbt.py deps report --board <board>` after
`python3 tools/dbt.py flash kernel --build-only` for that board.

## Static sizes, m5stack-cardputer (ESP32-S3, kernel image `duneos.bin` 0x10e2f0 B)

| Archive | flash | DRAM | IRAM |
| --- | ---: | ---: | ---: |
| `libesp_wifi.a` | 2518 | 486 | 297 |
| `libesp_event.a` | 2801 | 4 | 0 |
| `libnvs_flash.a` | 15788 | 24 | 0 |
| `libesp_netif.a` | 0 | 0 | 0 |
| `libesp_phy.a` | 3025 | 52 | 284 |
| `libesp_coex.a` | 189 | 0 | 122 |
| `libwpa_supplicant.a` | 74434 | 1338 | 0 |
| `libtfpsacrypto.a` | 35741 | 468 | 80 |
| `liblwip.a` | 73899 | 2084 | 0 |
| `libcore.a` | 295 | 9 | 0 |
| `libespnow.a` | 0 | 3 | 0 |
| `libnet80211.a` | 153877 | 8623 | 0 |
| `libphy.a` | 27916 | 3276 | 5061 |
| `libpp.a` | 59622 | 3874 | 830 |

`libesp_wifi.a` wrapper objects (0 bytes in the ESP32-S3 images since the adapter; the plain ESP32 keeps them):

| Object | flash | DRAM | IRAM |
| --- | ---: | ---: | ---: |
| `wifi_init` | 701 | 1 | 0 |
| `esp_adapter` | 854 | 485 | 297 |
| `wifi_default` | 0 | 0 | 0 |
| `wifi_netif` | 0 | 0 | 0 |

## External imports of the five blob archives (CardPuter)

| Group | Count | Notes |
| --- | ---: | --- |
| libc / libgcc | 28 | `memcpy`, `memset`, `strlen`, `sprintf`, `puts`, `free`, soft-float and 64-bit division helpers |
| ROM-resolved | 65 | `ets_delay_us`, the `g_*_ptr` tables of the ROM WiFi core, `phy_get_romfuncs` |
| adapter table | 1 | `g_osi_funcs_p`, a `wifi_osi_funcs_t` of 122 function-pointer members, every target's `#if` branch counted, plus `_version` and `_magic` (adapter version 0x8) |
| SDK source | 23 | `WIFI_EVENT`, the mesh hooks, `*_printf`, `phy_enter_critical`/`phy_exit_critical`, `coex_pti_print`, `hexstr2bin`, `regdomain_table`, `regulatory_data` |

## Other boards

- lilygo-t-embed-cc1101: pending: needs a build of that board (`dbt deps report --board lilygo-t-embed-cc1101`).
- m5stack-core: pending: needs a build of that board (`dbt deps report --board m5stack-core`).

The report reads the board's own build directory, so a build of each is its precondition.

## NVS keys and event ids seen with the tracing build

Not recorded yet. The tracing build is selected at CMake configure time by setting
`DUNEOS_WIFI_BLOB_TRACE=1` in the environment (`arch/xtensa_esp32s3/arch.cmake`,
`arch/xtensa_esp32s3/hal/wifi_blob_trace.c`); no shipped profile sets it. Its output is read from a
CardPuter run and pasted here.

## Hosted path

The Guition JC4880P443C speaks to its ESP32-C6 itself (`src/drivers/net/hosted`): no blob, no
esp_hosted, no `esp_event`.

## RAM baseline

`tests/board/wifi-blob.yaml` is run per board with `dbt shell script tests/board/wifi-blob.yaml --usb <port>`
(CardPuter `3-2`, T-Embed `3-4`, M5Stack Core `/dev/ttyUSB0`). `GATEWAY` in the script is replaced by
the board's gateway first. INTERNAL free and largest block, bytes:

| Board | idle | after WiFi init | after `iw reconnect` + address | after `ping <gateway> 5` |
| --- | --- | --- | --- | --- |
| m5stack-cardputer | pending board run | pending board run | pending board run | pending board run |
| lilygo-t-embed-cc1101 | pending board run | pending board run | pending board run | pending board run |
| m5stack-core | pending board run | pending board run | pending board run | pending board run |

## The adapter against ESP-IDF's wrapper

| Static sizes, bytes | flash | IRAM | `.data` + `.bss` | heap start |
| --- | ---: | ---: | ---: | ---: |
| m5stack-cardputer | -5800 | -636 | +28 | 480 lower |
| lilygo-t-embed-cc1101 | -6284 | -636 | +20 | 496 lower |

`libesp_event.a`, `libesp_coex.a` and the four wrapper objects put 0 bytes in either image; `libesp_wifi.a` keeps
967 B of flash, its log functions and the regulatory table. `libnvs_flash.a` stays until the next stage.

`MemFreeBytes` along `tests/board/wifi-blob.yaml`, the wrapper built with `DUNEOS_HAL_WIFI_BACKEND=idf`:

| m5stack-cardputer | rest | up | joined | first ping | 10 cycles | released | 5 access points |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| DuneOS's adapter | 157656 | 119148 | 118520 | 115892 | 115872 | 154248 | 153956 |
| ESP-IDF's wrapper | 157104 | 117380 | 116752 | 114124 | 114140 | 153656 | 153380 |

lilygo-t-embed-cc1101: pending board run.

## ESP-IDF 6.1.1

`ESP_WIFI_OS_ADAPTER_VERSION` is 0x9 (0x8 in 6.0.1); on the S3 and the ESP32 two members are renamed
(`_wifi_apb80m_*` become `_wifi_pm_sleep_lock_*`) and none is added, so the member count of the table
is unchanged. `esp_phy_modem_init/deinit` take an argument and the WiFi task stack size is a field of
`wifi_init_config_t`. The commits of the WiFi, PHY and coexistence libraries are in
`third_party/DEPENDENCIES.yaml`; `dbt deps --check` refuses a tree that differs.
