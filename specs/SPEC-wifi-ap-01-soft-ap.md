Status: APPROVED (orchestrator, under the owner's autonomy mandate of 2026-12-19; drafted by factory-planner)
Blocking questions: none
Priority: 2
Files scope: specs/SPEC-wifi-ap-01-soft-ap.md, kernel/duneos_kernel/include/duneos/wifi.h, kernel/duneos_kernel/include/duneos/hal_wifi.h, kernel/duneos_kernel/include/duneos/hal_lwip.h, kernel/duneos_kernel/include/duneos/net_stack.h, kernel/duneos_kernel/include/duneos/abi.h, kernel/duneos_kernel/src/drivers/net/drv_wifi.c, kernel/duneos_kernel/src/drivers/net/wifi_netif.c, kernel/duneos_kernel/src/drivers/net/wifi_netif.h, kernel/duneos_kernel/src/drivers/net/wifi_ap_netif.c, kernel/duneos_kernel/src/drivers/net/wifi_ap_netif.h, kernel/duneos_kernel/src/symbols.c, kernel/duneos_kernel/src/supervisor.c, kernel/duneos_kernel/sources.cmake, kernel/duneos_kernel/CMakeLists.txt, arch/xtensa_esp32s3/hal/hal_wifi.c, arch/xtensa_esp32s3/hal/hal_wifi_hosted.c, arch/xtensa_esp32s3/hal/hal_lwip_dhcps.c, arch/xtensa_esp32s3/arch.cmake, arch/riscv32/arch.cmake, sdkconfig.defaults, sdk/net/httpd.c, sdk/net/include/duneos/httpd.h, sdk/net/psk_file.c, sdk/net/include/duneos/psk_file.h, apps/user/ap_smoke/**, tests/host/Makefile, tests/host/.gitignore, tests/host/test_wifi_ap.c, tests/host/test_httpd.c, tests/host/test_psk_file.c, tests/host/test_drv_wifi.c, tests/host/test_wifi_netif.c, tests/host/test_wifi_hosted.c, tests/host/stubs/**, tests/host/stubs_hosted/**, tests/board/**, tools/dbt/tests/**, .github/workflows/ci.yml, CHANGELOG.md, ROADMAP.md, CLAUDE.md, project/port-inventory.md, docs/dev/**, docs/user/**, docs/adr/013-network-architecture.md, docs/adr/README.md, mkdocs.yml, project/legacy-audit.md, .knowledge/** (commit hook only)
Depends on: none
Delivered when: the verifier approves AC1-AC22. Before merge, the LEG-37 run (AC24) and the RAM measurement (AC23) pass on the CardPuter (USB 3-2) and the T-Embed (USB 3-4). The AP run (AC25) and the owner's phone session (AC26) may be pending at merge (the M5Stack Core board is delivered by M5CORE-01, in flight); they are then listed in ROADMAP §6 "Pending board runs".
Verified: factory-run-20261220-000437

Not in scope: every bspgen-generated file, `dependencies.lock`, `apps/system/wifi_daemon/**`, `apps/system/bin/**`, `apps/user/bala/**`, `libdune/**`, `boards/**`, `profiles/**`.

# SPEC — WIFI-AP-01: an app puts the board's WiFi in access-point mode (soft-AP, DHCP server, SDK HTTP server)

## Context

- **Need.** An app starts the board's own WiFi network. A phone joins it with no infrastructure, gets an address by DHCP and talks to the app over sockets.
  - The first user is the `bala` robot remote page on an M5Stack Core. That page is BALA-02, a later spec.
  - This spec covers the kernel part, the API, the SDK helpers an app needs to serve a phone, and a test app.
- **Owner rule:** when the SDK lacks something an app needs, the SDK is enriched rather than the app.
- **HAL today** (`kernel/duneos_kernel/include/duneos/hal_wifi.h`).
  - It already has:
    - `HAL_WIFI_MODE_AP`/`HAL_WIFI_MODE_APSTA`;
    - `hal_wifi_start_ap(ssid, psk, channel)`;
    - `HAL_WIFI_EVENT_AP_STACONNECTED`/`_STADISCONNECTED`;
    - `HAL_WIFI_IF_AP` (used only by the raw-frame pair).
  - The data path is STA-only: `hal_wifi_set_rx_cb` registers `esp_wifi_internal_reg_rxcb(WIFI_IF_STA, …)` and `hal_wifi_tx_packet` uses `esp_wifi_internal_tx(WIFI_IF_STA, …)` (`arch/xtensa_esp32s3/hal/hal_wifi.c:314-329`, same in `hal_wifi_hosted.c`).
  - Missing: an AP stop, a runtime mode change, the AP MAC, a station list.
  - Nothing calls `hal_wifi_start_ap`. Its `max_connection` is 4. On the native backend it starts the radio without changing the mode: `hal_wifi_init` sets the mode once, and `drv_wifi.c:86` always passes `HAL_WIFI_MODE_STA`.
- **Credential storage.**
  - The native backend never calls `esp_wifi_set_storage`, so ESP-IDF's default flash storage writes whatever goes through `esp_wifi_set_config` to NVS. That includes the STA password today, and would include an AP password.
  - Its `hal_wifi_start_ap` leaves the password on the stack.
  - The hosted file does both right: it sets `WIFI_STORAGE_RAM` (`:258`) and wipes `wc` (`:445`).
- **Hosted backend** (ESP32-C6 companion on the Guition): `hal_wifi_start_ap` (`hal_wifi_hosted.c:428-450`) is implemented but untested, because soft-AP was out of scope for PORT-P4-05.
- **Kernel driver today.**
  - `drv_wifi.c` and `wifi_netif.c` own one lwIP netif (`wl`): STA, DHCP client, default route (`wifi_netif.c:209`).
  - `duneos_wifi_sta_disconnect()` calls `hal_wifi_stop()` (`drv_wifi.c:281-289`), which would also kill an AP.
  - The `wifi.h` comment on `duneos_netif_wait_ip` says it "fires on WiFi STA, WiFi AP"; the code reads only the STA netif.
  - Pre-flight: 55 KiB free and a 16 KiB largest block (`drv_wifi.c:65-66`). ADR 030 puts WiFi plus lwIP at about 45 KiB.
- **Seams enforced by tests:**
  - `test_wifi_driver_portable.py`;
  - `test_lwip_confinement.py`: the allow-list covers the `drivers/net/*_netif.c` and `arch/*/hal/hal_lwip*.c` globs;
  - `test_esp_vfs_allowlist.py`.
  - ADR 013's lwIP addendum names `dhcpserver` among IDF's port pieces.
- **ESP-IDF's DHCP server** (`components/lwip/apps/dhcpserver/dhcpserver.c`, built under `CONFIG_LWIP_DHCPS`, default `y`).
  - API: `dhcps_new`, `dhcps_start(dhcps, netif, ip)`, `dhcps_stop`, `dhcps_set_option_info`, `dhcp_search_ip_on_mac`.
  - It includes lwIP core headers only.
  - It calls raw lwIP (`udp_new`), and core locking is off, so it must run on the TCP/IP thread.
  - Kconfig: `LWIP_DHCPS_MAX_STATION_NUM` (default 8) and `LWIP_DHCPS_REPORT_CLIENT_HOSTNAME` (default `y`, 64 B per lease).
- **How WiFi calls reach apps:** apps include `<duneos/wifi.h>`, and the loader resolves `duneos_wifi_*` against `SYM_P(…, DUNEOS_PERM_NET)` rows in the `CONFIG_DUNEOS_DRV_WIFI` block of `symbols.c:974-1010`. No libdune or SDK wrapper exists for any of them.
- **SDK networking today:** `sdk/net/` holds `known_yaml.c` and `sntp.c`, pulled in with `sources: [$SDK/net/…]` and host-tested. No HTTP code exists under `sdk/`.
- **Lifecycle:** the supervisor reap (`supervisor.c:1213-1218`) already releases per-task kernel state (`duneos_vfs_task_reap`, `duneos_sock_task_reap`, `captured_reap`). Every launch has a pid.
- **ABI:** `DUNEOS_ABI_VERSION` 11, `DUNEOS_VERSION_STRING` "0.11.0" (`abi.h:90-91`). Earlier additive bumps (v5, v6, v7, v10) each added:
  - a history bullet ending "Additive and backward-compatible — apps declaring <=N still load";
  - a line in `docs/dev/abi.md`;
  - a CHANGELOG entry.
- **Boards:**
  - M5Stack Core: plain ESP32, no PSRAM, UART console. It shares `hal_wifi.c` through `arch/xtensa_esp32s3/arch.cmake:31`. The board itself arrives with M5CORE-01.
  - CardPuter: ESP32-S3, no PSRAM, about 50-80 KiB of kernel heap free.

## Scope

1. **HAL** (`hal_wifi.h`, both backends).
   - New calls:
     - a runtime mode change (STA or APSTA);
     - an AP stop;
     - an AP data path (receive callback, transmit);
     - the AP MAC;
     - a station list (MAC per station).
   - No ESP-IDF type in the header. Each call returns 0 or -errno.
   - Native backend:
     - storage is RAM-only (`esp_wifi_set_storage(WIFI_STORAGE_RAM)` in `hal_wifi_init`, before any `esp_wifi_set_config`);
     - `hal_wifi_start_ap` wipes its `wifi_config_t` and validates the SSID (1-32 B) and the PSK (8-63 B, or open);
     - starting the AP switches the mode to APSTA, and stopping it switches back to STA.
   - Hosted backend: the AP calls return `-ENOTSUP` and touch no radio state.
2. **DHCP server seam** in `duneos/hal_lwip.h`, with no lwIP or SDK type (opaque netif, `uint32_t` addresses).
   - Calls: start a server on an interface, stop it, look up the leased address of a MAC.
   - Implemented on ESP-IDF's dhcpserver in `arch/xtensa_esp32s3/hal/hal_lwip_dhcps.c`. `arch/riscv32/arch.cmake` also compiles it, so the hosted build links.
   - Nothing under `kernel/` names `dhcps_` or `dhcpserver`.
3. **AP netif:** new `wifi_ap_netif.c`.
   - Name `ap`, MAC from the HAL, static address 192.168.4.1/24.
   - DHCP pool 192.168.4.2-.9, offering no router (option 3) and no DNS (option 6).
   - Never the default netif.
   - It reaches the radio only through `hal_wifi.h` and DHCP only through `hal_lwip.h`.
4. **Public API**, declared in `<duneos/wifi.h>` and defined in `drv_wifi.c`. Apps reach it like the existing WiFi calls (Q13). Each call returns 0 or -errno.
   - `int duneos_wifi_ap_start(const char *ssid, const char *psk, int channel, unsigned flags)`:
     - one flag, `DUNEOS_WIFI_AP_OPEN`;
     - channel 0 means 1;
     - it calls `duneos_wifi_init()` first.
   - `int duneos_wifi_ap_stop(void)`.
   - `int duneos_wifi_ap_status(duneos_wifi_ap_status_t *out)`: up, ssid, actual channel, open flag, IP, netmask, station count, owner pid.
   - `int duneos_wifi_ap_clients(duneos_wifi_ap_client_t *out, int max)`: MAC and leased IP (`""` before a lease); returns the count.
   - The AP has one owner: the pid that started it.
   - While the AP is up, `duneos_wifi_sta_disconnect()` leaves the radio running.
   - The STA stays the default route. `duneos_netif_wait_ip` and `duneos_wifi_get_info` stay STA-only, and their `wifi.h` comments are corrected.
5. **Reap.** When the owner's slot is reaped (exit, crash, kill, stop), the supervisor stops the AP, next to `duneos_sock_task_reap`. A thread of the owner ending does not stop it.
6. **RAM pre-flight.** `duneos_wifi_ap_start` refuses with `-ENOMEM` and one `klog_w` (sizes only) when internal free RAM is below a named constant sized from the AC23 measurement.
7. **Exports and ABI.**
   - Four `SYM_P(…, DUNEOS_PERM_NET)` rows in the WiFi block.
   - `DUNEOS_ABI_VERSION` goes to the next free number (12 unless something lands first), with the matching `DUNEOS_VERSION_STRING` minor and an additive history bullet.
8. **Kconfig.** `sdkconfig.defaults` pins `CONFIG_LWIP_DHCPS=y`, `CONFIG_LWIP_DHCPS_MAX_STATION_NUM=4` and `CONFIG_LWIP_DHCPS_REPORT_CLIENT_HOSTNAME=n`. They are recorded in ADR 013's options record and in `test_lwip_options.py`.
9. **SDK HTTP server:** `sdk/net/httpd.c` + `sdk/net/include/duneos/httpd.h`, pulled in with `sources: [$SDK/net/httpd.c]`.
   - Apps register handlers by path and drive the server from their own loop with `httpd_poll(timeout_ms)`, so a control loop keeps running.
   - GET and HEAD with a query string; other methods get 405.
   - Request line plus headers up to 1024 B, otherwise 431.
   - At most 2 simultaneous connections, each with a request timeout.
   - Response: status, `Content-Type`, `Content-Length`, `Connection: close`, and a body from the handler.
   - Query-parameter lookup with percent-decoding.
   - Static or caller buffers only; no allocation.
   - No keep-alive, chunked transfer, TLS, WebSocket or POST body.
   - The parse/format part is a pure unit with no socket call. The socket glue is a separate part of the same library, and waits through `select` with its error handled (never a raw `select(...) <= 0` loop).
10. **SDK PSK loader:** `sdk/net/psk_file.c` + `sdk/net/include/duneos/psk_file.h`.
    - It reads a one-line WPA2 passphrase (8-63 printable bytes, trailing CR/LF stripped) into a caller buffer.
    - It returns 0 or `-EINVAL`/`-ENOENT`/`-EACCES`/`-E2BIG`.
    - It never logs the content, and wipes its intermediate buffer.
11. **Test app `apps/user/ap_smoke`.**
    - Usage: `ap_smoke <ssid> [--open] [--psk-file <path>] [--channel <n>]`. The PSK file defaults to `/data/wifi/ap.psk`. There is no PSK argument.
    - It serves `GET /` (body contains `DuneOS AP OK`) through the SDK server, with no HTTP parsing or socket call of its own.
    - It prints the status, then one line per station join or leave (MAC, IP), and runs until stopped.
    - Manifest: `permissions: 48`, `requires: {wifi: true}`, sources `$SDK/net/httpd.c` and `$SDK/net/psk_file.c`, and an icon.svg glyph if `test_app_icon_glyphs.py` asks for one.
12. **Tests:** host suites `test_wifi_ap.c`, `test_httpd.c` and `test_psk_file.c`, plus extensions and pytest structure tests (ACs).
13. **Docs:**
    - ADR 013 addendum "the soft-AP";
    - `docs/dev/abi.md`;
    - an "Access point" section in `docs/dev/writing-an-app.md`;
    - `docs/dev/sdk/http-server.md`, in the `mkdocs.yml` nav (product wording);
    - CHANGELOG, a ROADMAP row and its §6 runs;
    - `project/port-inventory.md` rows;
    - CLAUDE.md where it lists the `net/` driver files and the `sdk/` contents.
14. **Builder rules:**
    - never `git commit --amend`;
    - `git add`/commit before any test that reads the git index;
    - run `git submodule update --init` if the worktree lacks submodules;
    - LEG-37 (AC24) precedes merge;
    - the PSK used on boards is never written to the repository, a commit, a PR, a log line or klog;
    - never read or print `/data/wifi/known.yaml` or `/etc/wifi/known.yaml`;
    - never type a WiFi password on a shell command line.

## Acceptance criteria

### Build and seams

- [ ] AC1 — **Builds.**
  - `python3 tools/dbt.py flash kernel --build-only` passes with no new warning for m5stack-cardputer, lilygo-t-embed-cc1101, kincony-A16 and guition-jc4880p443c.
  - `ap_smoke` builds, and `symcheck` resolves its four `duneos_wifi_ap_*` imports with no libdune change.
  - CI kernel builds are green.
- [ ] AC2 — **Portability.**
  - `test_wifi_driver_portable.py` passes with `wifi_ap_netif.c` in `PORTABLE`.
  - The PR records a negative case: a crafted `esp_wifi_set_mode(` in that file is caught.
  - `hal_wifi.h` and `hal_lwip.h` name no ESP-IDF or lwIP type.
- [ ] AC3 — **Confinement.**
  - `test_lwip_confinement.py` passes, with `dhcps_` and `dhcpserver` forbidden under `kernel/`.
  - No file outside `arch/*/hal/` includes `dhcpserver/`.
  - The `lwip/` includers stay the existing list.
  - `test_esp_vfs_allowlist.py` passes unchanged.
- [ ] AC4 — **No credential persistence.** A new pytest reads `hal_wifi.c` from the index and asserts:
  - `esp_wifi_set_storage(WIFI_STORAGE_RAM)` comes in `hal_wifi_init` before any `esp_wifi_set_config`;
  - `hal_wifi_start_ap` zeroes its `wifi_config_t` after `esp_wifi_set_config`.

  A crafted file without them fails the test.
- [ ] AC5 — **lwIP options.** `test_lwip_options.py` passes with the three DHCPS options in `sdkconfig.defaults` and in the ADR 013 record.

### API, state machine, wiring

A new suite, `tests/host/test_wifi_ap.c`, compiles the shipped `drv_wifi.c`, `wifi_netif.c` and `wifi_ap_netif.c` against the lwIP stubs, a fake `hal_wifi`, a fake DHCP seam and a fake pid. It runs under `make -C tests/host test`, and its binary goes in `.gitignore`. Each AC below is one named case.

- [ ] AC6 — **Start.**
  - A valid start returns 0.
  - The fake HAL sees APSTA, then an AP start on the given channel.
  - The AP netif is added with 192.168.4.1/255.255.255.0 and is up.
  - The DHCP seam starts with pool .2-.9 and no router or DNS offered.
  - The default netif is still the STA.
  - Status reports up, ssid, channel, IP and owner pid.
- [ ] AC7 — **Validation.** Each of these returns `-EINVAL` with no HAL call:
  - `psk == NULL` without OPEN;
  - a PSK of 7 or 64 B;
  - a NULL, empty or 33 B SSID;
  - a channel outside 0-13;
  - a non-NULL PSK together with OPEN.

  A NULL PSK with OPEN starts an open AP, and status shows the open flag.
- [ ] AC8 — **Ownership.**
  - A start from another pid while the AP is up returns `-EBUSY`.
  - A stop from another pid returns `-EPERM`.
  - The owner's stop returns 0: DHCP stops, the netif is removed, and the HAL sees the AP stop and STA mode.
  - A second stop returns 0 with no HAL call.
- [ ] AC9 — **Reap.**
  - The reap entry with the owner pid stops the AP, with the same effects as AC8.
  - With any other pid it makes no call.
  - A pytest on `supervisor.c` asserts the entry is called in the slot-reap path under `CONFIG_DUNEOS_DRV_WIFI`.
- [ ] AC10 — **STA independence.**
  - With the AP up, `duneos_wifi_sta_disconnect()` makes no `hal_wifi_stop` call. With the AP down, it calls it as today.
  - A STA association with the AP up keeps the STA as the default netif.
  - `duneos_netif_wait_ip(10)` (a bounded wait: `0` waits forever, see `wifi.h`) and `duneos_wifi_get_info` report not-connected when only the AP has an address.
- [ ] AC11 — **Overlap.** With a STA lease inside 192.168.4.0/24, start returns `-EADDRINUSE` with no HAL call.
- [ ] AC12 — **Data path.**
  - A frame on the fake AP receive callback reaches the AP netif's input, not the STA's.
  - A frame sent on the AP netif reaches the fake AP transmit, not `hal_wifi_tx_packet`.
  - The STA path is checked the other way round.
- [ ] AC13 — **Clients.**
  - With two stations and one lease, `clients(out, 4)` returns 2, with both MACs, one IP and one `""`.
  - With `max` 1 it returns 1.
  - NULL or `max <= 0` returns `-EINVAL`.
  - With the AP down it returns 0.
  - Status shows a station count of 2.
- [ ] AC14 — **Pre-flight.** With free RAM one byte below the AP constant:
  - start returns `-ENOMEM` with no HAL call;
  - exactly one klog warning is logged, with no SSID or PSK in it.
- [ ] AC15 — **Secrets never logged.** Run start → join → clients → stop → reap with the PSK `SENTINEL-PSK-not-a-secret`. The sentinel appears in no klog line and in nothing written to stdout or stderr.
- [ ] AC16 — **Hosted backend.**
  - `test_wifi_hosted.c` asserts every AP call returns `-ENOTSUP`, and the remote stub records no `esp_wifi_set_mode`/`set_config`/`start` for them.
  - In a `test_wifi_ap.c` case where the HAL mode change returns `-ENOTSUP`, `duneos_wifi_ap_start` returns `-ENOTSUP` and no AP netif is added.
- [ ] AC17 — **Layout frozen.** A host case asserts the `sizeof` and every `offsetof` of both structs. The values are copied into the ADR 013 addendum.

### SDK libraries

- [ ] AC18 — **HTTP parser.** `tests/host/test_httpd.c` covers the pure part, with no socket stub. Named cases:
  - `GET /a?x=1&y=%20b HTTP/1.1` parses to method GET, path `/a`, `x`=`1`, `y`=` b`;
  - HEAD is accepted;
  - POST and an unknown method get 405;
  - more than 1024 B gets 431;
  - a malformed request line gets 400;
  - a missing parameter is reported absent;
  - a truncated percent-escape is rejected;
  - input split across 1..n reads parses the same as one read;
  - a 200 `text/html` response with a 12 B body is byte-exact (status line, `Content-Type`, `Content-Length: 12`, `Connection: close`, blank line);
  - an unregistered path gets 404.
- [ ] AC19 — **HTTP boundary.** A pytest on the index asserts:
  - `httpd.h` declares the poll-driven entry;
  - the pure part calls no socket function;
  - `httpd.c` has no `malloc`/`calloc`/`realloc`;
  - the 2-connection and 1024 B limits are named constants.
- [ ] AC20 — **PSK loader.** `tests/host/test_psk_file.c` covers:
  - 8 B lines with LF and with CRLF, both accepted and stripped;
  - 7 B and 64 B give `-EINVAL`;
  - a non-printable byte gives `-EINVAL`;
  - a missing file gives `-ENOENT`;
  - a buffer too small gives `-E2BIG`;
  - the sentinel PSK never appears in any output or log.
- [ ] AC21 — **The app uses the SDK.** A pytest on `apps/user/ap_smoke/` asserts:
  - the manifest lists both SDK sources;
  - no `recv`/`send`/`accept`/`listen`/`bind`/`socket` call;
  - no `HTTP/1.` literal;
  - no PSK taken from argv.

  `test_bin_args_need_fs_read.py` passes.

### ABI and docs

- [ ] AC22 — **ABI and docs.**
  - `abi.h`: the version is one above base, the string minor matches, and the additive history bullet names the four calls. `docs/dev/abi.md` matches.
  - The four `SYM_P` rows carry `DUNEOS_PERM_NET`. `test_perm_bits_match_abi.py` and `test_symcheck.py` pass.
  - The `writing-an-app.md` "Access point" section covers:
    - the four calls;
    - the subnet and pool;
    - the single owner;
    - stop-on-exit;
    - the explicit OPEN flag;
    - the PSK from a file through the SDK loader;
    - "not supported" on the hosted-radio board.
  - `docs/dev/sdk/http-server.md` documents the limits and is in the nav. `test_wiki_is_product_docs.py` passes.
  - Updated: the ADR 013 addendum, CHANGELOG `[Unreleased]`, the ROADMAP row and its §6 runs.
  - `dbt port-inventory --check` passes.
  - The CI pytest `FLOOR` is raised by the new pytest count, with a comment.
- [ ] AC23 — **RAM measured.** The PR records `free` (internal free, largest block) on the CardPuter at five points, and on the M5Stack Core once M5CORE-01 is on main (otherwise pending in ROADMAP §6):
  1. idle shell;
  2. after `duneos_wifi_init`;
  3. AP started;
  4. one station joined and one page served;
  5. after stop.

  It also records the AP cost (3 minus 2), with the pre-flight constant at or above it. After 5 start/stop cycles, idle free is within 1 KiB of the first cycle.

  Until this is measured, `WIFI_AP_MIN_FREE_INTERNAL` (16 KiB) is a provisional value: it is resized from the board measurement before merge.

### Board runs

- [ ] AC24 — **LEG-37.** On the CardPuter (3-2) and the T-Embed (3-4), default profiles, 3 cold boots each:
  - the board reaches the launcher;
  - `iw scan`, `iw status`, `ls`, `ps` and `free` each run;
  - `klog` shows no stack canary, end-of-stack watchpoint or task-watchdog report.

  The PR records the transcripts.
- [ ] AC25 — **AP run, headless.**
  - The CardPuter runs `ap_smoke duneos-ap-test --open`.
  - The T-Embed's `iw scan` lists the SSID.
  - On the T-Embed, `iw join duneos-ap-test` gets an address in .2-.9, and `ping -c 3 192.168.4.1` gets 3 replies.
  - `ap_smoke` prints a join line with the T-Embed's MAC and IP.
  - After `stop ap_smoke`, the SSID is gone from the next scan within 10 s.
  - A second start succeeds.
  - Once M5CORE-01 is on main, the same run is repeated with the M5Stack Core (`/dev/ttyUSB0`) as the AP; until then it stays pending in §6.
  - The no-person steps are a checked-in `tests/board/*.yaml` script with no PSK.
- [ ] AC26 — **Owner session (human, may be pending).**
  - The owner writes `/data/wifi/ap.psk` on the board and runs `ap_smoke <ssid>`.
  - A phone (mobile data on) joins, shows WPA2 and gets an address in 192.168.4.x.
  - `http://192.168.4.1/` shows `DuneOS AP OK`.
  - `klog` piped on the PC to `grep -c -F -f <owner's local psk file>` prints 0. The PSK is never displayed.

## Out of scope

- The bala page and robot control (BALA-02).
- WebSocket, keep-alive, chunked transfer, POST bodies and TLS in the HTTP server.
- `wifi_daemon`, `bin/iw`, `bin/ifconfig`, `bin/ping` and `libdune/`.
- A captive portal, DNS, mDNS, IPv6.
- WPA3, 64-hex PSKs, hidden SSIDs, a configurable subnet, more than 4 stations.
- Routing or NAT between the AP and the STA.
- AP over the C6 companion.
- `/dev/raw80211`, region work, vendoring lwIP.
- Generated files, `boards/**`, `profiles/**`.
- The existing `duneos_wifi_*` signatures and their `-1`/errno returns.

## Risks

- **LEG-37: every WiFi board's STA path changes.**
  - What changes: the `sta_disconnect` rule, a second event consumer, RAM storage.
  - A board relying on an NVS-cached STA config would lose it. None is expected, because `wifi_daemon` always passes credentials. AC24 checks.
- **RAM on no-PSRAM boards.**
  - Cost: APSTA, a second netif, DHCP, HTTP buffers (2 × 1 KiB plus 3 TCP sockets), all on top of ~45 KiB.
  - The pre-flight turns a shortage into `-ENOMEM`.
  - AP netif state is static.
- **Thread context.** dhcpserver start/stop must run on the TCP/IP thread. Calling them elsewhere corrupts lwIP silently.
- **Channel coupling.** In APSTA, a STA association moves the AP to the STA's channel, and scans hop channels. Status reports the real channel.
- **HTTP liveness.**
  - Per-connection timeouts, the bounded `httpd_poll` and the 2-connection limit keep the app loop alive.
  - Socket waits are stop and signal safe points.
- **Phones.** Some Android builds drop a network that offers no gateway. The fallback is Q4.
- **Single HAL event callback.** The `STA_DISCONNECTED` handling (`wifi_netif.c:142-171`) must be kept.
- **ABI number collision.** Take the next free number at merge.

## Decisions (defaults taken)

- **Q1 — APSTA while the AP is up.** `wifi_daemon` keeps the STA.
- **Q2 — The AP is an app API under `DUNEOS_PERM_NET`, not a daemon.** It lives as long as its app. A daemon would add an IPC credential channel.
- **Q3 — Fixed 192.168.4.1/24, pool .2-.9, 4 stations.** An overlapping STA lease gives `-EADDRINUSE`.
- **Q4 — No DHCP router or DNS option.** If AC26 shows the phone dropping the network, offer the router, and record that in the ADR.
- **Q5 — The slot reap of the owner pid stops the AP.**
- **Q6 — Scalar arguments plus one flag.** An open network needs `DUNEOS_WIFI_AP_OPEN` explicitly.
- **Q7 — The headless station is a second DuneOS board on an open test AP.** No script carries a PSK. The test entry it may leave in that board's known networks is removed by the owner, and is never read or printed.
- **Q8 — A dedicated `ap_smoke` app, not a one-shot bin.** The reap would take a bin's AP down as soon as the bin returns.
- **Q9 — The hosted backend answers `-ENOTSUP` before any radio change.**
- **Q10 — RAM-only WiFi storage on the native backend**, so passwords never reach NVS flash.
- **Q11 — `ifconfig` does not show the AP.**
- **Q12 — The HTTP server is in this spec.** Otherwise `ap_smoke` would hand-write HTTP, which the owner rule forbids. BALA-02 only adds pages.
- **Q13 — The AP calls are kernel exports in `<duneos/wifi.h>`**, like every existing WiFi call.
- **Q14 — `sdk/net/httpd.c` and `psk_file.c` sit next to `known_yaml.c`**, linked statically through `sources:` (no shared SDK libraries).
