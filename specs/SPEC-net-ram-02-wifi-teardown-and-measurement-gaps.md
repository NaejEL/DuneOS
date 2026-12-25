Status: APPROVED (orchestrator, owner autonomy mandate of 2026-12-20; owner priority: RAM is the top concern)
Blocking questions: none
Priority: 1
Depends on: NET-RAM-01 (branch factory/net-ram-01, merged first).
Delivered when: the verifier approves AC1-AC14 and the AC21 tooling. Before merge, the orchestrator's headless board runs AC15-AC21 pass: CardPuter (USB 3-2), M5Stack Core (`/dev/ttyUSB0`), T-Embed (USB 3-4) as peer and for LEG-37. AC20 adds the Guition (3-1) only if its build changed.
Files scope: specs/SPEC-net-ram-02-wifi-teardown-and-measurement-gaps.md, kernel/duneos_kernel/src/drivers/net/**, kernel/duneos_kernel/include/duneos/hal_wifi.h, kernel/duneos_kernel/include/duneos/netdev.h, kernel/duneos_kernel/include/duneos/netmem.h, kernel/duneos_kernel/include/duneos/wifi.h, kernel/duneos_kernel/include/duneos/net_stack.h, kernel/duneos_kernel/include/duneos/hal_lwip.h, kernel/duneos_kernel/include/duneos/ambient.h, kernel/duneos_kernel/CMakeLists.txt, kernel/duneos_kernel/sources.cmake, kernel/duneos_kernel/src/supervisor.c, arch/xtensa_esp32s3/hal/hal_wifi.c, arch/xtensa_esp32s3/hal/hal_wifi_hosted.c, arch/xtensa_esp32s3/hal/hal_raw80211.c, arch/xtensa_esp32s3/hal/lwip_start_idf.c, apps/system/wifi_daemon/**, apps/system/bin/iw/**, apps/system/bin/ifconfig/**, apps/system/bin/free/**, apps/user/test_netmem/**, profiles/m5stack-core-netram/**, boards/*/ram_budget.yaml, kconfig/sdkconfig.net-ram-probe, tools/dbt/rambudget.py, tools/dbt/netledger.py, tools/dbt/net_ram_components.yaml, tools/dbt/tests/**, tests/host/**, tests/board/net_ram_*.yaml, tests/board/net_tune/**, tests/board/net-fix-01.yaml, project/net-ram-ledger.md, docs/dev/**, docs/user/**, docs/adr/079-network-interfaces-netdev-layer.md, mkdocs.yml, ROADMAP.md, project/roadmap/**, CHANGELOG.md, .github/workflows/ci.yml, tools/netref/**, .knowledge/**
Verified: factory-run-20261220-160130

Scope additions (Builder, fix round): net_stack.h declares the radio-holder seam (`duneos_wifi_raw_acquire`/`raw_release`, the reap contract) shared by `drv_raw80211.c` and `drv_wifi.c`; hal_lwip.h gained the lwIP counter read (`hal_lwip_stats`) that `/tmp/state/lwipstats` publishes; ambient.h names that file (`AMBIENT_LWIPSTATS_PATH`); `sources.cmake` and `kernel/duneos_kernel/CMakeLists.txt` compile `lwipstats.c` and define `NETMEM_LWIPSTATS` only when `DUNEOS_NET_RAM_PROBE` is set (AC10).

Not in scope: every bspgen-generated file, `dependencies.lock`, `libdune/**`, `third_party/**`, `sdkconfig.defaults`, every existing profile (`profiles/m5stack-core-default/**` in particular), `kernel/duneos_kernel/include/duneos/abi.h` (see Q2).

# SPEC — NET-RAM-02: WiFi returns its RAM when nobody uses it, and the NET-RAM-01 measurement gaps

## Context

- **Board run of 2026-12-20** (`specs/SPEC-net-ram-01-network-ram-ledger.md`, section "Board run of 2026-12-20").
  - CardPuter, `cardputer-full`:
    - idle free is 132420 B;
    - after `run -b wifi_daemon`, association, `kill ap_smoke`, `iw disconnect` and `stop wifi_daemon`, free is 84860 B. 47560 B is not returned. The bound was 1 KiB, so AC17 point 6 failed.
    - Netmem rows: driver init −31952, lwIP start −4024, `wlan0` attach −532, associated −1748, disconnected +2156, `ap0` link up −4428, addressed −356, `ap0` down +3452. They add up to about −37.4 KB, which leaves ~10 KB unattributed.
  - M5Stack Core, `m5stack-core-default`, `wifi_daemon` with no saved network:
    - the driver never initialises;
    - after `stop wifi_daemon`, free is 54480 B against an idle of 63300 B, so 8820 B is not returned.
    - Its idle figure is 3332 B below the 66632 B measured on `521c137d`. Nothing attributes the difference.
- **No teardown path exists in the code.**
  - `duneos_wifi_init()` (`drv_wifi.c:91-149`) is lazy and one-way. It sets `s_initialized` and never clears it.
  - `hal_wifi_init()` (`hal_wifi.c:85-109`) runs `nvs_flash_init`, `esp_event_loop_create_default` and `esp_wifi_init`.
  - `hal_wifi.h` declares `hal_wifi_stop()` (`:188`, which is `esp_wifi_stop`) and no deinit.
  - `duneos_wifi_sta_disconnect()` (`drv_wifi.c:310-324`) only stops the radio.
  - The soft-AP is the only per-process radio use the kernel reaps: `duneos_wifi_ap_reap(pid)`, called from `supervisor.c:1264`. The station side and `/dev/raw80211` (`drv_raw80211.c:49`) have no owner.
  - lwIP's TCP/IP thread (`hal_lwip_start` → `tcpip_init`, `lwip_start_idf.c:28-37`) has no stop in lwIP. It is a permanent one-time cost once started.
- **`ifconfig wlan0 down` cannot be expressed today.**
  - `netdev_ioctl.c:212`: `DUNEOS_SIOCSIFFLAGS` returns `-EOPNOTSUPP`.
  - `netdev_info` reports `DUNEOS_IFF_UP` from `present` only (`netdev.c:733`).
  - The registry already removes a transient netif when carrier goes away (`netdev.c` `reconcile`, `netif_remove` at `:404`). ADR 079 gives the registry the netif lifecycle.
- **Station joins persist.**
  - `iw join <ssid> <psk>` writes the saved-network file (`iw.c:150-184`, `known_yaml_save`).
  - `wifi_daemon` `cmd_join` refuses any SSID that is not in that file (`wifi_daemon.c:356-372`), so no join is possible without one.
  - Owner rule: an automated test never reads or writes the saved-network file and never uses a password. The 2026-12-20 run therefore could not run any station-joins-the-test-AP point, or any M5 station point.
- **Measurement gaps.**
  - `m5stack-core-default` ships neither `ap_smoke` nor `test_netmem`, and the M5 has no SD card.
  - `CONFIG_LWIP_STATS` (`kconfig/sdkconfig.net-ram-probe:9`) is on in the calibration build, but no shipped command prints the counters.
  - The netmem record listed the driver-init and lwIP-start rows only from the third `free` reading after association.
  - `boards/m5stack-cardputer/ram_budget.yaml` `network.modes.sta` still carries the 2026-12-15 figure, not the 2026-12-20 run.
- **Board-script bugs** (`tests/board/net_ram_*.yaml`):
  - `start ap_smoke …` only restarts a stopped service; it needs `run -b ap_smoke …`;
  - `test_netmem sink 5601 400` exceeds `PROBE_MAX_SECONDS` 120 (`apps/user/test_netmem/probe_core.h:15`);
  - `iw reconnect` assumes `wifi_daemon` is running, which it is not on `cardputer-full`;
  - `iw reconnect` also relies on the saved-network file.
- **Design direction (Linux-like).** The kernel provides the mechanism: the driver goes down when its last user goes away, or on an explicit interface down. The policy (when to bring the link up, and whether to react to a down) stays in `wifi_daemon` and in config.

## Scope

1. **Radio holders and teardown (kernel).**
   - A process holds the radio from its first successful WiFi call that needs it until it exits, is stopped or killed. The calls are `duneos_wifi_init`, `scan`, `survey`, `sta_connect` and `ap_start`, and an open of `/dev/raw80211` until that fd is closed.
   - When the last holder goes, and no interface is administratively up with a user, the kernel:
     - tears down the soft-AP and the station;
     - takes `wlan0` and `ap0` off the stack;
     - stops and deinitialises the radio driver through a new `hal_wifi_deinit()`;
     - records a netmem step.
   - A later WiFi call re-initialises lazily, with the existing pre-flight.
2. **Explicit down.** `SIOCSIFFLAGS` without `IFF_UP` on `wlan0` or `ap0`, plus `ifconfig <if> down|up`.
   - Clearing `IFF_UP` takes the link down and frees the radio if nothing else needs it.
   - A connect on an administratively down `wlan0` fails with `ENETDOWN` until it is brought up again.
   - `wifi_daemon` treats `ENETDOWN` as a user disconnect: it does not retry, and it does not bring the link up again.
3. **Honest ledger.**
   - What teardown returns and what stays for good (lwIP's TCP/IP thread, and whatever Q4 keeps) are separate, named figures in `ram_budget.yaml` and in the generated table.
   - The netmem record shows the teardown and keeps every step, whatever the order in which the record and the steps appear.
4. **Non-persistent open join.**
   - `iw join --temp <ssid>` connects to an open network for this session only. It never touches the saved-network file and never takes a password.
   - The daemon forgets that network on disconnect or when the link is lost.
5. **Measurement gaps.**
   - A dedicated M5 measurement profile.
   - lwIP counters readable on the calibration build.
   - Board scripts fixed and audited.
   - The M5 idle regression attributed.
   - The daemon's after-stop residue attributed.

## Acceptance criteria

### Teardown mechanism (host)
- [ ] AC1 — **Holder model.** `tests/host/test_drv_wifi.c` runs against a fake HAL that counts `hal_wifi_init`/`hal_wifi_deinit`. Each case is a named test:
  - (a) pid A calls `duneos_wifi_init`, A is reaped: exactly one deinit, and the `driver deinit` netmem step is recorded;
  - (b) A uses the station and B starts the AP. Reaping A leaves the AP up with no deinit. Reaping B takes the AP down, then deinits;
  - (c) an open `/dev/raw80211` fd keeps the radio up after every other holder is reaped, and closing it deinits;
  - (d) three init → reap cycles give init count 3 and deinit count 3, and a WiFi call after a deinit works;
  - (e) reaping a pid that never used WiFi calls no HAL function;
  - (f) a teardown while another task is inside `duneos_wifi_sta_connect` makes that call return `-1` (any errno) without a HAL call after the deinit.
- [ ] AC2 — **Registry after teardown.** In `tests/host/test_netdev.c`, after teardown:
  - `wlan0` and `ap0` are not present on the stack (the fake stack's netif count drops by the removed interfaces) and report no `DUNEOS_IFF_UP`;
  - `lo` is unchanged;
  - a re-init lists them again.
- [ ] AC3 — **Explicit down.** In `tests/host/test_netdev_ifconfig.c` (or a new host test):
  - `SIOCSIFFLAGS` without `IFF_UP` on `wlan0` returns 0, disconnects the station and is visible through `SIOCGIFFLAGS`;
  - with `ap0` down and no raw user, it deinits the driver;
  - `duneos_wifi_sta_connect` then returns `-1`/`ENETDOWN`;
  - setting `IFF_UP` again returns 0 and does not init the radio by itself;
  - the same on `ap0` stops the soft-AP (Q13), and its owner's later `duneos_wifi_ap_stop` returns 0;
  - on `lo` the call returns `-EPERM`.
  - `ifconfig`'s pure argument unit accepts `<if> down` and `<if> up`. A host test covers both and an unknown interface (non-zero exit, message).
- [ ] AC4 — **Daemon policy.** A host test of `wifi_daemon`'s decision logic (extracted into a pure unit if none exists) shows that a connect failing with `ENETDOWN` sets the same state as a user `DISCONNECT`, so no automatic retry follows until `RECONNECT` or `JOIN`.
- [ ] AC5 — **HAL seam.**
  - `hal_wifi.h` declares `int hal_wifi_deinit(void)`.
  - `hal_wifi.c` implements it (radio stop then driver deinit; tolerates "not initialised").
  - `hal_wifi_hosted.c` implements it or returns `-EOPNOTSUPP`, as Q3 decides. On `-EOPNOTSUPP` the driver keeps the radio up and logs one `klog_i`. `tests/host/test_wifi_hosted.c` covers the path.
  - A pytest on the git index asserts that no file under `kernel/duneos_kernel/src/drivers/net/` includes an `esp_*` header (OSAL-04 kept).

### Ledger (host)
- [ ] AC6 — **Returned vs permanent.**
  - `netmem.h` gains a `driver deinit` step (and a station-detach step if teardown removes `wlan0` separately).
  - `boards/<board>/ram_budget.yaml` `network` gains `permanent:`, with one figure per component that teardown cannot return: at least `lwip_tcpip_thread`, plus each part Q4 keeps. Each figure uses NET-RAM-01's value/source/date/commit form.
  - `tools/dbt/tests/test_net_ram_ledger.py` validates `permanent` for m5stack-cardputer and m5stack-core.
  - `dbt ram-ledger table` prints a "returned on teardown" and a "permanent" column, and the copy in `project/net-ram-ledger.md` stays byte-identical (the existing check).
- [ ] AC7 — **No lost steps.** `tests/host/test_netmem.c` gains a case: steps recorded before the published record exists appear in its first publication, in order.

### Non-persistent join (host)
- [ ] AC8 — **`iw join --temp`.** A host test of `iw`'s pure argument unit (extracted if needed):
  - `join --temp <ssid>` produces the temporary join command;
  - `join --temp <ssid> <anything>` and `join --temp` alone print the usage and return 2;
  - an SSID longer than 32 bytes is refused.
- [ ] AC9 — **Daemon side.** A host test of the daemon unit shows that a temporary join:
  - connects with no password;
  - does not enter the saved list used by auto-connect;
  - is not retried after a disconnect or a link loss;
  - is refused, with one log line, when the daemon's latest scan lists that SSID with an auth other than open (Q10).
  - A pytest on the index asserts that the temporary-join path of `wifi_daemon` and `iw` reaches no `known_yaml_save`/`known_yaml_store_write` call.

### Measurement gaps (host and build)
- [ ] AC10 — **lwIP counters on the calibration build.**
  - With `DUNEOS_NET_RAM_PROBE=1` the kernel publishes `/tmp/state/lwipstats`:
    - per memp pool: used, max, err;
    - for the mem heap: used, max, err;
    - for pbuf.
  - The file has a fixed size, is created before the first network step and is rewritten in place (ADR 034 addendum). It is refreshed at each netmem step and at each socket open and close.
  - A host test of its formatter passes.
  - On the default build the file is absent, and `dbt ram-ledger static --board m5stack-cardputer --check` passes unchanged.
  - `free`'s output is unchanged.
- [ ] AC11 — **M5 measurement profile.**
  - `profiles/m5stack-core-netram/profile.yaml` is `m5stack-core-default`'s `apps_flash` minus `bala`, plus `rm` (the board scripts remove the files `wifi_daemon` publishes), `ap_smoke` and `test_netmem`. Its `init_flash` is identical to the default's, so `bala_safe` stays the boot safety.
  - `python3 tools/dbt.py system check --profile m5stack-core-netram` and `system size` pass, or the profile carries a `known_shortfalls` entry with its figure.
  - `git diff origin/main -- profiles/m5stack-core-default` is empty.
- [ ] AC12 — **Scripts fixed and audited.** `tools/dbt/tests/test_net_ram_board_scripts.py` (index-reading) gains these failures, each with a recorded negative case, over `tests/board/net_ram_*.yaml`, `tests/board/net_tune/**` and `tests/board/net-fix-01.yaml` if present:
  - a `start ap_smoke`;
  - a `test_netmem sink|source|conns` duration above `PROBE_MAX_SECONDS`, read from `probe_core.h`;
  - an `iw join` without `--temp`;
  - an `iw reconnect`;
  - any `iw join`/`iw scan` step not preceded, in the same script, by a `run -b wifi_daemon` step;
  - `known` or `psk` anywhere (the existing words stay).
  - The scripts are rewritten to pass: station points join the peer's open AP with `iw join --temp`, and the AP is started with `run -b ap_smoke`. `PROBE_MAX_SECONDS` follows Q8, and `tests/host/test_netmem_probe.c` follows it too.
- [ ] AC13 — **M5 idle regression attributed.**
  - `project/net-ram-ledger.md` gains a section comparing the m5stack-core static map of `521c137d` with the merge base of this branch, built in a scratch worktree under `/home/naej/repos/DuneOS.harness-wt/_tmp/wt/` and never `/tmp`.
  - The section lists every component or archive whose `.data`+`.bss` changed by 64 B or more, with its delta, and gives the remainder of the 3332 B as "unattributed (runtime)".
  - If part of it is fixable, a ROADMAP row names it.
- [ ] AC14 — **Docs and gates.**
  - `docs/dev/network-memory.md` gains "What WiFi returns when it stops", which gives the permanent part.
  - The user docs of `ifconfig` and `iw` describe `down`/`up` and `--temp`.
  - ADR 079 has an addendum on administrative down and driver teardown.
  - `test_wiki_is_product_docs.py` passes.
  - CHANGELOG `[Unreleased]` has an entry.
  - The CI pytest `FLOOR` is raised by the new count.
  - ROADMAP has a TCP-stall investigation row (out of scope here) and the board-run rows of AC15-AC20 in §6.
  - `python3 tools/dbt.py test` passes.
  - `python3 tools/dbt.py flash kernel --build-only` passes with no new warning for m5stack-cardputer, m5stack-core, lilygo-t-embed-cc1101, guition-jc4880p443c and kincony-A16.
  - `python3 tools/dbt.py buildall` passes.

### Board runs (orchestrator, headless, checked-in `tests/board/net_ram_*.yaml`)

The T-Embed (3-4) is the peer, flashed with this branch.

- [ ] AC15 — **CardPuter teardown.** On `cardputer-full`:
  1. Record idle `free` and run `run -b wifi_daemon`.
  2. Run `iw join --temp` on the peer's open AP, then `run -b ap_smoke … --open`.
  3. `kill ap_smoke`, then `stop wifi_daemon`.
  4. Remove only the `/tmp` files `wifi_daemon` published (listed by name in the script).
  5. Check that free ≥ idle − `network.permanent` total − 1024 B.
  6. Check that the netmem section shows the `driver deinit` row.
  7. Check that `network.permanent` totals at most the measured `lwIP start` row + 512 B, plus the parts Q4 keeps, each measured.
  8. Repeat the bring-up and stop 3 times. Each post-stop free is within 1024 B of the first post-stop free.
  9. Check that `klog` has no canary, watchpoint or watchdog report.
- [ ] AC16 — **Explicit down.**
  - On the CardPuter, with `wifi_daemon` resident and associated through `--temp`, `ifconfig wlan0 down`:
    - free comes within 1024 B of the "daemon resident, driver never started" figure minus `network.permanent`;
    - `iw status` shows down, and 60 s later the daemon has not brought the link up again;
    - `ifconfig wlan0 up` followed by `iw join --temp` associates again.
  - The same sequence runs on the M5 with `m5stack-core-netram`.
- [ ] AC17 — **M5 teardown and daemon residue.** On `m5stack-core-netram`:
  - AC15's sequence passes with the same 1 KiB bound (Q5).
  - With the driver never started, `run -b wifi_daemon`, `stop wifi_daemon` and removing its `/tmp` files bring free back within 1024 B of idle. Before removing the files, the record gives their footprint (free before and after the removal).
  - The same residue measurement is recorded for the CardPuter.
- [ ] AC18 — **NET-RAM-01 pending points.** On both boards these are measured and recorded per NET-RAM-01's procedure:
  - NET-RAM-01 AC17 points 2-5 (the station is the peer's open AP through `--temp`);
  - AC18's per-unit figures and its AP station;
  - AC19's station `GET /`, for the baseline variant plus the `static_rx_2` and `dyn_rx_4` variants.
  - The M5 runs these with `m5stack-core-netram`.
- [ ] AC19 — **Calibration counters and modes.**
  - The calibration build runs once per board. `/tmp/state/lwipstats` is recorded at idle-associated and at the peak of a 30 s transfer.
  - `network.modes`, `per_unit` and `permanent` of both boards' `ram_budget.yaml` carry the figures of AC15-AC18, with commit and date.
- [ ] AC20 — **LEG-37.**
  - On the CardPuter, the M5 and the T-Embed, and on the Guition if its build changed:
    - 3 cold boots reach the shell or the launcher;
    - `free`, `ps`, `ifconfig` and `iw scan` run;
    - `klog` is clean.
  - The PR holds the transcripts.

- [ ] AC21 — **Reference: stock ESP-IDF on the same boards** (owner question of 2026-12-20: does DuneOS's network stack cost less RAM than ESP-IDF's own?).
  - The Builder adds `tools/netref/` (a script plus a minimal ESP-IDF project, built with the pinned ESP-IDF v6.0.1 in a scratch directory under `/home/naej/repos/DuneOS.harness-wt/_tmp/wt/`, never `/tmp`): ESP-IDF's own station path (`esp_netif` + default event loop + `esp_wifi`, as in its getting-started station example) and the same for a soft-AP. It prints internal free and largest block before `esp_netif_init`, after `esp_wifi_init`, after association (or AP up) and after `esp_wifi_stop` + `esp_wifi_deinit`. The lwIP and WiFi Kconfig values are the same as DuneOS's defaults for that board, so the comparison is of the stacks, not of the tuning.
  - The station joins an open AP (the peer board's `ap_smoke --open`); the reference project carries no password and reads no saved network.
  - Orchestrator board run: the reference runs on the CardPuter and the M5 Core. `project/net-ram-ledger.md` gains a table "DuneOS against stock ESP-IDF" with, per board and per mode, the WiFi-attributable cost on each side (free before bring-up minus free in the mode), the largest block, and what stock ESP-IDF returns on deinit against AC15. Figures only; any gap gets one line of attribution from the netmem rows.

## Out of scope
- The 4 kBps / 136192 B receive stall into the CardPuter (NET-RAM-01 AC18). It looks like TCP, not RAM. It gets a ROADMAP row only (AC14).
- Stopping lwIP's TCP/IP thread or patching lwIP or the blob. The thread is recorded as permanent.
- Changing any `sdkconfig.defaults` value or default profile, and tuning knobs (NET-RAM-01 AC14 owns that).
- `LWIP_STATS` in a shipped build.
- Exported symbols and `DUNEOS_ABI_VERSION`, unless Q2 forces it.
- Bspgen-generated files and `libdune/`.

## Risks
- **Deinit races.** RX callbacks from the blob after `esp_wifi_deinit`, a scan or connect blocked in another task, and a reap during a soft-AP start (`AP_BUSY`) can each cause a use-after-free. That is why AC1 (f) exists. Teardown runs on one path, under the existing state machine.
- **Repeated init/deinit leaks.** ESP-IDF's driver can keep a few hundred bytes per cycle. AC15's 3-cycle bound catches it, and any steady loss is a `permanent` row with its per-cycle figure, not a hidden loss.
- **Re-init under pressure.** After teardown, the next bring-up meets the 55 KiB / 16 KiB pre-flight again (`drv_wifi.c:93-94`), possibly with less contiguous RAM than at boot. The daemon must back off on `ENOMEM` as it does today.
- **Policy regressions.** Apps that call the WiFi API directly (`ap_smoke`, `test_idle`, `test_posix_sock`, `posix_suite` `psx_net.c`) become holders. When one exits beside a resident daemon, the radio must stay (AC1 b).
- **tmpfs with WiFi up.** `/tmp/state/lwipstats` must exist at full size before the first network step (ADR 034 addendum).
- **Kernel size on the CardPuter.** The new code sits next to a sysbin close to its block margin. `dbt ram-ledger static --check` and `system size` must stay green.
- **The measurement profile's flash fit on the M5** (sysbin partition). `system size` is the check, and `known_shortfalls` is the honest fallback.
- **Safety.** No test enables motors, plays sound, touches I2C or GPIO25 on the M5, reads or writes the saved-network file, or uses a password. AC12's audit enforces the words, and `bala` is absent from the measurement profile.
- **Process.** Board runs are the orchestrator's only. Scratch worktrees go only under `/home/naej/repos/DuneOS.harness-wt/_tmp/wt/`, never `/tmp`. `docs/` carries no ticket IDs.

## Open questions (defaults taken)
- Q1 — What makes a process a radio holder?
  Default: Scope 1 (the radio-needing calls plus an open `/dev/raw80211`). `duneos_wifi_sta_disconnect` does not release: a resident daemon keeps the driver loaded, as on Linux. Releasing while the daemon stays resident is the explicit down's job.
- Q2 — Explicit down: implement `SIOCSIFFLAGS` or add a new export?
  Default: `SIOCSIFFLAGS` (it already exists and returns `-EOPNOTSUPP`). `ENETDOWN` from `duneos_wifi_sta_connect` is a new errno on an existing call. No `DUNEOS_ABI_VERSION` change. If the Builder finds an export unavoidable, it bumps additively and says so in the PR.
- Q3 — Hosted radio (Guition): deinit or not?
  Default: `hal_wifi_hosted.c` returns `-EOPNOTSUPP`, the radio stays up, and the ledger records it. Hosted teardown is a follow-up row.
- Q4 — Which parts of the bring-up are kept for good?
  Default: lwIP's TCP/IP thread, NVS init and the default event loop are kept, since other users may need them. Only the WiFi driver is deinitialised. Each kept part is a measured `permanent` row.
- Q5 — M5 tolerance.
  Default: the same 1 KiB as the CardPuter.
- Q6 — Residue the daemon leaves in `/tmp` after a stop.
  Default: its published state files may stay (Linux `/run` semantics), but the script lists them by name and their footprint is recorded. Anything else above 1 KiB is a leak to fix in this spec.
- Q7 — M5 measurement profile contents.
  Default: AC11 (default minus `bala`, plus `ap_smoke` and `test_netmem`, same init). It is a separate profile, so the default stays lean.
- Q8 — `PROBE_MAX_SECONDS`.
  Default: raise it to 600, so a peer sink covers a whole script without a kill step.
- Q9 — How the lwIP counters are read.
  Default: a kernel-published `/tmp/state/lwipstats` read with `cat`, in the probe build only. No new export, and `free` unchanged.
- Q10 — A temporary join to a network the scan reports as secured.
  Default: refuse, with one log line. With no scan record, the open connect is attempted, and it fails on its own against a secured AP.
- Q11 — `tests/board/net-fix-01.yaml` is not on this branch or on `origin/main`.
  Default: if it exists when the Builder starts (NET-FIX-01 may have merged by then), it gets AC12's fixes. Otherwise nothing.
- Q12 — The TCP receive stall.
  Default: out of scope, with a ROADMAP investigation row (AC14).
- Q13 — Who may take `ap0` down?
  Default: any process holding the NET permission (the `CAP_NET_ADMIN` analogue). The owner's later `ap_stop` returns 0.
- Q14 — Grace delay before teardown.
  Default: none. Teardown is immediate on the last release, because the daemon is the long-lived holder and a timer costs RAM and a task.
