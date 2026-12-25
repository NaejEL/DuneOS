# Network RAM ledger (NET-RAM-01)

Engineering record of what the network stack costs in internal RAM, per board, with the
procedure that produced each figure. The figures live in `boards/<board>/ram_budget.yaml`
(`network:` section); the table below is generated from them by
`python3 tools/dbt.py ram-ledger table` and a test keeps the two identical. Product-facing
description: `docs/dev/network-memory.md`.

Spec: `specs/SPEC-net-ram-01-network-ram-ledger.md`.

Names: the figures below were measured when the WiFi daemon was `wifi_daemon` and the state files lived in `/tmp/state/`; they are now `wpa_supplicant` and `/run/` (the ledger record is `/run/netmem`). The measurements keep their wording.

The `m5stack-core` `network.static` rows are `map` rows, read from the kernel built at commit
4760078f on ESP-IDF 6.1.1 (`python3 tools/dbt.py ram-ledger static --board m5stack-core`, 2026-12-24). The AC16 builds of
the boards nobody measures (Guition, kincony) are left to CI, which does not build the `--net-tune` probe
variant. The
`CONFIG_LWIP_STATS=y` half of AC8 (the `--net-tune` probe variant's sdkconfig) is unrecorded: CI
never builds that variant and no probe build has been run, so it needs a probe build and a grep of
its sdkconfig.

## Procedure

1. Static cost: build the kernel, then `python3 tools/dbt.py ram-ledger static --board <board> --check`
   attributes the linker map to the components of `tools/dbt/net_ram_components.yaml`.
2. Cost per mode and per unit: `tests/board/net_ram_baseline.yaml`, `net_ram_units.yaml` and
   `net_ram_peer.yaml` read `/run/netmem` and `free` on the board (the kernel's `netmem` table
   records the free heap before and after every bring-up step).
3. Calibration: a build with the lwIP statistics overlay,
   `python3 tools/dbt.py flash kernel --build-only --net-tune probe`, cross-checks the per-unit
   figures. The overlay `kconfig/sdkconfig.net-ram-probe`, verbatim:

```
# NET-RAM-01 calibration overlay — NOT a shipped configuration.
# Applied after sdkconfig.defaults and the board fragment only when DUNEOS_NET_RAM_PROBE=1 is set
# (platform/esp_idf/setup.cmake), which `python3 tools/dbt.py flash kernel --build-only --net-tune probe`
# does in its own build directory, build-<board>.net-probe/. project/net-ram-ledger.md quotes this
# file verbatim and has the procedure.

# lwIP statistics. LWIP_STATS turns on the memp, mem and pbuf counters (lwIP's MEMP_STATS and
# MEM_STATS default to it), which cross-check the per-unit figures of the ledger.
CONFIG_LWIP_STATS=y
```

4. Sizing variants: `python3 tools/dbt.py flash kernel --net-tune <variant>` builds a variant of the
   fragments in `tests/board/net_tune/` in `build-<board>.net-<variant>/`;
   `tests/board/net_ram_tune.yaml` measures it. Variants: baseline, dyn_rx_4, dyn_rx_16,
   static_rx_2, dyn_tx_4, cache_tx_4, tcp_win_1440, tcp_win_5760, max_sockets_4,
   tcpip_stack_minus_1k, stations_1, stations_2, ampdu_rx_on. A value ESP-IDF refuses is
   recorded as "refused by Kconfig" with its message. ESP-IDF does not fail the build on such a
   value: it drops or clamps it, so the build record below compares each overlay value with the
   resulting `build-<board>.net-<variant>/sdkconfig`.

   Build record (AC13, CardPuter, 2026-12-20, `flash kernel --build-only --net-tune <variant>`,
   exit 0 for all 13; the default `build-m5stack-cardputer/sdkconfig` was not rewritten, its
   modification time precedes every variant build): every overlay value reached its
   `sdkconfig` except two. `cache_tx_4`: refused by Kconfig, `CONFIG_ESP_WIFI_CACHE_TX_BUFFER_NUM`
   is absent from the resulting `sdkconfig` (the symbol is not offered by this build's Kconfig; the
   baseline build lacks it too), so the variant is the baseline on this board.
   `tcp_win_1440`: refused by Kconfig, `LWIP_TCP_WND_DEFAULT` and `LWIP_TCP_SND_BUF_DEFAULT` fell to
   5760 (the symbol range starts above 1440), so this variant is `tcp_win_5760` on this board.
   The M5Stack Core, T-Embed and Guition builds of the variants could not be made without
   rewriting `.duneos_board`, which this delivery's builders may not touch; they stay open.

## Measurement status

The board runs (AC17 baseline ledger, AC18 per-unit figures, AC19 tuning table, AC21 LEG-37
for changed defaults; AC20, the script safety audit, is a host test and is delivered) are pending: the scripts exist, no board was touched. Every figure below
with source `estimate` is a reading to be replaced by a measurement; the `measured` figures
(station mode on the CardPuter, T-Embed and Guition) predate this ledger and keep their own
date and commit.

## Table

<!-- ram-ledger:table:begin -->

#### Static internal RAM, bytes (DRAM .data + .bss, IRAM)

| Board | Component | DRAM | IRAM | Source | Date | Commit or basis |
| --- | --- | --- | --- | --- | --- | --- |
| m5stack-cardputer | wifi_blob | 18247 | 6727 | map | 2026-12-24 | 4760078f |
| m5stack-cardputer | esp_wifi | 486 | 305 | map | 2026-12-24 | 4760078f |
| m5stack-cardputer | lwip | 2084 | 0 | map | 2026-12-24 | 4760078f |
| m5stack-cardputer | dhcps_glue | 136 | 0 | map | 2026-12-24 | 4760078f |
| m5stack-cardputer | esp_netif | 0 | 0 | map | 2026-12-24 | 4760078f |
| m5stack-cardputer | esp_event | 4 | 0 | map | 2026-12-24 | 4760078f |
| m5stack-cardputer | duneos_wifi_driver | 308 | 0 | map | 2026-12-24 | 4760078f |
| m5stack-cardputer | netdev_registry | 1015 | 0 | map | 2026-12-24 | 4760078f |
| m5stack-cardputer | socket_vfs_bridge | 216 | 0 | map | 2026-12-24 | 4760078f |
| m5stack-cardputer | lwip_start | 0 | 0 | map | 2026-12-24 | 4760078f |
| m5stack-cardputer | soft_ap | 6 | 0 | map | 2026-12-24 | 4760078f |
| m5stack-cardputer | netmem_ledger | 340 | 0 | map | 2026-12-24 | 4760078f |
| m5stack-cardputer | tls_session | 40960 | - | estimate | 2026-12-20 | mbedTLS session: two 16 KiB record buffers plus handshake state, the usual ESP-IDF figure (about 40 KiB); the TLS spec measures it |
| m5stack-cardputer | mdns | 8192 | - | estimate | 2026-12-20 | ESP-IDF mdns component: a 4 KiB task stack plus its tables; unmeasured, the mDNS spec measures it |
| m5stack-cardputer | net_svc_daemons | 10240 | - | estimate | 2026-12-20 | 8-12 KiB per daemon, kernel side, from specs/SPEC-net-svc-01; NET-SVC-01 measures it |
| m5stack-cardputer | httpd_connection | 0 | - | estimate | 2026-12-20 | the kernel side of one httpd connection is the tcp_connection per-unit figure; the buffers are in the app's own pool |
| m5stack-core | wifi_blob | 18146 | 11490 | map | 2026-12-24 | 4760078f |
| m5stack-core | esp_wifi | 494 | 311 | map | 2026-12-24 | 4760078f |
| m5stack-core | lwip | 2084 | 0 | map | 2026-12-24 | 4760078f |
| m5stack-core | dhcps_glue | 136 | 0 | map | 2026-12-24 | 4760078f |
| m5stack-core | esp_netif | 0 | 0 | map | 2026-12-24 | 4760078f |
| m5stack-core | esp_event | 4 | 0 | map | 2026-12-24 | 4760078f |
| m5stack-core | duneos_wifi_driver | 308 | 0 | map | 2026-12-24 | 4760078f |
| m5stack-core | netdev_registry | 1015 | 0 | map | 2026-12-24 | 4760078f |
| m5stack-core | socket_vfs_bridge | 216 | 0 | map | 2026-12-24 | 4760078f |
| m5stack-core | lwip_start | 0 | 0 | map | 2026-12-24 | 4760078f |
| m5stack-core | soft_ap | 6 | 0 | map | 2026-12-24 | 4760078f |
| m5stack-core | netmem_ledger | 340 | 0 | map | 2026-12-24 | 4760078f |
| m5stack-core | tls_session | 40960 | - | estimate | 2026-12-20 | mbedTLS session: two 16 KiB record buffers plus handshake state, the usual ESP-IDF figure (about 40 KiB); the TLS spec measures it |
| m5stack-core | mdns | 8192 | - | estimate | 2026-12-20 | ESP-IDF mdns component: a 4 KiB task stack plus its tables; unmeasured, the mDNS spec measures it |
| m5stack-core | net_svc_daemons | 10240 | - | estimate | 2026-12-20 | 8-12 KiB per daemon, kernel side, from specs/SPEC-net-svc-01; NET-SVC-01 measures it |
| m5stack-core | httpd_connection | 0 | - | estimate | 2026-12-20 | the kernel side of one httpd connection is the tcp_connection per-unit figure; the buffers are in the app's own pool |

#### Modes: internal bytes held, largest block left, returned on teardown and permanent

| Board | Mode | Held | Largest left | Returned on teardown | Permanent | Source | Date | Commit or basis |
| --- | --- | --- | --- | --- | --- | --- | --- | --- |
| guition-jc4880p443c | sta | 46540 | 360448 | - | - | measured | 2026-12-19 | 8eccd099 |
| guition-jc4880p443c | ap | 62924 | - | - | - | estimate | 2026-12-20 | sta 46540 B (measured) + the provisional AP increment WIFI_AP_MIN_FREE_INTERNAL 16384 B of drv_wifi.c; the hosted radio has no soft-AP run recorded |
| guition-jc4880p443c | apsta | 62924 | - | - | - | estimate | 2026-12-20 | sta 46540 B (measured) + the provisional AP increment WIFI_AP_MIN_FREE_INTERNAL 16384 B of drv_wifi.c; the hosted radio has no soft-AP run recorded |
| lilygo-t-embed-cc1101 | sta | 51164 | 53248 | - | - | measured | 2026-12-16 | bffeb6ff |
| lilygo-t-embed-cc1101 | ap | 67548 | - | - | - | estimate | 2026-12-20 | sta 51164 B (measured) + the provisional AP increment WIFI_AP_MIN_FREE_INTERNAL 16384 B of drv_wifi.c; no soft-AP run has been recorded on this board |
| lilygo-t-embed-cc1101 | apsta | 67548 | - | - | - | estimate | 2026-12-20 | sta 51164 B (measured) + the provisional AP increment WIFI_AP_MIN_FREE_INTERNAL 16384 B of drv_wifi.c; no soft-AP run has been recorded on this board |
| m5stack-cardputer | sta | 41304 | 31744 | 30772 | 10532 | measured | 2026-12-20 | 5937e080 |
| m5stack-cardputer | ap | 41136 | 79872 | 30604 | 10532 | measured | 2026-12-24 | 54b86363 |
| m5stack-cardputer | apsta | 54400 | - | 43868 | 10532 | measured | 2026-12-20 | 5937e080 |
| m5stack-core | sta | 57544 | 16384 | 46644 | 10900 | measured | 2026-12-21 | 6d6dd330 |
| m5stack-core | ap | 52704 | 21504 | 41804 | 10900 | measured | 2026-12-21 | 6d6dd330 |
| m5stack-core | apsta | 50176 | 21504 | 39276 | 10900 | estimate | 2026-12-20 | the caller's reading: ~67.5 KB idle minus ~18.5 KB with the soft-AP up = ~49 KB; the board run of 2026-12-21 could not measure it: with the soft-AP up and wifi_daemon resident 5436 B were left and `iw join` could not load (alloc failed: relocation chunk 1020 B, heap largest 608 B), so no station joined beside the AP |

#### Permanent: what stopping WiFi does not return, bytes

| Board | Part | Bytes | Source | Date | Commit or basis |
| --- | --- | --- | --- | --- | --- |
| m5stack-cardputer | lwip_tcpip_thread | 4016 | measured | 2026-12-20 | 5937e080 |
| m5stack-cardputer | nvs_and_event_loop | 5292 | measured | 2026-12-20 | 5937e080 |
| m5stack-cardputer | supervisor_app_slots | 1224 | computed | 2026-12-20 | 5937e080 |
| m5stack-core | lwip_tcpip_thread | 4036 | measured | 2026-12-21 | 6d6dd330 |
| m5stack-core | nvs_and_event_loop | 6864 | measured | 2026-12-21 | 6d6dd330 |

#### Per unit, bytes

| Board | Unit | Bytes | Source | Date | Commit or basis |
| --- | --- | --- | --- | --- | --- |
| m5stack-cardputer | udp_socket | 384 | estimate | 2026-12-20 | lwIP netconn + UDP pcb + two mailboxes, about 100 + 70 + 2 x 6 x 4 B and the sys_mbox/sys_sem objects; calibrate with the probe build |
| m5stack-cardputer | tcp_socket | 512 | estimate | 2026-12-20 | lwIP netconn + TCP pcb + three mailboxes (accept 6, recv 6), about 100 + 200 + mailboxes; calibrate with the probe build |
| m5stack-cardputer | tcp_connection | 6144 | estimate | 2026-12-20 | TCP_WND 2880 + TCP_SND_BUF 2880 (sdkconfig.defaults) plus a segment queue, upper bound |
| m5stack-cardputer | ap_station | 2048 | estimate | 2026-12-20 | one hostap station entry, its DHCP lease and one set of PTK/GTK keys, rounded up |
| m5stack-cardputer | shell_job | 1304 | computed | 2026-12-23 | 885dd931 |
| m5stack-cardputer | in_flight | 25600 | computed | 2026-12-20 | 96e9f731 |
| m5stack-core | udp_socket | 384 | estimate | 2026-12-20 | lwIP netconn + UDP pcb + two mailboxes, about 100 + 70 + 2 x 6 x 4 B and the sys_mbox/sys_sem objects; calibrate with the probe build |
| m5stack-core | tcp_socket | 512 | estimate | 2026-12-20 | lwIP netconn + TCP pcb + three mailboxes (accept 6, recv 6), about 100 + 200 + mailboxes; calibrate with the probe build |
| m5stack-core | tcp_connection | 720 | measured | 2026-12-21 | 6d6dd330 |
| m5stack-core | ap_station | 2048 | estimate | 2026-12-20 | one hostap station entry, its DHCP lease and one set of PTK/GTK keys, rounded up |
| m5stack-core | shell_job | 1304 | computed | 2026-12-23 | 885dd931 |
| m5stack-core | in_flight | 25600 | computed | 2026-12-20 | 8ea19e72 |

#### Floor that must remain with the declared network up

| Board | Floor | Bytes | Source | Date | Commit or basis |
| --- | --- | --- | --- | --- | --- |
| m5stack-core | idle_free_min | 98304 | computed | 2026-12-20 | d92e1d50 |
| m5stack-core | sta_free_min | 33792 | computed | 2026-12-20 | d92e1d50 |
| m5stack-core | sta_largest_min | 16384 | computed | 2026-12-20 | d92e1d50 |
| m5stack-core | bala_remote_free_min | 32768 | computed | 2026-12-21 | 82532ad8 |
| m5stack-core | bala_remote_largest_min | 16384 | computed | 2026-12-21 | 82532ad8 |

#### Dynamic part in PSRAM

| Board | Component | In PSRAM | Source | Date | Commit or basis |
| --- | --- | --- | --- | --- | --- |
| guition-jc4880p443c | wifi_blob | unknown | estimate | 2026-12-20 | not measured on a PSRAM board: whether ESP-IDF puts this component's dynamic part in PSRAM is read from a board run, not assumed |
| guition-jc4880p443c | esp_wifi | unknown | estimate | 2026-12-20 | not measured on a PSRAM board: whether ESP-IDF puts this component's dynamic part in PSRAM is read from a board run, not assumed |
| guition-jc4880p443c | lwip | unknown | estimate | 2026-12-20 | not measured on a PSRAM board: whether ESP-IDF puts this component's dynamic part in PSRAM is read from a board run, not assumed |
| guition-jc4880p443c | dhcps_glue | unknown | estimate | 2026-12-20 | not measured on a PSRAM board: whether ESP-IDF puts this component's dynamic part in PSRAM is read from a board run, not assumed |
| guition-jc4880p443c | esp_netif | unknown | estimate | 2026-12-20 | not measured on a PSRAM board: whether ESP-IDF puts this component's dynamic part in PSRAM is read from a board run, not assumed |
| guition-jc4880p443c | esp_event | unknown | estimate | 2026-12-20 | not measured on a PSRAM board: whether ESP-IDF puts this component's dynamic part in PSRAM is read from a board run, not assumed |
| guition-jc4880p443c | duneos_wifi_driver | unknown | estimate | 2026-12-20 | not measured on a PSRAM board: whether ESP-IDF puts this component's dynamic part in PSRAM is read from a board run, not assumed |
| guition-jc4880p443c | netdev_registry | unknown | estimate | 2026-12-20 | not measured on a PSRAM board: whether ESP-IDF puts this component's dynamic part in PSRAM is read from a board run, not assumed |
| guition-jc4880p443c | socket_vfs_bridge | unknown | estimate | 2026-12-20 | not measured on a PSRAM board: whether ESP-IDF puts this component's dynamic part in PSRAM is read from a board run, not assumed |
| guition-jc4880p443c | lwip_start | unknown | estimate | 2026-12-20 | not measured on a PSRAM board: whether ESP-IDF puts this component's dynamic part in PSRAM is read from a board run, not assumed |
| guition-jc4880p443c | soft_ap | unknown | estimate | 2026-12-20 | not measured on a PSRAM board: whether ESP-IDF puts this component's dynamic part in PSRAM is read from a board run, not assumed |
| guition-jc4880p443c | netmem_ledger | unknown | estimate | 2026-12-20 | not measured on a PSRAM board: whether ESP-IDF puts this component's dynamic part in PSRAM is read from a board run, not assumed |
| guition-jc4880p443c | tls_session | unknown | estimate | 2026-12-20 | not measured on a PSRAM board: whether ESP-IDF puts this component's dynamic part in PSRAM is read from a board run, not assumed |
| guition-jc4880p443c | mdns | unknown | estimate | 2026-12-20 | not measured on a PSRAM board: whether ESP-IDF puts this component's dynamic part in PSRAM is read from a board run, not assumed |
| guition-jc4880p443c | net_svc_daemons | unknown | estimate | 2026-12-20 | not measured on a PSRAM board: whether ESP-IDF puts this component's dynamic part in PSRAM is read from a board run, not assumed |
| guition-jc4880p443c | httpd_connection | unknown | estimate | 2026-12-20 | not measured on a PSRAM board: whether ESP-IDF puts this component's dynamic part in PSRAM is read from a board run, not assumed |
| lilygo-t-embed-cc1101 | wifi_blob | unknown | estimate | 2026-12-20 | not measured on a PSRAM board: whether ESP-IDF puts this component's dynamic part in PSRAM is read from a board run, not assumed |
| lilygo-t-embed-cc1101 | esp_wifi | unknown | estimate | 2026-12-20 | not measured on a PSRAM board: whether ESP-IDF puts this component's dynamic part in PSRAM is read from a board run, not assumed |
| lilygo-t-embed-cc1101 | lwip | unknown | estimate | 2026-12-20 | not measured on a PSRAM board: whether ESP-IDF puts this component's dynamic part in PSRAM is read from a board run, not assumed |
| lilygo-t-embed-cc1101 | dhcps_glue | unknown | estimate | 2026-12-20 | not measured on a PSRAM board: whether ESP-IDF puts this component's dynamic part in PSRAM is read from a board run, not assumed |
| lilygo-t-embed-cc1101 | esp_netif | unknown | estimate | 2026-12-20 | not measured on a PSRAM board: whether ESP-IDF puts this component's dynamic part in PSRAM is read from a board run, not assumed |
| lilygo-t-embed-cc1101 | esp_event | unknown | estimate | 2026-12-20 | not measured on a PSRAM board: whether ESP-IDF puts this component's dynamic part in PSRAM is read from a board run, not assumed |
| lilygo-t-embed-cc1101 | duneos_wifi_driver | unknown | estimate | 2026-12-20 | not measured on a PSRAM board: whether ESP-IDF puts this component's dynamic part in PSRAM is read from a board run, not assumed |
| lilygo-t-embed-cc1101 | netdev_registry | unknown | estimate | 2026-12-20 | not measured on a PSRAM board: whether ESP-IDF puts this component's dynamic part in PSRAM is read from a board run, not assumed |
| lilygo-t-embed-cc1101 | socket_vfs_bridge | unknown | estimate | 2026-12-20 | not measured on a PSRAM board: whether ESP-IDF puts this component's dynamic part in PSRAM is read from a board run, not assumed |
| lilygo-t-embed-cc1101 | lwip_start | unknown | estimate | 2026-12-20 | not measured on a PSRAM board: whether ESP-IDF puts this component's dynamic part in PSRAM is read from a board run, not assumed |
| lilygo-t-embed-cc1101 | soft_ap | unknown | estimate | 2026-12-20 | not measured on a PSRAM board: whether ESP-IDF puts this component's dynamic part in PSRAM is read from a board run, not assumed |
| lilygo-t-embed-cc1101 | netmem_ledger | unknown | estimate | 2026-12-20 | not measured on a PSRAM board: whether ESP-IDF puts this component's dynamic part in PSRAM is read from a board run, not assumed |
| lilygo-t-embed-cc1101 | tls_session | unknown | estimate | 2026-12-20 | not measured on a PSRAM board: whether ESP-IDF puts this component's dynamic part in PSRAM is read from a board run, not assumed |
| lilygo-t-embed-cc1101 | mdns | unknown | estimate | 2026-12-20 | not measured on a PSRAM board: whether ESP-IDF puts this component's dynamic part in PSRAM is read from a board run, not assumed |
| lilygo-t-embed-cc1101 | net_svc_daemons | unknown | estimate | 2026-12-20 | not measured on a PSRAM board: whether ESP-IDF puts this component's dynamic part in PSRAM is read from a board run, not assumed |
| lilygo-t-embed-cc1101 | httpd_connection | unknown | estimate | 2026-12-20 | not measured on a PSRAM board: whether ESP-IDF puts this component's dynamic part in PSRAM is read from a board run, not assumed |
| m5stack-cardputer | wifi_blob | no | computed | 2026-12-20 | 96e9f731 |
| m5stack-cardputer | esp_wifi | no | computed | 2026-12-20 | 96e9f731 |
| m5stack-cardputer | lwip | no | computed | 2026-12-20 | 96e9f731 |
| m5stack-cardputer | dhcps_glue | no | computed | 2026-12-20 | 96e9f731 |
| m5stack-cardputer | esp_netif | no | computed | 2026-12-20 | 96e9f731 |
| m5stack-cardputer | esp_event | no | computed | 2026-12-20 | 96e9f731 |
| m5stack-cardputer | duneos_wifi_driver | no | computed | 2026-12-20 | 96e9f731 |
| m5stack-cardputer | netdev_registry | no | computed | 2026-12-20 | 96e9f731 |
| m5stack-cardputer | socket_vfs_bridge | no | computed | 2026-12-20 | 96e9f731 |
| m5stack-cardputer | lwip_start | no | computed | 2026-12-20 | 96e9f731 |
| m5stack-cardputer | soft_ap | no | computed | 2026-12-20 | 96e9f731 |
| m5stack-cardputer | netmem_ledger | no | computed | 2026-12-20 | 96e9f731 |
| m5stack-cardputer | tls_session | no | computed | 2026-12-20 | 96e9f731 |
| m5stack-cardputer | mdns | no | computed | 2026-12-20 | 96e9f731 |
| m5stack-cardputer | net_svc_daemons | no | computed | 2026-12-20 | 96e9f731 |
| m5stack-cardputer | httpd_connection | no | computed | 2026-12-20 | 96e9f731 |
| m5stack-core | wifi_blob | no | computed | 2026-12-20 | 8ea19e72 |
| m5stack-core | esp_wifi | no | computed | 2026-12-20 | 8ea19e72 |
| m5stack-core | lwip | no | computed | 2026-12-20 | 8ea19e72 |
| m5stack-core | dhcps_glue | no | computed | 2026-12-20 | 8ea19e72 |
| m5stack-core | esp_netif | no | computed | 2026-12-20 | 8ea19e72 |
| m5stack-core | esp_event | no | computed | 2026-12-20 | 8ea19e72 |
| m5stack-core | duneos_wifi_driver | no | computed | 2026-12-20 | 8ea19e72 |
| m5stack-core | netdev_registry | no | computed | 2026-12-20 | 8ea19e72 |
| m5stack-core | socket_vfs_bridge | no | computed | 2026-12-20 | 8ea19e72 |
| m5stack-core | lwip_start | no | computed | 2026-12-20 | 8ea19e72 |
| m5stack-core | soft_ap | no | computed | 2026-12-20 | 8ea19e72 |
| m5stack-core | netmem_ledger | no | computed | 2026-12-20 | 8ea19e72 |
| m5stack-core | tls_session | no | computed | 2026-12-20 | 8ea19e72 |
| m5stack-core | mdns | no | computed | 2026-12-20 | 8ea19e72 |
| m5stack-core | net_svc_daemons | no | computed | 2026-12-20 | 8ea19e72 |
| m5stack-core | httpd_connection | no | computed | 2026-12-20 | 8ea19e72 |

#### Services: what an app that serves over the network costs, bytes

| Board | Service | Figure | Bytes | Source | Date | Commit or basis |
| --- | --- | --- | --- | --- | --- | --- |
| m5stack-core | bala_remote | static_app | 2698 | computed | 2026-12-21 | 6d6dd330 |
| m5stack-core | bala_remote | idle | 512 | estimate | 2026-12-20 | the remote listening with no client: one listening TCP socket, the tcp_socket per-unit figure (512 B). The server (2304 B) and the remote's state (about 700 B) come from bala's own pool, which bala reserves whether the remote runs or not. The AC20 board run (P2 minus P1) measures it |
| m5stack-core | bala_remote | one_client | 1024 | estimate | 2026-12-20 | idle plus one accepted connection held for the few ms of a request: the tcp_socket unit again (512 B); the segment buffers are the tcp_connection unit the profile's network.tcp_connections already charges. The AC20 board run (P3 minus P1) measures it |
| m5stack-core | bala_remote | driving | 2048 | estimate | 2026-12-20 | one client polling /s while another request is in flight on /c: the listener plus two accepted sockets (3 x 512 B) and the page stream's open file (512 B); the buffers are in the app's own pool. The AC20 board run (P4 minus P1) measures it |
| m5stack-core | bala_remote | budget | 16384 | estimate | 2026-12-20 | the owner's bound on the remote's peak increment over bala alone with the network up (specs/SPEC-bala-02-web-remote.md AC17); driving must stay under it |

#### Idle itemisation, m5stack-core (status: pending_board_run)

| Row | Bytes | Source | Date | Commit, basis or hook |
| --- | --- | --- | --- | --- |
| stock_boot_free | 279136 | measured | 2026-12-21 | 6d6dd330 |
| duneos_idle_free | 78968 | measured | 2026-12-21 | 6d6dd330 |
| kernel_static | 16814 | map | 2026-12-20 | DRAM .data+.bss of libduneos_kernel.a (17154 B) minus the netmem ledger's 340 B (own row), from the NET-RAM-03 branch map (the linker map of the m5stack-core kernel built from this branch, where the klog ring is in RTC SLOW and so not in the archive); the klog ring is not in it (own row); display_buffers' s_chunk (4096 B) is in it |
| app_arena | 65536 | computed | 2026-12-20 | CONFIG_DUNEOS_APP_ARENA_KB=64 (sdkconfig.defaults:131), halved only when DRAM is tight at boot; the AC15 region dump confirms; the 8192 B captured pool is carved inside it |
| exec_pool | 0 | measured | 2026-12-21 | NET-RAM-04: the pool is the IRAM-only range reserved from the heap (68832 B, boot log 'exec pool: iram-only 68832 B, dram 0 B'), so the 65536 B block the pool took from the 8-bit heap on 6d6dd330 is gone and nothing replaces it: `free` at idle on the M5 reads 'exec pool 42172 / 68832 used (iram-only 42172 / 68832, dram 0 / 0)' with the launcher resident. AC15 re-reads duneos_idle_free on this layout |
| display_buffers | 0 | computed | 2026-12-20 | drv_fb_st7789.c s_chunk (4096 B) is a static of libduneos_kernel.a, counted in kernel_static; no framebuffer is allocated |
| klog_ring | 0 | map | 2026-12-21 | 6d6dd330 |
| tmp_files | pending | pending | 2026-12-20 | AC15: free before and after the boot set's files, from the idle `free` |
| task_stacks | pending | pending | 2026-12-20 | AC15: `ps` stack sizes of the supervisor, duneos_pwr, input, main, IDLE x2, esp_timer, IPC x2 and each boot-set app at idle |
| freertos_idf_statics | 1112 | map | 2026-12-21 | DRAM .data+.bss of the DuneOS map outside libduneos_kernel.a (32376 B: the m5stack-core kernel built from this branch, build-m5stack-core/duneos.map) minus the stock netref map (31264 B: tools/netref/netref.py --board m5stack-core --mode sta --build-only, same ESP-IDF v6.0.1), summed per input archive; the larger ones are identical in both (libnet80211 11044, libpp 4275, libmesh 4156), the gap is liblwip +297, libfreertos +312 and the smaller IDF archives |
| iram_displaced_dram | pending | pending | 2026-12-20 | AC15: the region dump's IRAM-aliased regions against stock's |
| bt_controller | 0 | map | 2026-12-21 | 6d6dd330 |
| netmem_ledger | 340 | map | 2026-12-20 | 829a768c |
| heap_overhead | pending | pending | 2026-12-20 | AC15: the region dump's size minus free minus the listed allocations |
| unattributed | pending | pending | 2026-12-20 | AC15: stock_boot_free - duneos_idle_free - the consumers, at most 4096 B |

#### Reclaim levers, m5stack-core

| Lever | Bytes | Decision | Cost | Reason |
| --- | --- | --- | --- | --- |
| bt_controller_mem | 0 (map) | rejected | none: no build links BT (CONFIG_BT_ENABLED is unset) | nothing to release: with BT disabled the link starts DRAM at the BT controller's base (duneos.map _data_start 0x3ffb0000 = ORIGIN(dram0_0_seg), main 6d6dd330) and the probe build's region dump of 2026-12-21 puts the heap right after .bss (region 4 at 0x3ffbda80), so no BT memory is held out of the heap; esp_bt_controller_mem_release would only add the BT component to the link |
| app_arena | 0 (computed) | rejected | none: the arena stays 65536 B, the measured figure; snake and tetris keep the room they have | NET-RAM-04 Q7: the arena shrinks only by what Q6 frees inside it. task_stacks is adopted (uart_shell 20480 -> 11264 B, 9216 B freed inside the arena) and `dbt system size --profile m5stack-core-default` passes every M5 scenario with margins.arena 8192 (largest block, arena 11264 of 49152 B), so a 9216 B shrink would pass the gate. It is rejected because CONFIG_DUNEOS_APP_ARENA_KB is one global Kconfig (sdkconfig.defaults:131) with no per-board key: lowering it would shrink the CardPuter, T-Embed and kincony-A16 arenas too, whose stacks this decision did not measure, and a per-board key is outside this spec's scope |
| captured_pool | 8192 (computed) | rejected | none today | it is carved inside the app arena (CONFIG_DUNEOS_CAPTURED_POOL_KB 8), so it is not a second consumer; Q4 keeps it while the arena holds 4 times it |
| exec_pool | 0 (computed) | rejected | none: the pool is the measured IRAM-only figure, so a smaller one returns no 8-bit RAM, and an app whose code exceeds pool plus overflow is refused at load with ENOMEM | NET-RAM-04 Q7: the capacity is the IRAM-only range the HAL reserves at boot (68832 B on the shipped build, read from its boot log); the memory is useless for anything but code, so there is nothing to give back; `dbt system size` reads it as exec_pool with the overflow bound exec_overflow_max |
| task_stacks | 9216 (measured) | adopted | a stack too small overflows into the heap (LEG-37): uart_shell keeps 2048 B above the peak measured at the interpreter's nesting bound, the watchpoint and the canary stay on; wifi_daemon (peak 6784 B in a 10064 B stack, 8192 B of manifest plus its control block) is not lowered | NET-RAM-04 Q6 and the owner decision of cycle 1: uart_shell 20480 B -> 11264 B on the M5 Core (and kincony-A16, the other board that runs it, same code and compiler; no other board runs uart_shell). Measured peak 8688 B, headless on the M5 (`dbt shell script` after `reboot`, `ps` high-water mark): source once (6976 B), source then a function then $(...) (7760 B), three nested functions (8448 B), two nested $(...) under a function and a function under $(...) (no higher), and the 8688 B of a script whose inner command is not found (the error path is the deepest); peak + 2048 B = 10736 B, rounded up to 1024 B = 11264 B, which closes the 3083 B shortfall of `dbt system size` in the WiFi-up scenario. wifi_daemon: peak 6784 B reached at start and unchanged through a scan, a join that finds no peer, a disconnect, ifconfig wlan0 down and up and a stop; its association path was not run (the open peer network was not up on the bench), so its 8192 B stays as it was, 3280 B above the peak |
| iram_to_flash | 5496 (measured) | adopted | RAM-02: no IRAM ISR may call the heap and nothing reached with the flash cache disabled may sit in flash; the ISR-side code moved (ring buffer ISR functions, I2C master ISR handler, libc lock API; sdkconfig.defaults) was audited against every ESP_INTR_FLAG_IRAM handler and IRAM_ATTR function (ADR 008, RAM-04 addendum, pinned by test_ram04_iram.py), so a flash write cannot reach it | RAM-04: _iram_end falls from 0x4008f11c to 0x4008dba4 (5496 B, static build of m5stack-core), which grows the IRAM-only exec pool, not the heap. The WiFi blob's own 11453 B of IRAM (map) is not part of this and stays rejected: no Kconfig knob moves it and an ISR of the blob moved to flash would crash during a flash write (LittleFS, NVS) |
| rtc_memory | 16384 (computed) | adopted | the klog ring shrinks from 16384 B to 7680 B; RTC SLOW (8 KiB, reachable by both CPUs on the plain ESP32) also holds the liveness and TWDT records, and 284 B of it are left after the link (linker map) (the link fails on overflow); the ring now survives a warm reset | CONFIG_DUNEOS_KLOG_RING_RTC defaults on for IDF_TARGET_ESP32 as it did for the S3 (kernel Kconfig); the m5stack-core link fits, the ESP32-S3 boards are unchanged, and kincony-A16 (plain ESP32) gains the same bytes. It fits there for the same reason it fits here: the only RTC SLOW users in the tree are this ring, liveness_guard.c and the TWDT record, all kernel code common to both boards; kincony-A16 declares no ULP coprocessor, deep sleep or Bluetooth in board.yaml and its extra Ethernet driver places nothing in RTC memory, so its RTC SLOW map is the m5stack-core's and the 284 B margin holds; CI's kernel build matrix links it before merge |
| lazy_daemons | 0 (computed) | rejected | none | Q6: wifi_daemon (now wpa_supplicant; 12612 B resident) is already not in init_flash of m5stack-core-default, it starts with `wpa_supplicant &` or the wifi app; battery_daemon serves the battery state, and starting it on first use would change what the launcher shows |
| wifi_preflight_watermark | 12176 (computed) | adopted | a bring-up under a thinner margin: the pre-flight still refuses with ENOMEM and one klog_w, and the 8192 B margin covers the largest single allocation of the first bring-up measured on the CardPuter | The threshold is per board (board.yaml wifi_min_free_internal, bspgen DUNEOS_WIFI_MIN_FREE_INTERNAL). The CardPuter declares 44144 B = driver init 31936 + lwIP start 4016 (its netmem record, first bring-up of the boot) + 8192 margin (Q7), where it was measured. A board with no declared figure, this one included, keeps the kernel default 56320 B (WIFI_INIT_MIN_FREE_INTERNAL_DEFAULT): a lower figure with no measurement could let ESP-IDF abort mid-init. The M5 Core declares 42496 B = driver init 30268 + lwIP start 4036 (its netmem record on m5stack-core-netram, tests/board/net_ram_baseline.yaml, board run 2026-12-21, main 6d6dd330; the net_ram_m5.yaml run of the same day read 30276 + 4016) + 8192 margin. Every other board keeps the kernel default 56320 B (WIFI_INIT_MIN_FREE_INTERNAL_DEFAULT) until its own bring-up is measured. NET-RAM-04 AC7: the largest-block threshold is per board too (board.yaml wifi_min_largest_block, bspgen DUNEOS_WIFI_MIN_LARGEST_BLOCK), 16384 B here until the probe build's per-step largest allocation (netmem bring-up rows) sets it to that figure + 4096 B |
| kconfig_choices | 3372 (measured) | adopted | fewer receive buffers lower throughput; the M5's 30 s TCP send is measured at 44 kBps | NET-RAM-04 Q4: static_rx_2 leaves 24796 B free associated against 21424 B (+3372 B, tests/board/net_ram_tune.yaml, m5stack-core-netram, main 6d6dd330) and is the only variant whose 30 s TCP source completes, where the default and dyn_rx_4 (+0 B) stall; it is the board.yaml key wifi_static_rx_buffers: 2, which bspgen translates into sdkconfig.board (no raw kconfig: override); AC17 re-checks the transfer. CardPuter: static_rx_2 75560 B, dyn_rx_4 72268 B associated, so the CardPuter keeps its defaults |
| netmem_ledger_shipped | 340 (map) | rejected | the per-step record (/tmp/state/netmem, 336 B) that every NET-RAM board script and `free` read on the shipped kernel would be gone from a shipped build | 676 B (340 B of DRAM plus the 336 B file) against the measurement flow of AC16/AC17 on m5stack-core-netram, which runs the shipped kernel; the lever is closed by this decision |
| daemon_tmp_files | 4096 (computed) | rejected | a file created lazily cannot publish once WiFi is up (free internal RAM under tmpfs's chunk threshold): `iw scan` timed out for that reason | the daemon pre-creates its four files at start so each owns a 2 KiB chunk for its rewrites (RAM-02); dropping the scan and survey seeds would save 2 chunks |
| exec_pool_iram_only | 65536 (computed) | adopted | the IRAM-only memory accepts 32-bit access only, so the loader writes every code word with an aligned 32-bit store (exec_write.c); app .rodata and data stay in the 8-bit heap | NET-RAM-04 AC1: the pool is the IRAM-only range from the kernel's text to the D/IRAM alias (69344 B, 68832 B after the guard on the shipped build), reserved from the heap, instead of 65536 B of 8-bit DRAM (CONFIG_DUNEOS_EXEC_POOL_KB 64 on 6d6dd330); the 8-bit free RAM rises by that block |
| exec_staging | 47212 (computed) | adopted | none beyond the word-store loader: relocations that patch bytes are aligned 32-bit read-modify-writes (exec_write.c, test_exec_write) | NET-RAM-04 AC2: the plain ESP32 loader no longer allocates a DRAM buffer the size of the app's code (bala's .text + literals, 47212 B, against a 16384 B largest block beside the station); the figure is the largest transient it removed |
| bala_heap_size | pending | pending_board_run | a pool below the app's high-water makes its malloc fail; apps/user/bala/duneos.yaml heap_size changes only by this rule | NET-RAM-04 Q5: lower heap_size from 32768 B to the pool high-water of the BALA-02 Amendment C probe line over the 30 minute run plus max(25 %, 2048 B), only if that saves 4096 B or more; otherwise it stays 32768 B |
| remote_network_mode | 4840 (computed) | adopted | the phone must join the same network as the M5 (the station), so it keeps its usual network and internet only if that network is the one the M5 joins | NET-RAM-04 Q1: the remote is gated over the station through wifi_daemon; the station costs 57544 B (78968 to 21424 on 6d6dd330), the soft-AP 52704 B with ap_smoke alone, a gap of 4840 B in the AP's favour, 7 % of the 65536 B the exec pool returns; an AP-only remote needs an AP owner that is interim (ap_smoke) or proposed (ap_daemon) and bala may not call duneos_wifi_*; the soft-AP beside bala is measured and reported by AC22, not gated |
| dcache | 0 (computed) | rejected | none: nothing changes | the plain ESP32 has no CONFIG_ESP32S3_DATA_CACHE_* option; dcache_kb is an ESP32-S3 key that bspgen refuses on this target |

<!-- ram-ledger:table:end -->

## DuneOS against stock ESP-IDF

`tools/netref/` builds a stock ESP-IDF station firmware and a soft-AP firmware (open network, no saved
network), one per mode, with the lwIP, WiFi and netif Kconfig lines of DuneOS's `sdkconfig.defaults` and of
the board's `sdkconfig.board`, so the stacks differ in code and not in tuning. Each prints internal free and
largest block at boot, after `esp_netif_init`, after `esp_wifi_init`, with the link up, and after stop and
deinit. Both firmwares build for `esp32s3` (CardPuter) and `esp32` (M5Stack Core); the board run fills the
table (`python3 tools/netref/netref.py --board <board> --port <port>`). The cost is free before bring-up
minus free in the mode.

| Board | Mode | DuneOS cost | Stock cost | DuneOS largest | Stock largest | Returned: DuneOS | Returned: stock |
| --- | --- | --- | --- | --- | --- | --- | --- |
| m5stack-cardputer | sta | 41304 (wifi_daemon included; first bring-up of the boot: 38232 in the netmem rows) | 39668 | 31744 | 278528 | 111380 after stop (12628 below a fresh boot of 132216 with the /tmp files removed, 2026-12-21) | 28588 of 39668 (deinit leaves 11080 below boot) |
| m5stack-cardputer | ap | 54324 (wifi_daemon and ap_smoke included) | 41216 | 31744 | 278528 | as sta | 30084 of 41216 (deinit leaves 11132 below boot) |
| m5stack-core | sta | 57544 (wifi_daemon included; first bring-up 37132 in the netmem rows: driver init 30268, lwIP start 4036, attach 544, associated 2284) | 38112 | 16384 | 110592 | 58512 after stop with the /tmp files (66720 with them removed: 12248 below a fresh boot of 78968); after a stop that followed a soft-AP the largest block is 14336 B and the driver does not start again in that boot | 26500 of 38112 (deinit leaves 11612 below boot) |
| m5stack-core | ap | 52704 with ap_smoke alone (73532 with wifi_daemon beside it) | 39596 | 3712 (21504 with ap_smoke alone) | 110592 | as sta | 27956 of 39596 (deinit leaves 11640 below boot) |

Board run of 2026-12-21, `origin/main` 6d6dd330 (stock: `tools/netref` with the same lwIP, WiFi and netif
Kconfig lines; DuneOS: `cardputer-full`, `m5stack-core-default` and `m5stack-core-netram`). Stock internal
free and largest at its five points; the M5Stack Core figures are identical to those of 2026-12-20:

| Board | Mode | boot | after `esp_netif_init` | after `esp_wifi_init` | link up | after stop and deinit |
| --- | --- | --- | --- | --- | --- | --- |
| m5stack-cardputer | sta (joined the open `net-ram-peer`) | 361028 / 294912 | 351356 / 294912 | 323568 / 278528 | 321360 / 278528 | 349948 / 278528 |
| m5stack-cardputer | ap (open `net-ram-ref`) | 361028 / 294912 | 351356 / 294912 | 323488 / 278528 | 319812 / 278528 | 349896 / 278528 |
| m5stack-core | sta | 279136 / 147456 | 268960 / 139264 | 243388 / 114688 | 241024 / 110592 | 267524 / 110592 |
| m5stack-core | ap | 279136 / 147456 | 268960 / 139264 | 243304 / 114688 | 239540 / 110592 | 267496 / 110592 |

Attribution on the stock side: on the CardPuter `esp_netif_init` 9672 B, `esp_wifi_init` 27788 B (sta) /
27868 B (ap), the link 2208 B (sta) / 3676 B (ap); on the M5Stack Core `esp_netif_init` 10176 B,
`esp_wifi_init` 25572 B (sta) / 25656 B (ap), the link 2364 B (sta) / 3764 B (ap). After deinit about
11 KiB stay on both boards (the netif layer and the lwIP thread, which have no stop).

DuneOS on the M5Stack Core boots to 78968 B free on `m5stack-core-default` (73628 B on the probe build),
47104 B largest. The station starts beside the boot set with `run -b wifi_daemon` and `iw join --temp`,
holds its link for 10 minutes, and leaves 21424 B free and 16384 B largest. What it does not do:

- A 30 s TCP send to the peer stalls: `test_netmem` connects with 11740 B free and prints no `source`
  line in 90 s; the `static_rx_2` variant (3372 B more free) completes it at 44 kBps.
- With the soft-AP up beside `wifi_daemon`, 5436 B are left (3712 B largest) and no other command can
  load; `ap_smoke` alone leaves 26272 B and a station can fetch `GET /` from it.
- After a stop that followed a soft-AP, the largest block is 14336 B, under the 16 KiB start threshold,
  and every later start in that boot is refused (`wifi init deferred`, 8192-14336 B largest).

On the CardPuter a full stop leaves 12628 B below a fresh boot (132216 -> 119588, 2026-12-21), of which
10532 B are attributed (lwIP thread 4016 B, NVS and event loop 5292 B, two supervisor app slots 1224 B,
608 B each plus the 4 B heap header: the slot list grows to the peak concurrency of the run, 3 live slots
against 1) and 2096 B are open. Three more start/stop cycles lose 128, 92 and 76 B (296 B, against
3 x 108 B for the `wpa_cb` allocation that `esp_supplicant_deinit()` is read as never freeing).

## Tuning variants, board run of 2026-12-21

`tests/board/net_ram_tune.yaml` on each variant kernel (`flash kernel --net-tune <variant>`), main 6d6dd330,
peer T-Embed (`net-ram-peer`, `test_netmem sink`). Free and largest in bytes; the TCP source is 30 s to the
peer; the AP column is free with this board's own soft-AP up.

| Board | Variant | Associated free / largest | TCP source | Source low-water | AP free / largest |
| --- | --- | --- | --- | --- | --- |
| m5stack-cardputer | static_rx_2 | 75560 / 31744 | 70 kBps | 55548 | 62380 / 31744 |
| m5stack-cardputer | dyn_rx_4 | 72268 / 31744 | 69 kBps | 52060 | 59104 / 31744 |
| m5stack-core | default | 21424 / 16384 | stalls (no source line in 90 s) | 1092 | 5436 / 3712 (with wifi_daemon) |
| m5stack-core | static_rx_2 | 24796 / 20480 | 44 kBps | 3784 | not measured: `ap_smoke` refused with code 3 (the station address was still in 192.168.4.0/24 after `iw disconnect`) |
| m5stack-core | dyn_rx_4 | 21424 / 16384 | stalls (no source line in 90 s) | 908 | 5272 / 4864 (with wifi_daemon) |

The CardPuter default run of the same day (`net_ram_m5_transfer.yaml`) sent at 70 kBps. On the M5Stack
Core `static_rx_2` is the only variant measured that lets a transfer complete.

## M5 Core idle regression, attributed

The idle `free` of the M5Stack Core read 63300 B on the 2026-12-20 run against 66632 B on `521c137d`:
3332 B less. The `m5stack-core` kernel was built in scratch worktrees at `521c137d` and at this
branch's merge base with `origin/main` (`9d9e1a7e`, NET-RAM-01 merged), and the two linker maps compared
per archive on internal DRAM (`.data`, `.bss`, `.dram`, `.noinit`; `parse_map` of `tools/dbt/netledger.py`).
Total DRAM of the map: 67683 B then, 68227 B now, 544 B more.

| Archive | Member | Delta B | Before | After |
| --- | --- | --- | --- | --- |
| libduneos_kernel.a | netmem.c.obj (the netmem ledger's record) | +340 | 0 | 340 |
| libduneos_kernel.a | drv_klog.c.obj | +172 | 0 | 172 |
| libduneos_kernel.a | netdev.c.obj | +32 | 862 | 894 |

No other archive moved by 64 B or more (the ESP-IDF, lwIP and WiFi archives are byte-identical between the
two maps). The three members add up to the +544 B of the single archive that moved
(`libduneos_kernel.a` 32885 B to 33429 B). Of the 3332 B:

| Part | B |
| --- | --- |
| static, `libduneos_kernel.a` (above) | 544 |
| unattributed (runtime) | 2788 |

The 2788 B is not in any map: it is heap taken at boot. The published netmem record is one of its parts
(a 336 B file, created at full size on `/tmp` before the first network step), and the other apps and
services of the images between the two commits (61 commits) are the rest. A static map cannot split it;
the idle `free` of each commit on the board would. That run is not done here.

What is fixable: the netmem ledger costs 340 B of DRAM and a 336 B tmpfs file on every board, WiFi or not,
for a record only the measurement runs read. ROADMAP carries a row to compile it out of a shipped build
(NET-RAM-03).

## Recommendations

No default changes in this delivery. Reasons, figure by figure:

- Receive buffers (`ESP_WIFI_DYNAMIC_RX_BUFFER_NUM`, `ESP_WIFI_STATIC_RX_BUFFER_NUM`): measured on
  2026-12-21 (tuning table above). `static_rx_2` gives the M5Stack Core 3372 B and a transfer that
  completes, and costs the CardPuter nothing measurable (70 kBps either way); `dyn_rx_4` changes nothing
  on the Core. No default is changed by the board-run record: adopting `static_rx_2` on the Core is a
  board.yaml decision.
- Transmit buffers (`ESP_WIFI_DYNAMIC_TX_BUFFER_NUM`, `ESP_WIFI_CACHE_TX_BUFFER_NUM`): unmeasured, kept.
- TCP window and send buffer (`LWIP_TCP_WND_DEFAULT`, `LWIP_TCP_SND_BUF_DEFAULT`): the 2880 B pair
  is the per-connection estimate of the ledger; 1440 and 5760 are unmeasured, kept.
- `LWIP_MAX_SOCKETS`: unmeasured, kept.
- TCP/IP task stack: shrinking it risks a stack overflow and needs a board run first, kept.
- Soft-AP stations (`LWIP_DHCPS_MAX_STATION_NUM`, the HAL's `AP_MAX_CONNECTIONS`): both now follow the
  Kconfig value (4 today, unchanged); 1 and 2 are unmeasured, kept.
- AMPDU RX: PSRAM boards keep the current set unless measured.

Recommended set per board until the runs are recorded: the M5Stack Core and the CardPuter keep the
current set; the PSRAM boards (T-Embed, Guition) keep the current set.

## NET-SEND-01: the send low-water mark

ESP-IDF's lwIP is built with `TCP_SNDLOWAT` 0 (ADR 013 options record). It adds no resident byte: the change is a compare constant in `sent_tcp` and `lwip_netconn_do_writemore`, and `dbt ram-ledger static --check` must show the same `.data` and `.bss`. What can move is the in-flight peak of a sending connection: a sender that writes one small block per wake now fills the 2880 B buffer, where it used to keep one segment in flight. The simulation in the spec puts it at about 4680 B against 3104 B (64-bit host structures); senders that already fill the buffer with small blocks peak at 4624 B today. The board figures (`free` idle, eight open TCP sockets, one idle connection, `source-peak` for 1024 B in `fill`, `block` and `one`, both boards, before and after) are pending the orchestrator's run (`board-runs-pending.md`); `network.per_unit.in_flight` of each `ram_budget.yaml` follows if the measured peak moves.

## Kernel builds of the other boards

Built on 2026-12-21 from main 6d6dd330; DRAM `.dram0.data` + `.dram0.bss` of `duneos.elf` (`size -A`)
against main 922d905c, the commit before the NET-RAM-03 merge.

| Board | 922d905c | 6d6dd330 | Delta |
| --- | --- | --- | --- |
| m5stack-core | 69048 | 52640 | -16408 (`.dram0.bss`: the klog ring moved to RTC SLOW) |
| kincony-A16 | 67732 | 51324 | -16408 (`.dram0.bss`, the same ring) |
| m5stack-cardputer | 106960 | 106960 | 0 |
| lilygo-t-embed-cc1101 | 123056 | 123056 | 0 |
| guition-jc4880p443c | 56228 | 56228 | 0 |

No board loses static DRAM. The ESP32-S3 and ESP32-P4 images still changed (`.flash.text` +12 B on the
CardPuter, +240 B on the T-Embed, +270 B on the Guition). `python3 tools/dbt.py ram-ledger static --board
m5stack-cardputer --check` and `--board m5stack-core --check` pass on these maps.

## RAM-04: ISR code out of IRAM and the data cache, per board

Static figures from `build-<board>/duneos.elf` at `b3e6c31b` against the same tree with the `sdkconfig.defaults` lines of RAM-04 (ADR 008, RAM-04 addendum). The board runs of 2026-12-22 (spec AC1, AC11, AC13) decided the per-board levers: the CardPuter declares `dcache_kb: 16`, no board declares `flash_driver: rom` (every app loads ~60 % slower with it on the CardPuter).

Only the M5 Core's `ram_budget.yaml` has a `reclaim:` section (one entry per lever, checked by `dbt ram-ledger`), so only its rows are also there; the CardPuter and T-Embed rows below live in this table alone, and their `ram_budget.yaml` capacity figures (`internal_free_at_kernel_ready`, `wifi_baseline`) are not re-measured by RAM-04: they predate it and understate the free RAM it returns.

| Board | Lever | Bytes | Source | Decision | Basis |
| --- | --- | --- | --- | --- | --- |
| m5stack-cardputer | iram_to_flash | 6400 | static (map) | adopted | `.dram0.dummy` 47616 -> 41216 B (`.iram0.text` -6368 B); heap start 6400 B lower; board run AC11: free 132800 -> 139180 B (median of 3 boots) |
| m5stack-cardputer | dcache | 15924 | measured | adopted | `dcache_kb: 16`: free 139180 -> 155104 B over lever A' alone, launcher load 42167 us (AC13 gate 48408 us: pass) |
| lilygo-t-embed-cc1101 | iram_to_flash | 6400 | static (map) | adopted | `.dram0.dummy` 55040 -> 48640 B (`.iram0.text` -6324 B); board run AC11: free 241955 -> 248775 B |
| lilygo-t-embed-cc1101 | dcache | 0 | static | rejected | out of scope: its data cache also serves PSRAM (ADR 057) |
| m5stack-core | iram_to_flash | 5496 | static (measured) | adopted | `_iram_end` 0x4008f11c -> 0x4008dba4: the IRAM-only exec pool grows by 5488 B (68832 -> 74320 B on the board), not the heap; the WiFi blob's own 11453 B IRAM stays rejected |
| m5stack-core | dcache | 0 | static | rejected | the plain ESP32 has no data cache size option |

## RAM-05: the ESP32-S3's idle 48 KB, per board

ADR 008, RAM-05 addendum. Static cost, from the objects of the CardPuter build: `hal_heap_map.c` carries 9 B of `.bss` (12 B aligned) and `vfs_tmp.c` 16 B for the pool header, 28 B of `.dram0` in all; `.iram0.text` does not grow (no function is placed in IRAM). Largest free internal block of the branch prototype, in bytes (the board run of this spec replaces them):

| Board | State | Before | Prototype B |
| --- | --- | --- | --- |
| m5stack-cardputer | idle | 114688 | 143360 |
| m5stack-cardputer | AP up | 65536 | 108544 |
| m5stack-cardputer | AP down | 71680 | 114688 |
| m5stack-cardputer | station up | 62464 | 108544 |
| m5stack-cardputer | station down | 67584 | 114688 |
| lilygo-t-embed-cc1101 | any | not measured | PSRAM board: ESP-IDF's own map, no region taken (the 32 KB bank served first cost 3.4-4.0 kB of INTERNAL free) |
| m5stack-core, guition-jc4880p443c, kincony-A16 | any | unchanged | neither region exists: no effect expected |

INTERNAL free on the CardPuter drops by up to 16384 B (the 16 KB half of the data cache leaves the allocator) less the `/tmp` chunks that moved into the pool; the WiFi pre-flight (`drv_wifi.c`, 44144 B) stops counting it.

## ESP-IDF 6.1.1 move (IDF-611-01)

Static figures of the four bench boards, built on 2026-12-24 with `dbt flash kernel --build-only`:
"6.0.1" is the base commit cded498b in its own worktree on ESP-IDF 6.0.1, "6.1.1" is this branch
as moved, before any RAM lever (7ce34e3d); the levers follow the table.
Read from `build-<board>/duneos.map` (each input section, its archive and its object; the sums equal
the linker's section totals to the byte).

| Board | DRAM `.data`+`.bss` | IRAM | `_heap_start` moves up by | `duneos.bin` | 1536 KB slot |
| --- | --- | --- | --- | --- | --- |
| m5stack-cardputer | 59680 -> 61436 (+1756) | 57451 -> 58659 (+1208) | **3040 B** | 1175872 -> 1208656 (+32784) | 74.8 % -> 76.8 % |
| lilygo-t-embed-cc1101 | 67328 -> 69084 (+1756) | 64963 -> 66323 (+1360) | **3296 B** | 1205952 -> 1239488 (+33536) | 76.7 % -> 78.8 % |
| m5stack-core | 52032 -> 54608 (+2576) | 56227 -> 57599 (+1372) | **2576 B** | 1085792 -> 1110464 (+24672) | 69.0 % -> 70.6 % |
| guition-jc4880p443c | 55444 -> 55432 (-12) | 62494 -> 64876 (+2382) | **2288 B** | 1004096 -> 1029856 (+25760) | 63.8 % -> 65.5 % |

`_heap_start` is what the 8-bit heap loses at boot. On the ESP32-S3 IRAM and DRAM share the same RAM
and IRAM ends on a 256 B boundary, so its growth counts too; on the P4 it counts as well. On the
plain ESP32 IRAM does not touch the heap: it shortens the exec pool instead. `_iram_end` goes from
0x4008dba4 to 0x4008e100, so the pool goes from 74320 B to **72960 B (-1360 B)**
(`[_iram_end rounded up to 16, 0x400A0000)` less the loader's 512 B guard; the first figure is the one
the board reported).

### After the lever that costs no function

The CardPuter and the T-Embed have quad flash and now leave ESP-IDF's octal flash driver out
(`flash_mode: quad`, ADR 040). The other lever tried, the console log's line buffer, stays: see
"What could win it back".

| Board | DRAM | IRAM | Heap lost at boot, before the lever | after it | `duneos.bin` |
| --- | --- | --- | ---: | ---: | --- |
| m5stack-cardputer | 60880 (+1200 on 6.0.1) | 56315 (-1136) | 3040 B | **176 B** | 1206016, 76.7 % |
| lilygo-t-embed-cc1101 | 68512 (+1184) | 63991 (-972) | 3296 B | **416 B** | 1237104, 78.7 % |
| m5stack-core | 54608 (+2576) | 57599 (+1372) | 2576 B | **2576 B** | 1110464, 70.6 % |
| guition-jc4880p443c | 55432 (-12) | 64876 (+2382) | 2288 B | **2288 B** | 1030080, 65.5 % |

The driver exists on the ESP32-S3 only, so the Core and the Guition gain nothing. The Core's exec pool
stays at 72960 B, with **156 B** left beside `bala`.

**Accepted.** The Core's loss is over the 1 KB that goes to the owner. The owner accepted these figures on
2026-12-24 (2576 B of heap and 1360 B of exec pool on the Core included), and the `flash_mode` key
with them. 1852 of the Core's 2576 B are the WiFi blob and `wpa_supplicant`, which a port of
the drivers to the LL headers does not touch; that port may offset the loss by savings in other
drivers, to be measured by its stage LL-0. The static records of the CardPuter and the Core
in `ram_budget.yaml` follow the new kernels.

### Where it comes from

Every archive that differs by 64 B or more. Archives ESP-IDF only renamed or split are netted
(`libhal.a` and `libesp_hal_systimer.a`, 704 B; `libmbed-builtin.a` and `libtfpsacrypto.a`, 104 B;
on the P4 `libesp_rom.a` and `libesp_hal_regi2c.a`, 764 B).

DRAM, bytes:

| Object and symbol | CardPuter | T-Embed | Core | Guition | Cause |
| --- | ---: | ---: | ---: | ---: | --- |
| `libwpa_supplicant.a` `wpa.c` `gWpaSm` (852 -> 1196) | +344 | +344 | +344 | - | `struct wpa_ptk` holds five more keys and their lengths (longer KCK, KCK2, KEK2, KDK, LTF seed) for PASN and FT, compiled in whatever the options say, and the state machine holds it twice |
| `libwpa_supplicant.a` `wpa_auth.c` `sae_pmk_copy` | +32 | +32 | +32 | - | new |
| `libnet80211.a` `ieee80211_nan_datapath.o` `s_dp` (548 -> 1324) | - | - | +776 | - | the WiFi-Aware data path table. The ESP32 blob links it although the feature is off (`ieee80211_output.o` calls `nan_dp_get_own_ndi`); the S3 blob does not |
| `libnet80211.a` `ieee80211_supplicant.o` `s_nan_igtk`, `ieee80211_nan_common.o` | - | - | +154 | - | WiFi-Aware again |
| `libnet80211.a` `s_wifi_nvs` (1316 -> 1484) | +168 | +168 | +168 | - | blob: the driver's copy of its stored settings |
| `libnet80211.a` `g_cnxMgr` (3944 -> 4104) | +160 | +160 | +160 | - | blob: connection manager |
| `libnet80211.a` `g_ic` | +68 | +68 | +68 | - | blob |
| `libnet80211.a` pending disconnect event, FTM timers, MAC lists, rest | +159 | +159 | +109 | - | blob |
| `libpp.a` `g_pm` | +40 | +40 | +40 | - | blob: power management |
| `libduneos_entry.a` `console_log.c` | +265 | +265 | +265 | +265 | DuneOS: the 256 B line buffer of the console log |
| `libesp_libc.a` `picolibc_init.c` | +204 | +204 | +204 | +208 | `stderr` has its own 128 B buffer and stream |
| `libspi_flash.a` | +154 | +162 | +80 | +258 | assertion texts of the new lock checks, a static lock |
| `libesp_hw_support.a` | +70 | +70 | +107 | -1157 | sleep configuration, clock reference counts; on the P4 `sleep_retention.c` gives back 1412 B |
| `libesp_psram.a`, `libesp_netif.a` | - | - | - | +336 | PSRAM error handler; `esp_netif` tables |

IRAM, bytes:

| Object | CardPuter | T-Embed | Core | Guition | Cause |
| --- | ---: | ---: | ---: | ---: | --- |
| `libpp.a` `pp.o` `pp_post` | +342 | +342 | - | - | blob: the function moved from flash to IRAM; on the ESP32 it was there already |
| `libphy.a` | +77 | +77 | - | - | blob: `phy_hw_freq.o` +104, `phy_init.o` -27 |
| `libesp_hw_support.a` clock tree | +285 | +163 | +526 | +876 | `esp_clk_tree_enable_src()` was empty and now counts references; the ESP32's APLL and the P4's MPLL code joins it |
| `libesp_hw_support.a` `rtc_clk.c`, `regi2c_ctrl.c` | +68 | +68 | +500 | +26 | on the ESP32 the APLL set-up is placed in IRAM |
| `libesp_hw_support.a` flash alignment, MSPI timing | +129 | +241 | - | +230 | `esp_mspi_align.c`, `mspi_timing_*.c` |
| `libesp_hw_support.a` `spi_bus_lock.c` | +66 | +66 | +66 | - | the bus-lock fix |
| `libesp_hw_support.a` `cpu_region_protect.c`, `clk_ctrl_os.c`, `pmu_pvt.c` | - | - | - | -156 | P4 |
| `libesp_mm.a` `esp_cache_msync.c` | +140 | <64 | - | +94 | cache line size by address |
| `libesp_libc.a` atomics | +64 | +271 | +64 | +86 | 64-bit load, and 16-bit operations in PSRAM |
| `libesp_system.a` `esp_ipc_isr*` and rest | <64 | <64 | +166 | +54 | inter-core call |
| `libspi_flash.a` | <64 | <64 | <64 | +298 | `esp_flash_api.c`, OS functions |
| `libesp_hal_wdt.a`, `libesp_driver_dma.a`, `libhal.a` | - | - | - | +468 | P4: ROM patch, 2D DMA, cache |

### The CardPuter's WiFi blob: +990 B DRAM, +430 B IRAM

`dbt ram-ledger static --board m5stack-cardputer --check` compares the row `wifi_blob` with its record:
17257 -> 18247 B of DRAM and 6297 -> 6727 B of IRAM. The 6.0.1 build reads exactly the recorded
figures, so the whole difference is ESP-IDF's.

- DRAM: `libnet80211.a` +555, `libwpa_supplicant.a` +377, `libpp.a` +40, `libphy.a` +18.
- IRAM: `libpp.a` +338, `libphy.a` +77, `libesp_phy.a` +15.

The estimate of +502 B came from the sizes of the precompiled libraries alone (`libnet80211.a` +503 B
as a whole). It left out `wpa_supplicant`, which is ESP-IDF source counted in the same row, and it
could not know which objects the link keeps.

### Gates

- `dbt system size` passes for the 5 CardPuter, 5 T-Embed, 3 Core and 1 Guition profiles, with the
  same app images as the base. The "S2a background" row of `cardputer-full` and `cardputer-release`
  is short by 5456 B as before: the launcher hands off. The other CardPuter exec pool rows are
  unchanged: the pool has a fixed size and every `.dap` is byte-identical.
- The memory rows of that gate start from boots measured on 6.0.1, so they do not see the figures
  above until the boards are measured again. The smallest free-memory headrooms are 30612 B on the
  CardPuter (`cardputer-net`, network floor) and 9316 B on the Core (network floor of the `bala` remote).
- **Core exec pool.** The gate now reads 72960 B, computed from the new map until the board reports
  it, and every row passes: the 48080 B extent is held, and `uart_shell`, `battery_daemon` and `bala` (72804 B)
  fit together with **156 B** left, against 1516 B before.
- `dbt ram-ledger static --check` passes on the CardPuter and the Core since their static records were
  taken again from the 6.1.1 kernels (commit 4760078f, accepted on 2026-12-24): `wifi_blob` DRAM
  17257 -> 18247 and IRAM 6297 -> 6727 on the CardPuter, DRAM 16294 -> 18146 and IRAM 11453 -> 11490
  on the Core. The T-Embed and the Guition have no `network.static` record, so the check fails there
  on both versions.
- **FatFs buffers.** `ff_memalloc()` was disassembled in the four kernels of each version. 6.0.1:
  `malloc()` on the CardPuter and the Core; `heap_caps_malloc_prefer()` with the masks 0x1400
  (default PSRAM) then 0x1800 (default internal) on the T-Embed and the Guition. 6.1.1:
  `heap_caps_calloc()` with 0x1000 (default) on the first two, the same memory; on the two PSRAM
  boards PSRAM first (0x80408, 0x80400), then internal RAM (0x80008 and the fallbacks). The PSRAM
  buffers are now aligned to a cache line, and every buffer is cleared. This needs
  `CONFIG_FATFS_ALLOC_PREFER_ALIGNED_WORK_BUFFERS=y` with PSRAM and `n` without: off everywhere, as
  the branch first had it, the T-Embed and the Guition took these buffers from internal RAM.

### What could win it back

Priced in this order. "Measured" is a build of this branch with only that option changed.

| Lever | Gain | Cost or condition |
| --- | --- | --- |
| Options that came with 6.1 and that DuneOS does not use | 0 B | every new option that links something is off already; none returns the rows above |
| The separate `stderr` buffer and stream | 204 B of heap, every board | no option: ESP-IDF's `picolibc_init.c` would have to be replaced at link time |
| The WiFi task stack, now a field of `wifi_init_config_t` (6656 B by default) | what a measured high-water mark allows, while WiFi is up | needs the high-water mark first, on each board, with a WPA3 join |
| WiFi-Aware tables linked and unused, Core only: refused | up to 1852 B of heap | no option exists. The blob pulls them in itself (`ieee80211_output.o` calls `nan_dp_get_own_ndi`), so a build that keeps only the blob has them too. Removing them means overriding about 30 `nan_*` symbols of the blob with empty functions, which the owner refused on 2026-12-24: risk of bugs |
| **Octal flash driver off on quad S3 boards: adopted** | **2864 B of heap on the CardPuter, 2880 B on the T-Embed, measured** (IRAM -2304 each, DRAM -560 and -576) | none on these boards: both carry a GigaDevice quad chip (IDs read on 2026-12-22), and the driver accepts octal Macronix chips only. Needs the board run |
| Flash drivers of other makers, Core (ISSI, MXIC, Winbond off): refused | 280 B of heap and 288 B of exec pool, measured | other units of that board ship other chips |
| The console log's line buffer (DuneOS): kept | 265 B of heap, every board | writing through stdout's own stream needs 128 B more stack on the calling task (below) |

On the Core nothing of that size exists without overriding the blob.

**Why the console buffer stays.** The candidate was ESP-IDF's stdout stream with its write function
pointed at the console handle, which needs no buffer of ours. Three conditions, checked in
picolibc 1.8.10 and in the linked images:

- *A 255 B line comes out whole:* yes. `vfprintf` takes the stream's lock for the whole call. The
  stream's own buffer is 128 B, so the line leaves in two writes.
- *No more stack on the caller:* **no.** Today the text is formatted first and written after
  `vsnprintf` has returned: 128 B of frames, then the write. Through the stream the write runs
  inside the formatter (`vprintf` 48, `vfprintf` 128, `__bufio_put` 32, `__bufio_flush_locked` 48):
  256 B of frames, then the same write. On the Core the deepest chain goes from 656 to 784 B. The
  boot task and every task that logs would pay it.
- *Safe from several tasks:* lines stay whole, but the lock would be held while the text is formatted
  as well as while it is written. A task deleted there by a crash or a watchdog stop would leave it
  taken, and every later log line would wait for ever. The buffer's flag degrades to short lines instead.

PHY on the plain ESP32: the WiFi PHY library is ESP-IDF's own (`components/esp_phy/lib`, commit
`20f1db05` in `DEPENDENCIES.yaml`). The Ethernet PHY components, which `dependencies.lock` does not
cover because it holds the ESP32-S3 target, resolve to `ip101`, `ksz80xx`, `lan87xx` and `rtl8201`
1.1.0 on 6.1.1 (kincony-A16 build).
