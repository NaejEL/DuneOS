# Network RAM ledger (NET-RAM-01)

Engineering record of what the network stack costs in internal RAM, per board, with the
procedure that produced each figure. The figures live in `boards/<board>/ram_budget.yaml`
(`network:` section); the table below is generated from them by
`python3 tools/dbt.py ram-ledger table` and a test keeps the two identical. Product-facing
description: `docs/dev/network-memory.md`.

Spec: `specs/SPEC-net-ram-01-network-ram-ledger.md`.

The `m5stack-core` `network.static` rows are `map` rows, read from the kernel built at commit
829a768c (`python3 tools/dbt.py ram-ledger static --board m5stack-core`, 2026-12-20). The AC16 builds of
the boards nobody measures (Guition, kincony) are left to CI, which does not build the `--net-tune` probe
variant. The
`CONFIG_LWIP_STATS=y` half of AC8 (the `--net-tune` probe variant's sdkconfig) is unrecorded: CI
never builds that variant and no probe build has been run, so it needs a probe build and a grep of
its sdkconfig.

## Procedure

1. Static cost: build the kernel, then `python3 tools/dbt.py ram-ledger static --board <board> --check`
   attributes the linker map to the components of `tools/dbt/net_ram_components.yaml`.
2. Cost per mode and per unit: `tests/board/net_ram_baseline.yaml`, `net_ram_units.yaml` and
   `net_ram_peer.yaml` read `/tmp/state/netmem` and `free` on the board (the kernel's `netmem` table
   records the free heap before and after every bring-up step).
3. Calibration: a build with the lwIP statistics overlay,
   `python3 tools/dbt.py flash kernel --build-only --net-tune probe`, cross-checks the per-unit
   figures. The overlay `sdkconfig.net-ram-probe`, verbatim:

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
| m5stack-cardputer | wifi_blob | 17257 | 6297 | map | 2026-12-20 | 96e9f731 |
| m5stack-cardputer | esp_wifi | 486 | 297 | map | 2026-12-20 | 96e9f731 |
| m5stack-cardputer | lwip | 2084 | 0 | map | 2026-12-20 | 96e9f731 |
| m5stack-cardputer | dhcps_glue | 136 | 0 | map | 2026-12-20 | 96e9f731 |
| m5stack-cardputer | esp_netif | 0 | 0 | map | 2026-12-20 | 96e9f731 |
| m5stack-cardputer | esp_event | 4 | 0 | map | 2026-12-20 | 96e9f731 |
| m5stack-cardputer | duneos_wifi_driver | 218 | 0 | map | 2026-12-20 | 96e9f731 |
| m5stack-cardputer | netdev_registry | 934 | 0 | map | 2026-12-20 | 96e9f731 |
| m5stack-cardputer | socket_vfs_bridge | 140 | 0 | map | 2026-12-20 | 96e9f731 |
| m5stack-cardputer | lwip_start | 0 | 0 | map | 2026-12-20 | 96e9f731 |
| m5stack-cardputer | soft_ap | 6 | 0 | map | 2026-12-20 | 96e9f731 |
| m5stack-cardputer | netmem_ledger | 340 | 0 | map | 2026-12-20 | 96e9f731 |
| m5stack-cardputer | tls_session | 40960 | - | estimate | 2026-12-20 | mbedTLS session: two 16 KiB record buffers plus handshake state, the usual ESP-IDF figure (about 40 KiB); the TLS spec measures it |
| m5stack-cardputer | mdns | 8192 | - | estimate | 2026-12-20 | ESP-IDF mdns component: a 4 KiB task stack plus its tables; unmeasured, the mDNS spec measures it |
| m5stack-cardputer | net_svc_daemons | 10240 | - | estimate | 2026-12-20 | 8-12 KiB per daemon, kernel side, from specs/SPEC-net-svc-01; NET-SVC-01 measures it |
| m5stack-cardputer | httpd_connection | 0 | - | estimate | 2026-12-20 | the kernel side of one httpd connection is the tcp_connection per-unit figure; the buffers are in the app's own pool |
| m5stack-core | wifi_blob | 16294 | 11453 | map | 2026-12-20 | 829a768c |
| m5stack-core | esp_wifi | 494 | 303 | map | 2026-12-20 | 829a768c |
| m5stack-core | lwip | 2084 | 0 | map | 2026-12-20 | 829a768c |
| m5stack-core | dhcps_glue | 136 | 0 | map | 2026-12-20 | 829a768c |
| m5stack-core | esp_netif | 0 | 0 | map | 2026-12-20 | 829a768c |
| m5stack-core | esp_event | 4 | 0 | map | 2026-12-20 | 829a768c |
| m5stack-core | duneos_wifi_driver | 218 | 0 | map | 2026-12-20 | 829a768c |
| m5stack-core | netdev_registry | 934 | 0 | map | 2026-12-20 | 829a768c |
| m5stack-core | socket_vfs_bridge | 140 | 0 | map | 2026-12-20 | 829a768c |
| m5stack-core | lwip_start | 0 | 0 | map | 2026-12-20 | 829a768c |
| m5stack-core | soft_ap | 6 | 0 | map | 2026-12-20 | 829a768c |
| m5stack-core | netmem_ledger | 340 | 0 | map | 2026-12-20 | 829a768c |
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
| m5stack-cardputer | sta | 41304 | 31744 | 31996 | 9308 | measured | 2026-12-20 | 5937e080 |
| m5stack-cardputer | ap | 54324 | - | 45016 | 9308 | measured | 2026-12-20 | 5937e080 |
| m5stack-cardputer | apsta | 54400 | - | 45092 | 9308 | measured | 2026-12-20 | 5937e080 |
| m5stack-core | sta | 46080 | - | 41032 | 5048 | estimate | 2026-12-20 | about 45 KiB for WiFi plus lwIP, the figure of the WIFI-AP-01 spec and the comment of drv_wifi.c; ADR 030 says 70 KiB. Not measured on this board |
| m5stack-core | ap | 50176 | - | 45128 | 5048 | estimate | 2026-12-20 | the caller's reading: ~67.5 KB idle minus ~18.5 KB with the soft-AP up = ~49 KB, which includes the driver's own bring-up; not recorded by a run of this repository |
| m5stack-core | apsta | 50176 | - | 45128 | 5048 | estimate | 2026-12-20 | the caller's reading: ~67.5 KB idle minus ~18.5 KB with the soft-AP up = ~49 KB, which includes the driver's own bring-up; not recorded by a run of this repository |

#### Permanent: what stopping WiFi does not return, bytes

| Board | Part | Bytes | Source | Date | Commit or basis |
| --- | --- | --- | --- | --- | --- |
| m5stack-cardputer | lwip_tcpip_thread | 4016 | measured | 2026-12-20 | 5937e080 |
| m5stack-cardputer | nvs_and_event_loop | 5292 | measured | 2026-12-20 | 5937e080 |
| m5stack-core | lwip_tcpip_thread | 4024 | estimate | 2026-12-20 | the CardPuter measured lwIP start row (4024 B, ecb4eb1f): same lwIP and same thread stack; the NET-RAM-02 board run measures this board |
| m5stack-core | nvs_and_event_loop | 1024 | estimate | 2026-12-20 | a placeholder bound for NVS init plus the default event loop (its task and queue), kept after the driver is released because other services may use them; unmeasured, the NET-RAM-02 board run measures it |

#### Per unit, bytes

| Board | Unit | Bytes | Source | Date | Commit or basis |
| --- | --- | --- | --- | --- | --- |
| m5stack-cardputer | udp_socket | 384 | estimate | 2026-12-20 | lwIP netconn + UDP pcb + two mailboxes, about 100 + 70 + 2 x 6 x 4 B and the sys_mbox/sys_sem objects; calibrate with the probe build |
| m5stack-cardputer | tcp_socket | 512 | estimate | 2026-12-20 | lwIP netconn + TCP pcb + three mailboxes (accept 6, recv 6), about 100 + 200 + mailboxes; calibrate with the probe build |
| m5stack-cardputer | tcp_connection | 6144 | estimate | 2026-12-20 | TCP_WND 2880 + TCP_SND_BUF 2880 (sdkconfig.defaults) plus a segment queue, upper bound |
| m5stack-cardputer | ap_station | 2048 | estimate | 2026-12-20 | one hostap station entry, its DHCP lease and one set of PTK/GTK keys, rounded up |
| m5stack-cardputer | in_flight | 25600 | computed | 2026-12-20 | 96e9f731 |
| m5stack-core | udp_socket | 384 | estimate | 2026-12-20 | lwIP netconn + UDP pcb + two mailboxes, about 100 + 70 + 2 x 6 x 4 B and the sys_mbox/sys_sem objects; calibrate with the probe build |
| m5stack-core | tcp_socket | 512 | estimate | 2026-12-20 | lwIP netconn + TCP pcb + three mailboxes (accept 6, recv 6), about 100 + 200 + mailboxes; calibrate with the probe build |
| m5stack-core | tcp_connection | 6144 | estimate | 2026-12-20 | TCP_WND 2880 + TCP_SND_BUF 2880 (sdkconfig.defaults) plus a segment queue, upper bound |
| m5stack-core | ap_station | 2048 | estimate | 2026-12-20 | one hostap station entry, its DHCP lease and one set of PTK/GTK keys, rounded up |
| m5stack-core | in_flight | 25600 | computed | 2026-12-20 | 8ea19e72 |

#### Floor that must remain with the declared network up

| Board | Floor | Bytes | Source | Date | Commit or basis |
| --- | --- | --- | --- | --- | --- |
| (none recorded) |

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
| m5stack-core | bala_remote | static_app | 2681 | computed | 2026-12-21 | e8b7eb78 |
| m5stack-core | bala_remote | idle | 512 | estimate | 2026-12-20 | the remote listening with no client: one listening TCP socket, the tcp_socket per-unit figure (512 B). The server (2304 B) and the remote's state (about 700 B) come from bala's own pool, which bala reserves whether the remote runs or not. The AC20 board run (P2 minus P1) measures it |
| m5stack-core | bala_remote | one_client | 1024 | estimate | 2026-12-20 | idle plus one accepted connection held for the few ms of a request: the tcp_socket unit again (512 B); the segment buffers are the tcp_connection unit the profile's network.tcp_connections already charges. The AC20 board run (P3 minus P1) measures it |
| m5stack-core | bala_remote | driving | 2048 | estimate | 2026-12-20 | one client polling /s while another request is in flight on /c: the listener plus two accepted sockets (3 x 512 B) and the page stream's open file (512 B); the buffers are in the app's own pool. The AC20 board run (P4 minus P1) measures it |
| m5stack-core | bala_remote | budget | 16384 | estimate | 2026-12-20 | the owner's bound on the remote's peak increment over bala alone with the network up (specs/SPEC-bala-02-web-remote.md AC17); driving must stay under it |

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
| m5stack-cardputer | sta | 41304 (wifi_daemon included; first bring-up of the boot: 38232 in the netmem rows) | pending board run | 31744 | pending board run | 111364 after stop (12672 below a fresh boot of 132244 with the /tmp files removed) | pending board run |
| m5stack-cardputer | ap | 54324 (wifi_daemon and ap_smoke included) | pending board run | 31744 | pending board run | as sta | pending board run |
| m5stack-core | sta | not reached: `wifi init deferred: internal RAM tight` (36028-52148 B free, 23552-36864 B largest with wifi_daemon resident) | 38112 | not reached | 110592 | not reached | 26500 of 38112 (deinit leaves 11612 below boot) |
| m5stack-core | ap | not reached: `ap_smoke` exits with code 1, the driver never starts | 39596 | not reached | 110592 | not reached | 27956 of 39596 (deinit leaves 11640 below boot) |

Board run of 2026-12-20, `origin/main` 5937e080 (stock: `tools/netref` with the same lwIP, WiFi and netif
Kconfig lines). Stock M5Stack Core, internal free and largest at its five points:

| Mode | boot | after `esp_netif_init` | after `esp_wifi_init` | link up | after stop and deinit |
| --- | --- | --- | --- | --- | --- |
| sta (joined the open `net-ram-peer`) | 279136 / 147456 | 268960 / 139264 | 243388 / 114688 | 241024 / 110592 | 267524 / 110592 |
| ap (open `net-ram-ref`) | 279136 / 147456 | 268960 / 139264 | 243304 / 114688 | 239540 / 110592 | 267496 / 110592 |

On the same board DuneOS (`m5stack-core-netram`) boots to 61892 B free, and with `wifi_daemon` resident
(12612 B for the daemon, 8208 B for the files it publishes in `/tmp`) the driver refuses to start below its
bring-up watermark, so no DuneOS mode figure exists on the M5 yet: the comparison there is between a stack
that runs and one that does not fit. Attribution on the stock side: `esp_netif_init` 10176 B, `esp_wifi_init`
25572 B (sta) / 25656 B (ap), the link 2364 B (sta) / 3764 B (ap); after deinit, 11612 B stay (the netif
layer and the lwIP thread, which have no stop). On the CardPuter the DuneOS netmem rows of the first
bring-up are driver init 31936 B, lwIP start 4016 B, attach 532 B, associated 1748 B (38232 B), and a
full stop returns all of it but 9308 B measured permanent and 3364 B not attributed. The CardPuter stock
reference is pending: the board stayed in its ROM loader after the run (a reset by hand is needed) and
its stock build had been left by an earlier worktree, so it did not run.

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

- Receive buffers (`ESP_WIFI_DYNAMIC_RX_BUFFER_NUM`, `ESP_WIFI_STATIC_RX_BUFFER_NUM`): no variant
  was measured, so the current values stay. A smaller dynamic count is the first candidate.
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
