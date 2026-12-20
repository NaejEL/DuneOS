# Network RAM ledger (NET-RAM-01)

Engineering record of what the network stack costs in internal RAM, per board, with the
procedure that produced each figure. The figures live in `boards/<board>/ram_budget.yaml`
(`network:` section); the table below is generated from them by
`python3 tools/dbt.py ram-ledger table` and a test keeps the two identical. Product-facing
description: `docs/dev/network-memory.md`.

Spec: `specs/SPEC-net-ram-01-network-ram-ledger.md`.

Not yet produced by a real build, stated plainly: the `m5stack-core` `network.static` rows are
`estimate` rows (the CardPuter map figures stand in), so `dbt ram-ledger static --check` skips them.
They become `map` rows when `python3 tools/dbt.py ram-ledger static --board m5stack-core` is run on
an m5stack-core kernel build (the board is selected by `.duneos_board`, which this cycle did not
change). The same holds for the AC16 builds of the other boards, which only CI produces. The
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
| m5stack-core | wifi_blob | 17257 | 6297 | estimate | 2026-12-20 | no m5stack-core linker map yet: the CardPuter figure stands in until `dbt ram-ledger static --board m5stack-core` is recorded |
| m5stack-core | esp_wifi | 486 | 297 | estimate | 2026-12-20 | no m5stack-core linker map yet: the CardPuter figure stands in until `dbt ram-ledger static --board m5stack-core` is recorded |
| m5stack-core | lwip | 2084 | 0 | estimate | 2026-12-20 | no m5stack-core linker map yet: the CardPuter figure stands in until `dbt ram-ledger static --board m5stack-core` is recorded |
| m5stack-core | dhcps_glue | 136 | 0 | estimate | 2026-12-20 | no m5stack-core linker map yet: the CardPuter figure stands in until `dbt ram-ledger static --board m5stack-core` is recorded |
| m5stack-core | esp_netif | 0 | 0 | estimate | 2026-12-20 | no m5stack-core linker map yet: the CardPuter figure stands in until `dbt ram-ledger static --board m5stack-core` is recorded |
| m5stack-core | esp_event | 4 | 0 | estimate | 2026-12-20 | no m5stack-core linker map yet: the CardPuter figure stands in until `dbt ram-ledger static --board m5stack-core` is recorded |
| m5stack-core | duneos_wifi_driver | 218 | 0 | estimate | 2026-12-20 | no m5stack-core linker map yet: the CardPuter figure stands in until `dbt ram-ledger static --board m5stack-core` is recorded |
| m5stack-core | netdev_registry | 934 | 0 | estimate | 2026-12-20 | no m5stack-core linker map yet: the CardPuter figure stands in until `dbt ram-ledger static --board m5stack-core` is recorded |
| m5stack-core | socket_vfs_bridge | 140 | 0 | estimate | 2026-12-20 | no m5stack-core linker map yet: the CardPuter figure stands in until `dbt ram-ledger static --board m5stack-core` is recorded |
| m5stack-core | lwip_start | 0 | 0 | estimate | 2026-12-20 | no m5stack-core linker map yet: the CardPuter figure stands in until `dbt ram-ledger static --board m5stack-core` is recorded |
| m5stack-core | soft_ap | 6 | 0 | estimate | 2026-12-20 | no m5stack-core linker map yet: the CardPuter figure stands in until `dbt ram-ledger static --board m5stack-core` is recorded |
| m5stack-core | netmem_ledger | 340 | 0 | estimate | 2026-12-20 | no m5stack-core linker map yet: the CardPuter figure stands in until `dbt ram-ledger static --board m5stack-core` is recorded |
| m5stack-core | tls_session | 40960 | - | estimate | 2026-12-20 | mbedTLS session: two 16 KiB record buffers plus handshake state, the usual ESP-IDF figure (about 40 KiB); the TLS spec measures it |
| m5stack-core | mdns | 8192 | - | estimate | 2026-12-20 | ESP-IDF mdns component: a 4 KiB task stack plus its tables; unmeasured, the mDNS spec measures it |
| m5stack-core | net_svc_daemons | 10240 | - | estimate | 2026-12-20 | 8-12 KiB per daemon, kernel side, from specs/SPEC-net-svc-01; NET-SVC-01 measures it |
| m5stack-core | httpd_connection | 0 | - | estimate | 2026-12-20 | the kernel side of one httpd connection is the tcp_connection per-unit figure; the buffers are in the app's own pool |

#### Modes: internal bytes held and largest block left

| Board | Mode | Held | Largest left | Source | Date | Commit or basis |
| --- | --- | --- | --- | --- | --- | --- |
| guition-jc4880p443c | sta | 46540 | 360448 | measured | 2026-12-19 | 8eccd099 |
| guition-jc4880p443c | ap | 62924 | - | estimate | 2026-12-20 | sta 46540 B (measured) + the provisional AP increment WIFI_AP_MIN_FREE_INTERNAL 16384 B of drv_wifi.c; the hosted radio has no soft-AP run recorded |
| guition-jc4880p443c | apsta | 62924 | - | estimate | 2026-12-20 | sta 46540 B (measured) + the provisional AP increment WIFI_AP_MIN_FREE_INTERNAL 16384 B of drv_wifi.c; the hosted radio has no soft-AP run recorded |
| lilygo-t-embed-cc1101 | sta | 51164 | 53248 | measured | 2026-12-16 | bffeb6ff |
| lilygo-t-embed-cc1101 | ap | 67548 | - | estimate | 2026-12-20 | sta 51164 B (measured) + the provisional AP increment WIFI_AP_MIN_FREE_INTERNAL 16384 B of drv_wifi.c; no soft-AP run has been recorded on this board |
| lilygo-t-embed-cc1101 | apsta | 67548 | - | estimate | 2026-12-20 | sta 51164 B (measured) + the provisional AP increment WIFI_AP_MIN_FREE_INTERNAL 16384 B of drv_wifi.c; no soft-AP run has been recorded on this board |
| m5stack-cardputer | sta | 41100 | 31744 | measured | 2026-12-15 | 222c9337 |
| m5stack-cardputer | ap | 57484 | - | estimate | 2026-12-20 | sta 41100 B (measured) + the provisional AP increment WIFI_AP_MIN_FREE_INTERNAL 16384 B of drv_wifi.c; no soft-AP run has been recorded on this board |
| m5stack-cardputer | apsta | 57484 | - | estimate | 2026-12-20 | sta 41100 B (measured) + the provisional AP increment WIFI_AP_MIN_FREE_INTERNAL 16384 B of drv_wifi.c; no soft-AP run has been recorded on this board |
| m5stack-core | sta | 46080 | - | estimate | 2026-12-20 | about 45 KiB for WiFi plus lwIP, the figure of the WIFI-AP-01 spec and the comment of drv_wifi.c; ADR 030 says 70 KiB. Not measured on this board |
| m5stack-core | ap | 50176 | - | estimate | 2026-12-20 | the caller's reading: ~67.5 KB idle minus ~18.5 KB with the soft-AP up = ~49 KB, which includes the driver's own bring-up; not recorded by a run of this repository |
| m5stack-core | apsta | 50176 | - | estimate | 2026-12-20 | the caller's reading: ~67.5 KB idle minus ~18.5 KB with the soft-AP up = ~49 KB, which includes the driver's own bring-up; not recorded by a run of this repository |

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

<!-- ram-ledger:table:end -->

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
