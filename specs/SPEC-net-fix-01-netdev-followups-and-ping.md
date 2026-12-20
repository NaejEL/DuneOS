Status: APPROVED (orchestrator, owner autonomy mandate of 2026-12-20; drafted by factory-planner from NET-CORE-01's open review items and the board runs of 2026-12-20)
Blocking questions: none
Priority: 2
Files scope: specs/SPEC-net-fix-01-netdev-followups-and-ping.md, kernel/duneos_kernel/include/duneos/netdev.h, kernel/duneos_kernel/include/duneos/vfs_socket.h, kernel/duneos_kernel/include/duneos/socket.h, kernel/duneos_kernel/include/duneos/supervisor.h, kernel/duneos_kernel/include/duneos/abi.h, kernel/duneos_kernel/src/drivers/net/netdev*.c, kernel/duneos_kernel/src/drivers/net/wifi_ap_netif.c, kernel/duneos_kernel/src/drivers/net/wifi_ap_netif.h, kernel/duneos_kernel/src/drivers/net/wifi_netif.c, kernel/duneos_kernel/src/vfs/vfs_socket.c, kernel/duneos_kernel/src/supervisor.c, kernel/duneos_kernel/src/symbols.c, kernel/duneos_kernel/sources.cmake, arch/xtensa_esp32s3/hal/hal_lwip*.c, sdkconfig.defaults, apps/system/bin/ifconfig/**, apps/system/bin/ping/**, tools/dbt/symcheck.py, tools/dbt/purelibc.py, tools/dbt/libc_pure.yaml, tools/dbt/applibc.py, tools/dbt/builder.py, tools/dbt/relocprune.py, tools/dbt/toolchain/**, tools/dbt/posix_profile.yaml, tools/dbt/libc_layout.json, tools/dbt/libclayout.py, tools/dbt/tests/**, tests/host/Makefile, tests/host/.gitignore, tests/host/test_netdev*.c, tests/host/test_vfs_socket.c, tests/host/test_ping*.c, tests/host/test_supervisor_perm*.c, tests/host/stubs/**, tests/board/net-fix-01*.yaml, .github/workflows/ci.yml, docs/dev/abi.md, docs/dev/networking.md, docs/dev/posix-conformance.md, docs/adr/079-network-interfaces-netdev-layer.md, docs/adr/013-network-architecture.md, ROADMAP.md, CHANGELOG.md, project/legacy-audit.md, .knowledge/**
Depends on: NET-CORE-01 (merged, PR #268, spec specs/SPEC-net-core-01-netdev-layer.md, ADR 079). NET-SVC-01 starts after this spec is merged.
Delivered when: the verifier approves AC1-AC17. Before merge, the orchestrator's headless board runs pass: AC18 on the T-Embed (USB 3-4) and the M5Stack Core (/dev/ttyUSB0), and on the CardPuter (USB 3-2) if it is connected; AC19 (ping) on the T-Embed (done 2026-12-20, record below); AC20 (RAM) on the M5Stack Core.
Verified: factory-run-20261220-115207

Not in scope: every bspgen-generated file, `boards/**`, `profiles/**`, `dependencies.lock`, `libdune/**`, `apps/system/wifi_daemon/**`, `apps/system/bin/iw/**`, `kernel/duneos_kernel/src/drivers/net/drv_eth.c`, `arch/xtensa_esp32/**`, `third_party/**`.

# SPEC — NET-FIX-01: netdev follow-ups (ap0 receive race, DHCP switch and gateway, ifconfig everywhere, review items) and the ICMP ping regression

## Context

- **Origin.** NET-CORE-01's verifier and review, and the orchestrator's board runs of 2026-12-20. Close these before NET-SVC-01 calls the new netdev calls (method switch, gateway, DHCP server).
- **Base.** origin/main after `521c137d` (NET-CORE-01 merge). `DUNEOS_ABI_VERSION` is 13 (`abi.h:105`).
- **1. Receive race on `ap0`** (`netdev.c`). Round 1 of NET-CORE-01 (`86d105b2`) added a `ready` flag set after `netif_add` and cleared before `netif_remove`, but a time-of-check/time-of-use window remains: `netdev_rx` reads `ready` inside the critical section, leaves it, and later calls `s->nif.input(p, &s->nif)`. `reconcile()` on the TCP/IP thread can meanwhile remove and re-add the transient interface; the re-add does `memset(&s->nif, 0, …)` before `netif_add`. A frame from the WiFi driver task (`wifi_ap_netif.c` `ap_rx_cb`) that passed the check before the remove can call a NULL `input` or post to an interface being removed. `ap0` is `NETDEV_F_TRANSIENT`, removed and re-added on every AP stop/start.
- **2. Switch to DHCP, and the gateway.** Round 1 clears a leftover static address before `dhcp_start` only inside `if (carrier)` in `reconcile()`: a switch to `dhcp` with carrier down leaves the old static address on the lwIP netif while `getifaddrs`/`SIOCGIFADDR` report none (registry copy cleared by `netdev_set_method`). A gateway set by `SIOCADDRT` → `netdev_set_gateway` on a `dhcp` interface is overwritten at the next lease event: `netdev_ext_cb` copies `netif_ip4_gw()` into `s->gw` on every `LWIP_NSC_IPV4_*` change. Linux: routes are separate from addresses; an administrator route survives a DHCP renewal (the client replaces only its own route, and only when the offered router changes); the kernel deletes a route whose gateway is no longer on-link; reconfiguring static → DHCP removes the static address before the client runs.
- **3. `ifconfig` on boards without WiFi.** `ifconfig.c` calls `socket(AF_INET, SOCK_DGRAM, 0)` unconditionally; `socket` is exported only inside `#ifdef CONFIG_DUNEOS_DRV_WIFI` (`symbols.c:989-1031`); netdev sources compile only under `CONFIG_DUNEOS_DRV_WIFI` (`sources.cmake:209-219`). `getifaddrs`, `freeifaddrs`, `if_nametoindex`, `if_indextoname`, `duneos_wifi_get_info`, `duneos_eth_get_info` are exported on every board (stubs `symbols.c:51-73`). On a board without WiFi (`esp32c3-devkitc`, `esp32p4-devkitm`, `esp32s3-qemu`, `esp32s3-qemu-psram`) the loader refuses `ifconfig` (LOADER-01) or `symcheck.missing_for_absent_driver` leaves it out. On a WiFi build with WiFi not started, `duneos_sock_socket` returns -1/`ENETDOWN` (`vfs_socket.c:358-366`) and `ifconfig` goes on without a socket — untested. `lo` is listed only when lwIP runs (`netdev.c:499`).
- **4. Review items.** `netdev_ioctl.c:96` (`route_iface`, `rt->rt_dev`) and `:364` (`duneos_if_nametoindex`) validate 1 byte with `duneos_supervisor_check_user_ptr(p, 1)` then `strnlen` up to `DUNEOS_IF_NAMESIZE` (16). `netdev_dhcps_lease` (`netdev.c:901`) returns `-EINVAL` for an unknown handle where every other `netdev_*` call returns `-ENODEV`. `SIOCGIFINDEX` is handled (`netdev_ioctl.c:62`, `:188`) but missing from `docs/dev/abi.md:203-206`. `supervisor.h` gained `duneos_supervisor_perm_permit(uint32_t perm, const char *what)` (defined `supervisor.c:2152`) outside NET-CORE-01's scope: kernel-internal (only caller `netdev_ioctl.c:148`, not exported), reuses `current_owner()` (captured app by its own manifest, API thread by its creator's, unattributed task holds none — ADR 046/047), one `klog_w` and `-EPERM` on denial, errno untouched. Judged correct; missing: the scope record and a test of the real function (host suites stub it: `test_netdev.c:41`, `test_vfs_socket.c:435`, `test_wifi_ap.c:125`).
- **5. ICMP ping: no reply.**
  - Symptom: on the T-Embed (USB 3-4), associated to the bench network, `ping <gateway> 4` and `ping 1.1.1.1 3` lose 100% on `521c137d`, `9729f0c2` and `5b4556f6` (before WIFI-AP-01, kernel built from a clean sdkconfig). `run tcp_client` (HTTP over TCP, DNS) works on all three.
  - **Orchestrator evidence of 2026-12-20, already collected (AC19 step 3 partially done):** the bench PC, on another routed subnet, pings the bench gateway (0% loss) **and pings the T-Embed's DHCP address (3/3 replies, 13-57 ms)** while the T-Embed's own `ping` of that same gateway gets nothing. So the radio RX path, lwIP's ICMP echo responder and routing work, and the gateway answers ICMP: the fault is in the board's **raw-socket receive path or in `ping` itself** (receive of `SOCK_RAW`/`IPPROTO_ICMP` datagrams through the native socket VFS, `select()` readiness on a raw socket, what `ping` links or how it parses), not the network.
  - Last recorded successes (ROADMAP §6): N3 2026-12-17 (internet ping), POSIX-06 2026-12-17 ("ping 0% loss"), VFS-NATIVE-01 S3 R5 at `140cd52e` 2026-12-18 ("`ping` 4/4", both boards), SDK-SLIM-01 2026-12-18 ("ping OK"). Regression window `140cd52e..5b4556f6`. In that window no first-parent merge touches `kernel/duneos_kernel/src/vfs/`, `kernel/duneos_kernel/src/drivers/net/` or `apps/system/bin/ping/`.
  - Suspects from `git log 140cd52e..5b4556f6`: **#227 `88b3ad30`** (`purelibc.py`: which libc/libdune members link into an app); **#236 PORT-P4-01 `75c9f1d2`** (`builder.py`, `relocprune.py`, `symbols.c` RISC-V atomics, "keep a partly linked libdune member in pass 1" `104e01c8`); **#238 PORT-P4-08 `4efff487`** (`applibc.py`, `libc_pure.yaml` +114 members — could change what `ping` links, or the app-side layout of `struct timeval`/`fd_set` used by ping's `select()`); **#239 SCRIPT-04 `99004179`** (shell built per board); **#256 IR-03b `8dc5c2f0`** (`sdkconfig.defaults` RMT placement, unlikely).
  - `ping.c` prints `Request timeout for icmp_seq N` both when `select()` times out and when the first datagram read is not its echo reply; it reads one datagram per sequence and does not show whether `select()` waited 1 s or returned at once. No host test opens a `SOCK_RAW`/`IPPROTO_ICMP` socket through the native socket VFS.

## Scope

1. **`ap0` receive race.** No receive call concurrent with an interface removal or re-add ever calls a NULL or stale lwIP `input`. A frame arriving while not ready is dropped, counted in `rx_dropped`, its pbuf freed. Holds for every transient netdev interface.
2. **Method switch and gateway (Linux-consistent, Q1/Q2).** The lwIP netif and the registry agree at every point a caller can observe (`getifaddrs`, `SIOC*`, default route). Switching to `dhcp` removes any static address from the stack at once, carrier or not. A gateway set by `SIOCADDRT` on a `dhcp` interface is an administrator route: survives renewals and rebinds, wins over the lease router; `SIOCDELRT` removes it and the lease router applies again. An administrator gateway that becomes off-link (address removed, or changed to a subnet not containing it) is dropped. Reads report the effective value. ADR 079 and `docs/dev/networking.md` state the rule.
3. **`ifconfig` loads and runs on every board**: no WiFi driver, WiFi driver present not started, WiFi associated. With no stack running it lists no interface, prints `no default route`, exits 0. `lo` whenever lwIP runs (Q3). Mechanism Q4: `socket` exported on every build; without the network layer it returns -1/`EAFNOSUPPORT`.
4. **Review items.** Every app pointer the netdev ioctl/enumeration code reads is validated for the full length read. `netdev_dhcps_lease` → `-ENODEV` for an unknown handle, `-EINVAL` for NULL `mac`/`ip`. `docs/dev/abi.md` lists `SIOCGIFINDEX`. The `supervisor.h` addition is kept, recorded here, and covered by a host test of the real `duneos_supervisor_perm_permit`.
5. **Ping regression.** Find the cause, fix it, add a regression test that fails on the broken tree. Builder (host): investigation table (AC12), binary diff of `ping.dap` for `lilygo-t-embed-cc1101` at `140cd52e` vs the fix base (AC13), raw ICMP host test (AC14), `ping` that tells the failures apart (AC15). Orchestrator (board): AC19 diagnosis, bisection on the T-Embed if needed. The network has been cleared by the evidence above; if the Builder nevertheless concludes the code is not at fault, the PR must explain the PC → board ping result.
6. **RAM.** State the static cost in bytes of every kernel change; measure idle internal free on the M5Stack Core before and after (AC20).
7. **Builder rules.** Never `git commit --amend`. `git add`/commit before any test that reads the index. `git submodule update --init` if submodules are missing. No WiFi credential, SSID, BSSID or full MAC in any file, commit, log, transcript or argv; never read or print `/data/wifi/known.yaml`. No sound, no motors. `docs/` stays product documentation (no ticket IDs).

## Acceptance criteria

### Build and gates
- [ ] AC1 — **Builds.** `python3 tools/dbt.py flash kernel --build-only` passes with no new warning for `m5stack-core`, `m5stack-cardputer`, `lilygo-t-embed-cc1101`, `guition-jc4880p443c`, `kincony-A16`, `esp32s3-devkitc`, `esp32c3-devkitc`; `python3 tools/dbt.py buildall` passes; CI kernel builds green.
- [ ] AC2 — **Gates.** `python3 tools/dbt.py test` green (`make -C tests/host test`, `pytest tools/dbt/tests`); `test_wifi_driver_portable.py`, `test_lwip_confinement.py`, `test_esp_vfs_allowlist.py` pass; every pre-existing case of `test_netdev*.c`, `test_vfs_socket.c`, `test_wifi_ap.c`, `test_wifi_netif.c`, `test_drv_wifi.c`, `test_wifi_hosted.c` still exists under its name (verifier diffs the case lists against `521c137d`); CI pytest `FLOOR` raised by the new count, with a comment.

### 1. Receive race
- [ ] AC3 — **Race case.** A named case in `tests/host/test_netdev.c` compiles the shipped `netdev.c` and, through a stub hook, runs a full `ap0` remove + re-add (the `reconcile` path) between `netdev_rx`'s readiness check and its hand-off to lwIP: no call through a NULL `input`; the frame is delivered to a ready interface or dropped with `rx_dropped` +1; stub pbuf allocations balance. The PR records that the case fails (or traps on NULL `input`) on `521c137d`'s `netdev.c`.
- [ ] AC4 — **Stopped AP.** After `wifi_ap_netif_stop`, a frame passed to `netdev_rx` for `ap0` returns a negative errno or raises `rx_dropped` (as the ADR states) and never reaches the lwIP stub.

### 2. Method switch and gateway
- [ ] AC5 — **Switch with carrier down.** A static `wlan0` (address, netmask, gateway) with carrier down, switched to `dhcp`, leaves no address on the lwIP stub netif (`netif_ip4_addr` = 0) and none in `getifaddrs`/`SIOCGIFADDR`, before any carrier event. Same with carrier up, before the lease.
- [ ] AC6 — **Gateway survives renewal.** On a `dhcp` interface with a lease (router R1), `SIOCADDRT` gateway G (on-link) makes G effective; a renewal with R1 keeps G; a rebind with R2 keeps G; `SIOCDELRT` gives R2; a lease without router option and no administrator gateway gives no default route on that interface.
- [ ] AC7 — **Off-link drop.** An administrator gateway is dropped and the default route recomputed when the lease or static address changes to a subnet not containing it, and when the address is removed (method `none`).
- [ ] AC8 — **Docs.** ADR 079 addendum states Scope 2's rules; `docs/dev/networking.md` states them in product terms; `test_wiki_is_product_docs.py` passes.

### 3. ifconfig everywhere
- [ ] AC9 — **Imports resolve on every board.** `tools/dbt/tests/test_ifconfig_every_board.py` builds each board's config set with `symcheck.board_configs()` for every `boards/*/board.yaml` (from the index) and asserts every name `ifconfig.c` imports is in `symcheck.exported_names(symbols.c, configs)` (import list from the built ELF where present, else a fixed list checked against the source). Negative case recorded: fails on `521c137d`'s `symbols.c` for `esp32c3-devkitc`.
- [ ] AC10 — **Three runtime states (host).** A host case runs `ifconfig`'s main path (or its pure unit plus a socket stub) and asserts exit 0 and exact output in: (a) `socket` → -1/`EAFNOSUPPORT`, empty `getifaddrs`: `no default route` only; (b) `socket` → -1/`ENETDOWN`, empty list: same; (c) `lo` and `wlan0` listed: one block each, then the default-route line.
- [ ] AC11 — **No-network `socket`.** On a build without `CONFIG_DUNEOS_DRV_WIFI`, `socket()` resolves and returns -1, errno `EAFNOSUPPORT`. `DUNEOS_ABI_VERSION` bumped to the next free number, additive, history bullet naming the export (Q5); `docs/dev/abi.md` matches; `ifconfig`'s `required_abi_version` stays 13.

### 4. Review items
- [ ] AC12a — **Full-length pointer checks.** A case passes an `rt_dev` and an `if_nametoindex` name whose first byte is inside the app bounds and next 15 outside, no NUL in the first byte: both refuse (`-EFAULT`/`EFAULT`, or 0 for `if_nametoindex`) and no byte outside the bounds is read (stub checker records ranges). A grep test fails any `check_user_ptr(…, 1)` or `check_app_writable_ptr(…, 1)` under `kernel/duneos_kernel/src/drivers/net/`.
- [ ] AC12b — **errno consistency.** `netdev_dhcps_lease(bad_handle, mac, &ip)` → `-ENODEV`; `netdev_dhcps_lease(h, NULL, &ip)` → `-EINVAL` (named case).
- [ ] AC12c — `docs/dev/abi.md` lists `SIOCGIFINDEX`.
- [ ] AC12d — **perm_permit.** A host case compiles the real `duneos_supervisor_perm_permit` (in `supervisor.c`, or a unit split from it with no behaviour change) and asserts: slot task with `NET_ADMIN` → 0; without → `-EPERM` and exactly one `klog_w`; a captured run judged by its own manifest; unattributed task → `-EPERM`; errno unchanged. `grep perm_permit symbols.c` is empty.

### 5. Ping
- [ ] AC12 — **Investigation table** in the PR description: one row per first-parent merge in `19681f79..5b4556f6` touching a socket, lwIP, `symbols.c`, `ping` or app-build path (`purelibc.py`, `libc_pure.yaml`, `applibc.py`, `builder.py`, `relocprune.py`, `toolchain/`, `sdkconfig.defaults`): commit, what it changed on the ping path, verdict (cleared with reason, or suspect).
- [ ] AC13 — **Binary diff.** `ping` built for `lilygo-t-embed-cc1101` at `140cd52e` and at the fix base, in separate worktrees under `/home/naej/repos/DuneOS.harness-wt/_tmp/wt/` (never under `/tmp`: it is a small RAM tmpfs; the AC13 measurements below are already recorded, so do not rebuild them unless a new diff is needed); the PR records for each: undefined imports, section sizes, relocation counts, names of every libc/libdune member linked in. Every difference explained.
- [ ] AC14 — **Raw ICMP host test.** A named case in `tests/host/test_vfs_socket.c` (or `tests/host/test_ping_raw.c`) drives, through the shipped `vfs_socket.c` and native select/poll: `socket(AF_INET, SOCK_RAW, IPPROTO_ICMP)`, `sendto`, a stub receive event carrying an IPv4 header plus an echo reply, `select()` with a 1 s `struct timeval`. Asserts: readable before the timeout; `recvfrom` returns the datagram with its IP header intact and the source address filled; with no event, `select()` returns 0 only after the stub clock advanced the full timeout. The app-header layout of `struct timeval` and `fd_set` matches the kernel's (`test_libc_layout.py` / `libc_layout.json` gain `fd_set` if absent). If the cause is elsewhere, a regression test at the layer of the cause is added too, shown failing on `5b4556f6`.
- [ ] AC15 — **ping tells failures apart.** `ping` reads datagrams until its per-sequence deadline instead of judging only the first, ignores ICMP that is not its echo reply (as Linux `ping`), prints with `-v` one line per ignored datagram (type, code, id, seq), prints a timeout only once the deadline passed. A host test of the matching unit (pure function over a received buffer) covers: echo reply with our id/seq, another id, an echo request, a short datagram, IHL > 5. `ping`'s manifest permissions unchanged unless the cause requires it (reason stated).
- [ ] AC16 — **Fix, or a cleared code path.** Amended by the orchestrator on 2026-12-20 after the AC19 board run (record below): the raw-socket receive path, reply matching and the checksum are proven on the board. Met when AC14's regression test passes, the PR states that no code cause was found in the raw-socket path and cites the AC19 record, and the remaining wire-side question (does the echo request reach the network, does the network drop it) is a ROADMAP item with the deciding `tcpdump` check. No fix is claimed.
- [ ] AC17 — **Docs and records.** `CHANGELOG.md` entry; ROADMAP §6 board-run row; `docs/dev/posix-conformance.md` if a raw-socket behaviour changed; `project/legacy-audit.md` row if the socket layer's `api_msg`-on-caller-stack item is touched.

### Board runs (orchestrator, headless, `tests/board/net-fix-01.yaml` checked in by the Builder)
- [ ] AC18 — **LEG-37 and functions.** Three cold boots each on the T-Embed (3-4) and the M5Stack Core (`/dev/ttyUSB0`; opening the port resets it), plus the CardPuter (3-2) if connected, default profiles: boot reaches the launcher; `klog` shows no stack canary, end-of-stack watchpoint, task-watchdog or `alloc failed`; boot-stack peak recorded; `ping <gateway> 4` and `ping 1.1.1.1 3` each report ≥ 1 reply; `run tcp_client` gets its page; `ifconfig` before WiFi is started exits 0 and prints `no default route`; `ifconfig` after association prints `default via … dev wlan0`; a 20-iteration AP stop/start loop shows no reboot and no alert. Transcripts redact SSID, BSSID and MAC.
- [ ] AC19 — **Ping diagnosis (T-Embed).** Recorded in the PR: `ifconfig wlan0` rx/tx counters before and after `ping <gateway> 10` (tx rises ≥ 10); `ping -v <gateway> 4` (do echo replies or other ICMP reach the socket; did each timeout take ~1 s); the PC → board ping above (already 3/3); if replies never reach the socket, flash `140cd52e` on the T-Embed and repeat, then bisect AC12's suspects until one commit is named.
- [ ] AC20 — **RAM.** Static `.bss`+`.data` growth of the kernel in bytes (map diff, M5Stack Core build), ceiling 64 B. On the M5Stack Core: idle internal free and largest free block after boot to the launcher, WiFi not started, 3 boots on `521c137d` and 3 on the fix; median idle drop ≤ 256 B. Flash cost of the `socket` stub export stated.

## Out of scope
- Ethernet on netdev and lwIP on boards without WiFi (NET-CORE-02); `lo` appears only where lwIP runs.
- Daemons, config files, the `ap` CLI, settings app (NET-SVC-01).
- Routing beyond the per-interface default gateway, IPv6, `SO_BINDTODEVICE`, netlink, `SIOCSIFFLAGS` (stays `EOPNOTSUPP`).
- Moving the socket layer's `api_msg` off the caller's stack (open ROADMAP §5 item).

## Risks
- **LEG-37**: the rx-path change touches the frame path of every WiFi board; a lock or reference per frame must not block in the WiFi driver task's receive callback (it belongs to the blob).
- **Frames already queued to `tcpip_input`** before a removal are processed after it; `struct netif` is static so not a use-after-free, but the ADR addendum states what is guaranteed.
- **Gateway semantics change what NET-SVC-01 builds on**: a daemon that sets a gateway on a DHCP interface keeps it across renewals and must delete it to fall back to the lease.
- **ABI bump**: additive; if another branch bumps first, take the next free number.
- **Bisection cost**: each T-Embed flash goes through `dbt reboot --download` with no physical reset (battery); no untested risky operation.
- **RAM**: every byte counts on the no-PSRAM M5 Core and CardPuter; AC20 bounds it.

## Decisions (open questions with defaults)
- Q1 — Switching to `dhcp`: clear the static address at once, or keep it until the lease binds? Default: at once, carrier or not (Linux reconfiguration; the registry already reports none).
- Q2 — Hand-set gateway on a `dhcp` interface: (a) overwritten by the lease, (b) kept across renewals and winning until `SIOCDELRT`, (c) refused `EBUSY`? Default: (b), with AC7's off-link drop.
- Q3 — `ifconfig` with no stack: list nothing, or start lwIP to show `lo`? Default: list nothing, print `no default route`.
- Q4 — How `ifconfig` loads without WiFi: (a) export `socket` everywhere as a -1/`EAFNOSUPPORT` stub; (b) avoid `socket`; (c) weak import? Default: (a), like the existing always-exported stubs.
- Q5 — Does (a) bump `DUNEOS_ABI_VERSION`? Default: yes, additive.
- Q6 — Who bisects? Default: the orchestrator on the T-Embed after AC12/AC13 narrow it.
- Q7 — `ping -v` and reading until the deadline in scope? Default: yes.

## Investigation record

Material for the PR description. Measured on the Builder's host, 2026-12-20; no board was touched.

### AC3 — the race case fails on NET-CORE-01's `netdev.c`

`test_rx_races_the_removal_of_a_transient_interface` fails against `521c137d`'s `netdev.c`: `netdev_rx` returns 0 instead of `-ENETDOWN` and the frame reaches the lwIP stub (confirmed by the Verifier, round 1).

### AC12 — first-parent merges of `19681f79..5b4556f6` on the ping path

Paths read per merge: `git diff <merge>^1 <merge> --name-only`, filtered to socket, lwIP, `symbols.c`, `ping`, libdune and the app-build files. Two facts clear most rows at once:

- **Net code is byte-identical** between `140cd52e` and `5b4556f6`: `git diff --stat 140cd52e 5b4556f6 -- kernel/duneos_kernel/src/vfs kernel/duneos_kernel/src/drivers/net arch/xtensa_esp32s3/hal/hal_lwip_glue.c arch/xtensa_esp32s3/hal/hal_wifi.c arch/xtensa_esp32s3/hal/lwip_start_idf.c kernel/duneos_kernel/src/api.c kernel/duneos_kernel/include/duneos/socket.h kernel/duneos_kernel/include/duneos/api.h apps/system/bin/ping libdune/src/libdune_fs.c libdune/src/libdune_time.c libdune/src/libdune_sys.c` prints nothing.
- **`ping.dap` is byte-identical** whether built with the tooling of `140cd52e` or of `521c137d` (AC13 below), so no build-path merge changed what `ping` is.

| Merge | PR | What it changed on the ping path | Verdict |
| --- | --- | --- | --- |
| `961a8b6b` | #219 OSAL-04 | `hal_wifi.c`, `lwip_start_idf.c`, `drv_wifi.c`, `drv_raw80211.c`: radio start behind `hal_wifi.h` | Cleared: before `140cd52e`, whose board run pinged 4/4 |
| `f58207ff` | #220 | lwIP seam, `vfs_socket.c`, `socket_abi_freeze.c`, `hal_lwip_glue.c`, `sdkconfig.defaults` | Cleared: before `140cd52e` (and N3/POSIX-06 pings) |
| `ebea5a5c` | #221 OSAL-03 | `applibc.py`, `purelibc.py`, `libc_pure.yaml`, `builder.py`: app libc | Cleared: before `140cd52e`; same `ping.dap` bytes |
| `c9ac1fcb` | #222 | `symbols.c`, `sdkconfig.defaults`: `esp_vfs` purge | Cleared: before `140cd52e` |
| `18bb7df0` | #223 | `sdkconfig.defaults`, `toolchain/`: ESP-IDF de-coupling | Cleared: before `140cd52e` |
| `da107327` | #224 RAM-GC-01 | `builder.py`, `app_gc_xtensa.ld`: gc-sections in the app link | Cleared: before `140cd52e` |
| `b18f9e50` | #225 | `socket.h`, `vfs_socket.h`, `vfs_socket.c`, `symbols.c`, libdune env/key | Cleared: before `140cd52e` |
| `140cd52e` | #226 SDK-SLIM-01 | `libdune_prefs.c` | Last good: `ping` 4/4 on both boards (ROADMAP §6) |
| `88b3ad30` | #227 | `purelibc.py`, `builder.py`: duplicate-member fix | Cleared: same `ping.dap` bytes |
| `1081c5ed` | #234 | `builder.py` | Cleared: same bytes |
| `75c9f1d2` | #236 PORT-P4-01 | `symbols.c` (RISC-V atomics, `#if __riscv` only), `builder.py`, `relocprune.py`, `toolchain/esp_idf.py`; `loader.c` RISC-V relocation split | Cleared for the app image (same bytes); `symbols.c` rows are RISC-V only. The `loader.c` change is the RISC-V `#ifdef` split: the Xtensa relocation code is the same text, only moved under `CONFIG_IDF_TARGET_ARCH_XTENSA` |
| `4efff487` | #238 PORT-P4-08 | `applibc.py`, `libc_pure.yaml` (+114 members), `relocprune.py`, `builder.py`, `toolchain/esp_idf.py` | Cleared: `ping` links no app-libc member (every libc name it uses is an export) and keeps its bytes |
| `99004179` | #239 SCRIPT-04 | `builder.py`; the shell is built per board, `sh` joins the T-Embed profiles | Build path cleared. **Suspect (runtime)**: `shell_cmds.c` (+1953 lines), `shell_wait.h`, `shell_jobs.h`, `shell_handoff.h` change how a foreground child is spawned, waited and stopped |
| `6373101d`, `0413e8fa` | #246, #248 PORT-P4-05/10 | `hal_wifi_hosted.c` (compiled only for an ESP-Hosted board), `duneos_hosted` component (excluded elsewhere) | Cleared: not built for the T-Embed |
| `28a577a0` | #251 NFC-02 | `libdune_prefs.c` | Cleared: not linked into `ping` |
| `8dc5c2f0` | #256 IR-03b | `sdkconfig.defaults`: RMT encoder and ISR in flash | Cleared for the network path; **minor suspect** only through timing of the T-Embed's IR driver |
| `a9f8e62a`, `154b9410`, `4295404b`, `550024d7`, `aa17b38d`, `0c95187b`, `5b4556f6` | #252-#258 | Radio, NFC, IR apps and drivers (`/dev/lirc1`, CC1101 async RX), no socket, lwIP or `ping` file | Cleared on the file list; **suspects by RAM and CPU only** (new T-Embed drivers, less free internal RAM) |
| all others (#228-#233, #235, #237, #240-#245, #247, #249, #250) | | No socket, lwIP, `symbols.c`, `ping`, app-build or `sdkconfig.defaults` file | Cleared |

### AC13 — `ping` for `lilygo-t-embed-cc1101`, two trees

Built in separate worktrees (at `140cd52e` and at `521c137d`, the fix base, whose `ping.c` is the original), board `lilygo-t-embed-cc1101`, `python3 tools/dbt.py build` from `apps/system/bin/ping`, inspected with `xtensa-esp32s3-elf-size`, `-nm` and `-readelf -r`.

| | `140cd52e` | `521c137d` |
| --- | --- | --- |
| `app.elf` | 5368 B | 5368 B, **`cmp` identical** |
| `.text` / `.rodata` / `.bss` / `.duneos_manifest` | 1696 / 393 / 4 / 118 | 1696 / 393 / 4 / 118 |
| Relocations | `.rela.text` 164 | `.rela.text` 164 |
| Undefined imports (17) | `__divdi3 __moddi3 atoi freeaddrinfo getaddrinfo inet_ntop memset recvfrom select sendto snprintf socket strchr strcmp strlen strncmp vsnprintf` | the same 17 |
| libdune members linked | `libdune_fs` (`open close read write`), `libdune_time` (`clock_gettime sleep`), `libdune_sys` (`__errno`), `libdune_ptr` (`__duneos_api_ptr`) | the same four |
| App-libc (`libc.a`) members linked | none | none |

There is no difference to explain: the toolchain, applibc, purelibc, relocprune and builder changes of the range leave this binary untouched. The regression is not in the image of `ping`. Layout facts that cross the API, `struct timeval` (16 B, offsets 0 and 8) and now `fd_set` (8 B, align 4, `FD_SETSIZE` 64), are equal on both sides (AC14).

### AC14 — layouts and the raw ICMP case

`libc_layout.json` gained `fd_set` and `FD_SETSIZE`; the app and kernel header sets agree. The raw ICMP case (`test_vfs_socket.c`) drives the shipped `vfs_socket.c`, unchanged since `140cd52e`, so it cannot fail on `5b4556f6` for a socket-layer reason.

### AC16 — the cause is not identifiable off-hardware

What the Builder can rule out, with evidence: the `ping` image (identical bytes), the app libc and libdune members it links (identical), the app/kernel layouts of `timeval` and `fd_set` (equal), the socket VFS, `select`, the lwIP seam, the WiFi HAL and `api.c` (source identical across the whole window), and the network (the PC pings the board). The ranked remaining suspects, for the orchestrator's T-Embed bisection (Q6):

1. **The shell's launch of a foreground child** (#239, `shell_cmds.c`, `shell_wait.h`, `sh`). The old `ping` printed `Request timeout` for any `select() <= 0`, so a `select` that returns -1/`EINTR` at once (a stop request pending against the child) looks exactly like a 1 s timeout and goes unseen in the transcript. `ping -v` and the elapsed time per line (AC19) decide it; flashing `140cd52e`'s shell with the current kernel separates it from the kernel.
2. **Free internal RAM and CPU on the T-Embed** after SUBGHZ-03/04, IR-03 and NFC-02 (new `/dev/lirc1`, async CC1101 receive, RMT), starving the raw socket's receive buffer; `free` before and after a ping tells.
3. **`loader.c`** (#236): the Xtensa relocation text is unchanged, but the load path was reorganised; `ping` loads and runs, so unlikely.
4. **`sdkconfig.defaults` RMT placement** (#256): no link to the network.
5. **Bench network** (gateway ICMP behaviour): contradicted by the PC reaching the board and the gateway.

Bisection plan: flash `140cd52e`, run `ping -v <gateway> 4`; then the shell of `5b4556f6` over the `140cd52e` kernel, and the reverse; the first commit that flips the result is #239 or one of the T-Embed driver merges (#233, #252, #254, #255). No regression test at the cause's layer can be written before then; `ping`'s new matching unit and the raw-socket case stay as the host coverage.

### AC20 — static cost of the kernel changes (layout, not a map diff)

`slot_t` in `netdev.c` gains `adm_gw` and `lease_gw` (4 B each) and the one-byte `pushing` and `rx_busy`. The two bytes fill the padding that already preceded `type` (six `bool`s, then a 4-byte enum), so only the two words count: 8 B per slot times `NETDEV_MAX` = 4, **32 B of `.bss`**, under the 64 B ceiling. Nothing else in the kernel is static RAM: `supervisor.c` gains a function and a header declaration, `netdev_nosocket.c` and `netdev_perm.c` are code. The flash cost of the `socket` stub export and the map diff on the M5Stack Core are left to the board build in the PR (not measured by the Builder).

### AC19 — orchestrator board run, 2026-12-20 (T-Embed, USB 3-4)

- **The earlier bisection runs did not test `ping`.** `ping` ships in `apps_sd` of `t-embed-full`, and those runs reflashed only the kernel and sysbin, so every one of them ran the same SD copy. The `140cd52e` run (100% loss) therefore says the kernel at `140cd52e` with the SD `ping` fails too; it clears no commit. A bisection must run `dbt system deploy --profile t-embed-full` at each step.
- **At `1ed017ca` (kernel, sysbin and SD apps):**
  - `ping -v 10.30.0.254 3`: only `Request timeout` lines. No ICMP of any type reaches the socket.
  - `ifconfig wlan0` around `ping 10.30.0.254 10`: TX packets 12 → 25, RX packets 54 → 124, errors and drops 0.
  - `ping -v 127.0.0.1 2` and `ping -v 10.30.0.138 2` (the board's own address): 2/2 replies, 3-4 ms, with the board's own echo request seen and ignored before each reply.
  - Pings of the bench PC (routed, another subnet), of its gateway and of 1.1.1.1: 0 replies. The PC pings the board: replies.
- **What that proves:** the raw-socket receive path, `select()` readiness, reply matching and the ICMP checksum are correct, because lwIP checks the checksum on input and the loopback round trip passes. What is left is that the echo request leaves lwIP but no reply comes back from the wire. Either the request never reaches the radio's air interface intact, or the network drops ICMP echo requests from the WiFi client subnet (stateful firewall: the inbound PC → board ping is allowed).
- **Deciding check (owner, needs root on the PC):** `sudo tcpdump -ni any icmp and host 10.30.0.138` while the board runs `ping 192.168.50.139 5`. No request seen → the board or the router drops it; requests seen without replies → the PC's own firewall. Until then AC16 cannot name a code cause, and the PR must say so, not claim a fix.
- **Decided the same day, without root:** the CardPuter (USB 3-2, `main` at `197383e0`, same WiFi) pings the T-Embed's address 3/3, and gets 0/3 from the gateway. Board-to-board ICMP over the radio works in both directions; only the router and what is behind it never answer. The bench PC, on a routed subnet, gets replies from that same gateway. The 10.30 network drops ICMP echo from its WiFi clients at the router: the cause is the network, not DuneOS. The ROADMAP item of AC16 records this, and a later ping check must target a host on the board's own subnet.

## Board run of 2026-12-20 (orchestrator)

Commit flashed: `679f67fd` (branch head) on all three boards: kernel, sysbin and SD apps (`t-embed-full`, `cardputer-full`, `m5stack-core-default`), plus `ap_smoke` side-loaded on the two SD boards. Baseline for AC20: `521c137d` on the M5Stack Core. Logs (SSID/BSSID lines dropped, MACs masked) under `/home/naej/repos/DuneOS.harness-wt/_tmp/m5run/`. The board script was run from a copy (`scripts/nf-ac18-wifi.yaml`): the ping target is the other board's 10.30 address (the router drops ICMP from the WiFi VLAN, see AC19), `wifi_daemon` is started after the first `ifconfig` (neither profile starts it at boot), and the AP loop uses `run -b ap_smoke` (`start` only restarts a stopped service: the checked-in `net-fix-01.yaml` step `start ap_smoke …` never starts the AP, and should be changed the same way). Each boot is a `dbt reboot` (T-Embed, CardPuter) or an EN pulse on the CP2104 (M5 Core); a T-Embed power cycle needs hands.

| AC | Board | Result | Figures |
| --- | --- | --- | --- |
| AC18 | T-Embed (3-4) | PASS | 3 boots, `nf-ac18-tembed-{1,2,3}.log`. Boot-stack peak 4536 / 4536 / 4552 of 5632 B. `ifconfig` before WiFi: exit 0, `no default route`; after association: `default via 10.30.0.254 dev wlan0`. `ping 10.30.0.117 10` (CardPuter) 10/10, `ping -v … 4` 4/4 each boot; `ifconfig wlan0` TX 12 → 23-24 across the 10-ping step. `run tcp_client`: `HTTP/1.1 200 OK` each boot. AP loop: 20 starts + 20 kills each boot, a 21st start shows `ap0` 192.168.4.1, `ps` afterwards has no `ap_smoke`; no reboot, klog of the boot clean (no canary, watchpoint, task watchdog, `alloc failed`). |
| AC18 | CardPuter (3-2) | PASS | 3 boots, `nf-ac18-cardputer-{1,2,3}.log`. Boot-stack peak 4532 / 4468 / 4436 of 5632 B. Same results: `no default route` then `default via 10.30.0.254 dev wlan0`; `ping 10.30.0.138` (T-Embed) 10/10 and 4/4; `tcp_client` 200 OK; 20+1 AP start/kill, `ap0` up on the last; no reboot, clean klog. |
| AC18 | M5Stack Core (`/dev/ttyUSB0`) | PASS for what the board can run; ping, `tcp_client`, post-association `ifconfig` and the AP loop PENDING | 3 boots (EN reset), `m5-boot-fix-{1,2,3}.log`: launcher in `ps`, clean klog, `ifconfig` exit 0 with `no default route`. Boot-stack peak 4280 / 4232 / 4232 of 5632 B. Pending because the M5 has no saved WiFi network (no station point can run), no SD card, and `m5stack-core-default` ships neither `tcp_client` nor `ap_smoke` in flash. |
| `ping 1.1.1.1 3` | T-Embed, CardPuter | 0/3 on every boot: the network, not DuneOS | The 10.30 router drops ICMP from its WiFi clients (AC19 record above); board-to-board ICMP passes 14/14 per boot. Not counted against AC18. |
| AC20 | M5Stack Core | PASS | Static: `.dram0.bss` 50584 → 50616 (+32 B), `.dram0.data` 17471 → 17471 (+0): **+32 B**, ceiling 64 B (`xtensa-esp32-elf-size -A` of both `duneos.elf`). Idle after boot to the launcher, WiFi not started, 3 boots each: `521c137d` internal free 66632 / 66632 / 66632, largest 47104 ×3; `679f67fd` 66596 / 66600 / 66600, largest 47104 ×3. **Median idle drop 32 B** (≤ 256 B), largest block unchanged. Flash: `duneos.bin` 1038848 → 1039424 B (+576 B, `.flash.text` +552, `.flash.rodata` +32) for the whole branch. The `socket` stub (`netdev_nosocket.c`) is linked only on boards without WiFi (`sources.cmake:221`), so it costs 0 B on all three bench boards; its flash cost on a no-WiFi board was not measured here. |

Runner artefact, not a product failure: in every AP loop 2 to 5 of the 20 `run -b ap_smoke` steps report "timed out after 30 s" (T-Embed 3/5/4, CardPuter 2/5/3 failures). The transcript of each shows `[bg] ap_smoke` (the app started), then ESP-IDF WiFi log lines (`wifi:Total power save buffer number`, `Init max length of beacon`) printed on the console over the shell's exit marker, so `dbt shell` misses the end of the command; the following `kill ap_smoke` succeeds every time. A script that tolerates this needs either the blob's console logging off during the run or a runner that resynchronises on the next prompt.
