Status: APPROVED
Blocking questions: none
Priority: 2
Depends on: NET-RAM-04 (merged, PR #290) and its board-run record (PR #291, branch `chore/net-ram-04-board-runs`; this spec's figures come from it); BALA-02 (merged).
Files scope: specs/SPEC-bala-net-01-control-loop-beside-wifi.md, specs/SPEC-net-ram-04-m5-wifi-beside-bala.md, specs/SPEC-bala-02-web-remote.md, apps/user/bala/**, apps/user/tetris/**, apps/user/test_bala_remote/**, apps/system/shell_core/**, apps/system/wifi_daemon/**, kernel/duneos_kernel/src/**, kernel/duneos_kernel/include/duneos/**, kernel/duneos_kernel/Kconfig, kernel/duneos_kernel/CMakeLists.txt, kernel/duneos_kernel/sources.cmake, kernel/duneos_loader/sources.cmake, platform/esp_idf/**, libdune/src/**, sdk/display/**, sdk/game/**, sdk/log/**, arch/xtensa_esp32s3/hal/**, arch/xtensa_esp32/**, sdkconfig.net-ram-probe, boards/m5stack-core/ram_budget.yaml, boards/m5stack-cardputer/ram_budget.yaml, profiles/m5stack-core-default/**, profiles/m5stack-core-netram/**, tools/dbt/**, tools/netref/**, tests/host/**, tests/board/**, project/net-ram-ledger.md, project/roadmap/**, docs/dev/**, docs/user/**, docs/adr/059-shell-spawn-and-wait.md, docs/adr/060-stop-is-a-request.md, docs/adr/032-*.md, apps/system/bin/ps/**, docs/adr/008-memory-fragmentation.md, ROADMAP.md, CHANGELOG.md, CLAUDE.md, .github/workflows/ci.yml, .knowledge/**
Delivered when: the verifier approves AC1-AC12. Before merge, the orchestrator's headless board runs AC13-AC19 pass on the M5Stack Core (`/dev/ttyUSB0`), the CardPuter (USB 3-2) and the T-Embed (USB 3-4, open peer AP and remote client), plus LEG-37 (AC19) on every bench board whose kernel image changed. kincony-A16 stays a pending row. Motors are never enabled by any of these runs.
Scope limits: never hand-edit a bspgen-generated file; `dependencies.lock` is never staged; no edit under `third_party/**`, `apps/user/ap_smoke/**`, `apps/system/bala_safe/**`; bala's controller, estimator, gains, tricks, arbitration and remote protocol are unchanged; `DUNEOS_STOP_GRACE_MS` is not raised; any export added is an additive `DUNEOS_ABI_VERSION` bump (16 -> 17) stated in the PR and CHANGELOG.

# SPEC — BALA-NET-01: bala's control loop keeps its period beside WiFi, and the NET-RAM-04 board-run follow-ups

## Context

**Source.** The NET-RAM-04 board run of 2026-12-21 (main `6600abef`, recorded in `specs/SPEC-net-ram-04-m5-wifi-beside-bala.md` "Board run of 2026-12-21"). Plain-ESP32 M5Stack Core: no PSRAM, no SD card.

**Findings to address.**
1. **Control loop overruns (NET-RAM-04 AC18).** `bala --remote`, driven over station WiFi for 1800 s:
   - telemetry `mode=FAULT overruns=00115 dt_max_us=63143`;
   - client `ok=17996 err=5`, `p95` 72 ms.
   BALA-02 AC23 R5 requires `overruns 0`, `dt_max_us` ≤ 15000, `err=0`, `p95` ≤ 100 ms. 63143 µs exceeds `BALA_DT_MAX_PERIODS` (2.5) × the 10 ms period (`bala_ctrl.h:49`), so `bala_ctrl_step` latches `BALA_FAULT_DT` (`bala_ctrl.c:200-201`). That explains the FAULT.
2. **`run -b` drops a background app's stdout.** `run_background()` (`apps/system/shell_core/shell_cmds.c:568`) starts the app through `duneos_supervisor_launch`. No child record or relay is attached, so `child_stdout_route()` (`supervisor.c:2618`) finds no `ext` and drops the write. bala's URL (`bala_remote.c` `announce()` → stdout) is never seen, and AC18's 60 s samples could not run headless.
3. **Stop latency after `iw disconnect` (NET-RAM-04 AC20).**
   - Core, 15 stops 3 s after the disconnect: 9 forced at 1000 ms, 6 at a safe point after 1113-1305 ms.
   - Core, the 5 immediate stops: 727-824 ms.
   - CardPuter: 2 forced, 3 at 1159-1163 ms.
4. **tetris exits with code 11 beside the station on the M5.** It loads, then exits within 10 s. Code 11 is `tetris.c:189`: `gfx_canvas_new` of the well failed.
5. **CardPuter residue (NET-RAM-04 AC21).** Fresh 132768 B, after the stop and removals 121048 B. That is 1188 B above `network.permanent`, against a 1024 B bound. `open_remainder` in `boards/m5stack-cardputer/ram_budget.yaml` names no owner.
6. **No URL on the soft-AP (NET-RAM-04 AC22).** `bala --remote` printed no URL in 30 s.
7. **Tooling.**
   - (a) `dbt shell --port /dev/ttyUSB0` never pulses EN. `serial_ports.resolve_port` returns no `record` for an explicit `cli_port`, so `BR.needs_en_reset(None)` is false (`shell.py:193-195`).
   - (b) `--usb <path>` refuses the CP2104: `resolve_usb` keeps only `duneos-cdc`/`usb-serial-jtag`.
   - (c) `tools/netref/netref.py` on the CardPuter:
     - it opens the port after a fixed `time.sleep(2)` (`netref.py:177`) while the S3 is still re-enumerating;
     - it never takes a running DuneOS CDC to download mode (no `board_reset.ensure_flashable`).
   - (d) `dbt system flash` without `--port` resolves `.duneos_port`/auto-detect (`flashimg.py:834-837`) and can write to another board after ports renumber. Nothing compares the port's board with the profile's board.
8. **M5 itemisation.** Five `idle_itemized` rows of `boards/m5stack-core/ram_budget.yaml` are still `pending`: `tmp_files`, `task_stacks`, `iram_displaced_dram`, `heap_overhead`, `unattributed`.

**Code facts relevant to finding 1** (read from the tree, to be confirmed or ruled out by the builder):
- **H1 (priority and core).**
  - The control loop is one pthread (`bala_run.c:352-356`) created with only a stack size.
  - ESP-IDF takes its priority from `CONFIG_PTHREAD_TASK_PRIO_DEFAULT` 5, with no affinity (`CONFIG_PTHREAD_TASK_CORE_DEFAULT -1`). `pthread_create` uses `attr` only for the stack size and detach state.
  - The kernel wrapper (`duneos_supervisor_pthread_create`, `supervisor.c:2274`) passes `attr` through. BALA-01 recorded "no priority attribute is honoured".
  - Competing tasks: lwIP's TCP/IP task runs at 18 with no affinity, the WiFi task at 23 pinned to core 0, app main tasks at 2 pinned to core 0 (`supervisor.c:1832-1835`).
- **H2 (flash stalls).** With no SD card, `dlog` writes go to `/log` on the flash LittleFS (`sdk/log/dlog.c:36`). Examples: `wifi_daemon`'s `DLOGW` lines, including an SNTP failure at each 30 s housekeeping when the peer has no internet. A flash write or erase suspends the cache on both cores (BALA-01 Risks, "Flash stalls"), and the loop calls kernel code that lives in flash.
- **H3 (I2C bus).** The IMU and the base share I2C bus 0 with `battery_daemon` (IP5306, priority 2, core 0). Priority inheritance lifts a holder only to the waiter's priority.
- **H4 (bala's own mutex).** `r->mu` is taken by bala's main task (priority 2, core 0, which also services the HTTP server) and by the control thread every cycle.

**Code facts relevant to finding 3.** The comment at `drv_wifi.c:814-822` says the radio release (`hal_wifi_disconnect` + `hal_wifi_deinit` + detach, about 1 s, `TEARDOWN_RELEASE_MS` 1500) runs in the task whose call released the last holder, often `wifi_daemon`'s own. The supervisor's reap calls `duneos_wifi_ap_reap()` (`supervisor.c:1276`).

**RAM is the priority.** Each change states its static (`.data`+`.bss` from the map) and heap cost per board.

## Scope

1. Find and fix the cause of the control-loop overruns beside WiFi, on the plain ESP32 first.
2. Make a background app's stdout and stderr reachable, Linux-like (journal-style).
3. Find and fix what holds `wifi_daemon`'s stop past its safe point during the WiFi teardown.
4. Find and fix tetris's code 11 on the M5.
5. Name the owner of the CardPuter's 1188 B residue.
6. Find why bala prints no URL on the soft-AP, and fix it or the board script.
7. The four tooling defects of finding 7.
8. Produce the five M5 itemisation figures from a board transcript.
9. Re-run NET-RAM-04 AC18-AC22 under this spec, and update the docs.
10. Builder rules, carried from NET-RAM-04:
    - No test enables the motors: only `bala`, `bala probe`, `bala --remote [--port <n>]` and stop commands appear in a script (`test_bala_board_scripts.py`).
    - No sound (GPIO25, `/dev/dsp`).
    - Only the open test network, no saved-network or NVS access.
    - Never revert a file with git; never `--amend`.
    - Commit before tests that read the index.
    - Scratch worktrees only under `/home/naej/repos/DuneOS.harness-wt/_tmp/wt/`.
    - Board runs are the orchestrator's.

## Acceptance criteria

### Host and build gates

- [ ] AC1 — **Control-loop cause named, with evidence.**
  - bala records, per run, the worst case of each loop phase:
    - wake latency (actual wake minus the `clock_nanosleep` deadline);
    - wait on `r->mu`;
    - IMU read;
    - base read;
    - motor write.
  - It reports them in one klog line at stop, `bala: loop max wake=<us> mu=<us> imu=<us> base=<us> write=<us> overruns=<n>`. A host test in `tests/host` covers the formatter and the max bookkeeping.
  - The static cost is ≤ 32 B, stated in the PR.
  - The PR names which of H1-H4 (or another cause) produces the 63 ms cycle. The evidence comes from a headless M5 run with motors off, beside an associated station, under `test_bala_remote --pattern drive`.
- [ ] AC2 — **Fix for the loop period.** The fix removes the named cause. Each applies only if it is the cause.
  - **Priority or core placement (H1):**
    - the mechanism is kernel policy, host-tested on a pure function: the requested priority or core in, the effective one out;
    - an app can never be placed at or above the WiFi task's priority;
    - a single-core chip ignores the core request;
    - `ps` shows the thread's effective priority and core.
  - **Flash stalls (H2):** no flash write by a resident service while bala's control thread runs. A pytest or host test pins the rule chosen, for example dlog's flash fallback rate-limited or held in RAM.
  - **I2C or mutex wait (H3, H4):** the worst wait is bounded below one period, and a host test shows the bound.
  - Other rules:
    - Any new export bumps `DUNEOS_ABI_VERSION` additively, and an app built for ABI 16 still loads.
    - `apps/user/bala/duneos.yaml` keeps permissions 893 unless the fix needs a new bit (stated).
    - `dbt build` of bala for m5stack-core passes with no warning and no unresolved symbol.
- [ ] AC3 — **Background output is reachable.**
  - An app started with `run -b` (and every `duneos_supervisor_launch`ed app, Q2) has its stdout and stderr written to klog:
    - one record per line, tagged with the app name;
    - CR and LF stripped, and an empty line produces no record;
    - a line longer than 120 B is cut and marked.
  - Consecutive writes without a newline join into one record ("text" then "\r\n" gives one record).
  - The assembly buffer exists only while the app runs, ≤ 128 B per app. The heap cost per running background app is stated.
  - A host test drives the shipped line splitter with these cases: split writes, CRLF, empty line, overlong line, and an app exiting with a partial line (flushed as one record).
  - A foreground child and a `&` job keep their current routing: `tests/host` shell or child-route suites still pass.
- [ ] AC4 — **Stop after a disconnect reaches its safe point inside the grace.**
  - The PR names what runs between the stop request and the safe-point log, with its evidence (probe klog timestamps or a host trace). The hypothesis to check is the radio teardown in the stopping task or in the reap.
  - The fix keeps ADR 060:
    - the stop of `wifi_daemon` completes at a safe point within `DUNEOS_STOP_GRACE_MS`, whatever the radio teardown takes;
    - the radio is still released afterwards (`WiFi driver released` in klog);
    - a stop never leaves `s_tearing` set or a live handle to a freed object.
  - A host test models the sequence through the shipped unit, with a fake OSAL or HAL: a stop request while the last WiFi holder is released, with a 1 s teardown. It fails on the pre-fix code (shown in the PR from a scratch worktree) and passes after.
  - ADR 060 gets an addendum if a rule changes.
- [ ] AC5 — **tetris on the M5.**
  - The PR names why `gfx_canvas_new` fails on the M5 (320x240, `heap_size` 20480).
  - The fix gives a well that fits the pool. A host test of the well-sizing rule covers 320x240, 240x135 and 320x170 with each board's pool. The `heap_size`/`heap_size_psram` keys of `apps/user/tetris/duneos.yaml` change only if the rule cannot fit (the new figure and its per-board cost are stated).
  - `dbt build` of tetris passes for m5stack-core and m5stack-cardputer.
- [ ] AC6 — **Soft-AP URL.**
  - The PR names the cause. Hypothesis: ap_smoke's server holds port 80 (`ap_smoke.c:34`), so bala's listen gets `EADDRINUSE`, which BALA-02 AC8 shows only on screen as `remote: port 80 in use`, combined with the dropped stdout of AC3.
  - Every remote state change bala shows on screen (`remote: <errno name>`, `port <n> in use`, `no entropy`, the URL) also reaches stdout, hence klog under AC3. `test_bala_remote` (host) asserts the line for the `EADDRINUSE` case.
  - `tests/board/bala-remote-*.yaml`'s soft-AP variant uses `--port 8080` if the port is the cause.
- [ ] AC7 — **Tooling.** Each item has a pytest that enters through `dbt.cli.main` or the module functions (`PYTHONPATH=tools`, fake port records and a fake serial object, no subprocess, no gitignored read).
  - (a) An explicit `--port` that is listed gets its `PortRecord`, so a USB-UART bridge (`BRIDGE_VIDS`) gets the EN pulse before a `dbt shell run|script` session; `--no-reset` opts out.
  - (b) `--usb <path>` accepts one USB-UART bridge on that USB port for `dbt shell`. Two candidates on one path are refused, with both listed.
  - (c) `netref.py` takes a running DuneOS CDC to download mode through `board_reset.ensure_flashable` before writing. After the write it waits for the port to leave and come back on the same USB location or serial (bounded, ≥ 20 s), instead of a fixed 2 s sleep. Test: fake records where the tty is absent, then renamed.
  - (d) `dbt system flash` and `dbt flash kernel` with no `--port`/`--usb` refuse, naming both boards, when the resolved port's board differs from the profile's or `.duneos_board` board. The board is identified by Q6's method. When the board cannot be identified and more than one Espressif or bridge device is attached, the command refuses and names `--port`/`--usb`. An explicit `--port`/`--usb` still flashes after a chip check. Tests cover: match, mismatch, unknown with one device, unknown with two devices.
- [ ] AC8 — **Itemisation tooling.**
  - A `dbt ram-ledger` subcommand (name free) reads a board transcript (the `free`, `ps`, probe region dump and `/tmp` listing outputs of `tests/board/net_ram_idle.yaml`) and a build's `sdkconfig.h`. It prints the five rows as `measured|computed|map` values:
    - `tmp_files`: chunks × chunk size from the `/tmp` listing and `tmpfs_store.h`;
    - `task_stacks`: kernel and ESP-IDF tasks from their Kconfig stack sizes plus TCBs, and app slots from `ps`;
    - `iram_displaced_dram`: the D/IRAM boundary against stock netref's map;
    - `heap_overhead`: region sizes − free − listed allocations;
    - `unattributed`.
  - A pytest builds a transcript and an `sdkconfig.h` in `tmp_path`, checks every row, and checks that `unattributed` = `stock_boot_free − duneos_idle_free − consumers` to the byte.
  - `test_net_ram_ledger.py` keeps enforcing `unattributed` ≤ 4096 B once `status: measured`.
- [ ] AC9 — **Residue owner tooling (CardPuter).**
  - The probe build only (`DUNEOS_NET_RAM_PROBE=1`) can list the live heap blocks with their size and allocating caller, and diff two snapshots by caller, through klog.
  - The default build has none of it. `ram-ledger static --check` or a pytest proves it, and the probe's extra RAM is stated.
  - `tests/board/net_ram_residue.yaml` takes a snapshot at a fresh boot and after the full stop.
- [ ] AC10 — **RAM statement.**
  - The PR states, for each board whose kernel image changed, the `.dram0.data`+`.dram0.bss`+`.noinit` delta from the map. No ESP32-S3 or ESP32-P4 board loses static DRAM without the reason stated.
  - It states the heap cost of each change while it is active: AC2, AC3 per background app, and AC5's pool if changed.
  - `python3 tools/dbt.py ram-ledger static --board <b> --check` passes for m5stack-core and m5stack-cardputer.
  - `python3 tools/dbt.py system size` passes for `m5stack-core-default` and `m5stack-core-netram`.
- [ ] AC11 — **Docs.**
  - `docs/user/running-apps.md`: where a background app's output goes and how to read it (`klog`).
  - `docs/user/bala.md`: the soft-AP port note, and that the remote URL is in `klog` when bala runs in the background.
  - `docs/dev/` pages for the AC2 mechanism (thread priority or placement, or the flash-write rule), the AC3 routing and the AC7 port rules (`docs/dev/dbt/`).
  - ADR 059 addendum (background stdout), ADR 060 addendum if AC4 changes a rule, ADR 008 addendum if AC2 changes a memory rule.
  - `CLAUDE.md`: correct every claim AC2-AC4 makes false (grep the tree, fix every hit).
  - `CHANGELOG.md` `[Unreleased]`, including the ABI bump if any.
  - Rows for AC13-AC19 in `project/roadmap/board-runs-pending.md`, and the `ROADMAP.md` Now line.
  - `test_wiki_is_product_docs.py` passes: no ticket ids in `docs/`.
- [ ] AC12 — **Gates, after committing.**
  - `python3 tools/dbt.py test` passes.
  - `make -C tests/host test` builds every new suite with `-Werror`, each listed in `TESTS` before `all:`.
  - The CI pytest `FLOOR` is raised by the new count, with a comment.
  - `python3 tools/dbt.py flash kernel --build-only` passes with no new warning for m5stack-core, m5stack-cardputer, lilygo-t-embed-cc1101, guition-jc4880p443c and kincony-A16.
  - `python3 tools/dbt.py buildall` passes.

### Board runs (orchestrator, headless, checked-in `tests/board/*.yaml`, motors never enabled)

Common setup:
- Peer: the T-Embed (USB 3-4) runs `run -b ap_smoke --open` on `net-ram-peer`.
- M5 station: `iw join --temp net-ram-peer`.
- Every M5 session starts with the AC7(a) EN pulse via `dbt shell --port /dev/ttyUSB0`.

- [ ] AC13 — **Loop beside the station, 30 min** (NET-RAM-04 AC18 re-run, `m5stack-core-default`).
  - Setup: `run -b wifi_daemon`, `iw join --temp`, `stop launcher`, `run -b bala --remote`. The URL and token are read from `klog` (AC3).
  - The T-Embed runs `test_bala_remote --pattern drive --seconds 1800`.
  - Pass conditions:
    - client `err=0`, `p95` ≤ 100 ms;
    - `/tmp/bala.txt` shows `remote drive`, `motors off`, `overruns 0`, `dt_max_us` ≤ 15000, `i2c_err 0`, a mode other than FAULT;
    - the AC1 klog line at stop shows every phase max < 10000 µs;
    - every 60 s sample: INTERNAL free ≥ 32768 B, largest ≥ 16384 B, low-water ≥ 16384 B;
    - `iw status` connected at every check;
    - klog has no `ENOMEM`, `alloc failed`, canary, watchpoint or watchdog line;
    - after `stop bala`, free is within 1024 B of the pre-bala figure and sockets are equal.
  - The bala pool high-water is read for NET-RAM-04 Q5. The run closes NET-RAM-04 AC18 and BALA-02 AC23 R2-R11.
- [ ] AC14 — **Stop after disconnect** (NET-RAM-04 AC20 re-run).
  - Core: 20 cycles of `run -b wifi_daemon`, `iw join --temp`, `iw disconnect`, `stop wifi_daemon`. 5 stop immediately, 15 stop 3 s after the disconnect.
  - CardPuter: 5 cycles, 3 s after the disconnect.
  - Every stop logs `stopped at a safe point after <n> ms` with n ≤ 1000; there is no `forced` line.
  - `WiFi driver released` follows each stop.
  - No kernel exception, and no `previous reset:` at the next boot.
- [ ] AC15 — **Games beside the station** (`m5stack-core-default`). With the station associated, `run -b snake` and then `run -b tetris` each load.
  - Each is alive in `ps` 10 s later and is then stopped.
  - klog has no `exited with code 11` and no `alloc failed`.
  - The same pass runs on an idle M5 (no WiFi).
- [ ] AC16 — **CardPuter residue owner** (NET-RAM-04 AC21 re-run, `cardputer-full`, probe build for the snapshot, default build for the figure).
  - The AC9 diff names the caller or component of every block behind the excess. Each becomes a `measured` row in `network.permanent` or `residue`, or is fixed.
  - Afterwards free is within 1024 B of fresh-boot free minus `network.permanent`.
  - Over 3 more cycles each post-stop free stays within `per_cycle` × cycles.
- [ ] AC17 — **Soft-AP beside bala, reported** (NET-RAM-04 AC22 re-run, `m5stack-core-netram`).
  - Setup: `run -b ap_smoke --open`, then `run -b bala --remote` (with `--port 8080` if AC6 found the port collision).
  - The URL appears in klog within 30 s.
  - A CardPuter station runs `test_bala_remote --pattern status --seconds 120`: `err=0`.
  - Free, largest and the client line go into `reclaim.remote_network_mode`.
- [ ] AC18 — **Itemisation filled.**
  - Runs: 3 cold boots of `m5stack-core-default` and the probe build through `tests/board/net_ram_idle.yaml`; stock retaken with `netref` the same day.
  - The AC8 command fills the five rows. `idle_itemized.status` reads `measured` and `test_net_ram_ledger.py` passes on the committed file.
- [ ] AC19 — **Tooling and LEG-37.**
  - `dbt shell script` on the Core with `--port /dev/ttyUSB0` and with `--usb <its path>` resets it and reaches the prompt with no manual reset.
  - `netref.py --board m5stack-cardputer` flashes from running DuneOS and reads its figures with no scratch reader. The board is reflashed with DuneOS and reaches the shell.
  - With the Core and the CardPuter attached and `.duneos_port` pointing at the wrong one, `dbt system flash --profile cardputer-full` refuses.
  - LEG-37: 3 cold boots on every bench board whose kernel image changed, each reaching the shell or launcher with `free`, `ps`, `ifconfig`, `iw scan` and a clean klog, and the boot-stack peak recorded. kincony-A16 is recorded as pending.

## Out of scope
- Changes to bala's controller, estimator, gains, tricks, command arbitration or remote protocol. Any remote motor enable or disable.
- Raising `DUNEOS_STOP_GRACE_MS`, or relaxing `BALA_DT_MAX_PERIODS` to hide overruns.
- Patching the WiFi blob, lwIP or anything under `third_party/`. Bspgen-generated files. `ap_smoke` and `bala_safe`.
- Applying NET-RAM-04 Q9's M5 largest-block threshold (10752 B) and Q5's bala `heap_size`. Those are NET-RAM-04 follow-up commits; AC13 only supplies the Q5 figure.
- A launcher headless entry (NET-RAM-04 AC19 first point stays with BALA-02 AC24's owner session).
- ESP32-S3/P4 exec placement, and PSRAM defaults.

## Risks
- **Priority changes can starve.** A control thread placed above lwIP or on one core can starve IDLE on that core and trip the task watchdog (TWDT-01, BRICK-01). AC2's bound stays below the WiFi task, and AC13 runs 30 min with the watchdog armed.
- **Pinning on a single-core chip.** A core request must be ignored there, not refused (AC2 host test).
- **klog flooding.** The ring is small (7680 B on the S3). A chatty background app can push kernel lines out. Lines are cut at 120 B, and Q2 bounds which apps are routed. `klog_capture_rom_output` and panic visibility must survive.
- **Flash-write rules.** Holding dlog lines in RAM costs heap on a board with about 37 KB free while bala drives. The cost is stated (AC10) and AC13's low-water bound catches an overrun.
- **Stop semantics.** Moving the radio release out of the stopping task must not let a new WiFi start race a teardown in progress. AC4's host test and AC14's 20 cycles cover it.
- **LEG-37.** Kernel changes alter what the plain-ESP32 boards link. The watchpoint and canary stay on, and AC19 runs on every changed board.
- **Wrong-board refusal.** Too strict a check can block a legitimate single-board flash. An explicit `--port`/`--usb` stays the override, after a chip check.
- **RAM-02.** No new IRAM ISR may call the heap (`test_ram02_static_ram.py`).
- **Process.**
  - Tests construct what they assert against, never read gitignored files, and read tracked content from the index.
  - No CLI subprocess in tests.
  - Commit before measuring.

## Open questions (defaults taken)
- Q1 — Mechanism for H1 if it is the cause: (a) the kernel honours `pthread_attr_setschedparam` within a policy band, plus a non-portable core hint; (b) a manifest key (`thread_priority`, `thread_core`) applied to the app's pthreads; (c) bala only (no kernel change), for example a shorter critical section.
  Default: (a). It is POSIX-like and reusable. The band ceiling sits below the WiFi task. The core hint maps to the core WiFi is not pinned to where the chip has two, and is ignored on single-core chips. It is an additive ABI bump only if a new symbol is needed.
- Q2 — Which launched apps have stdout routed to klog: (a) every `duneos_supervisor_launch`ed app (init services and `run -b`); (b) only `run -b`; (c) a per-app file under `/tmp/log/<name>.out`.
  Default: (a), journal-like and 0 B of tmpfs. A file costs a 2048 B tmpfs chunk per app on the M5, which is RAM it lacks.
- Q3 — Redirection for a background app (`run -b app > file`).
  Default: not in this spec. klog covers the need, and a file costs tmpfs RAM.
- Q4 — Target p95. The brief says BALA-02 AC23 R5's target is lower than the 72 ms measured; R5 reads `p95` ≤ 100 ms.
  Default: keep R5's ≤ 100 ms and record the measured figure. Tightening needs an owner figure.
- Q5 — If AC1 finds flash stalls (H2): (a) dlog's flash fallback is rate-limited and coalesced; (b) a resident service's dlog stays in RAM while any app's real-time thread runs; (c) the SNTP retry is silenced when no route to the server exists.
  Default: (a) plus (c). Both are bounded, and both cost no resident RAM.
- Q6 — How dbt identifies the board on a port: (a) a running DuneOS board's `/board.info` `board:` line read over the shell before any reset; (b) esptool's chip type against `idf_target.txt`; (c) a recorded USB location → board binding.
  Default: (a) when the shell answers, else (b). (b) alone cannot tell the CardPuter from the T-Embed, so an unidentified same-chip port with several devices attached is refused.
- Q7 — Whether AC5's fix changes tetris's `heap_size`.
  Default: no. Fix the sizing rule first (the well shrinks until it fits, on every board), and keep 20480 B so the CardPuter's handoff fit is untouched.
- Q8 — CardPuter residue, if AC16 shows the owner inside ESP-IDF and one-time.
  Default: record it as a `measured` row in `network.permanent` naming the component, which closes the 1024 B bound. Not patched (third-party).

## Owner bench finding (2026-12-21)

- **bala gives up at start with no useful message.** Launched from the launcher, bala exits with code 5 a few seconds after start: the gyro calibration (`CALIB_MAX_P2P` 0.03 rad/s, 5 tries) failed because the robot moved, and the log and screen read only `control thread stopped`. The fix:
  - from launch until calibration ends, the screen says the robot must be held still (for example `calibrating: keep still`);
  - a failed calibration leaves a message on screen and in klog that names the cause, for example `bala: gyro not still (p2p <n> mrad/s), set it down and retry`;
  - bala then stays on the screen and lets the owner retry with one key, instead of exiting to the launcher.
  A host test covers the message and the retry state. The thresholds are unchanged.
- Scratch worktrees under `DuneOS.harness-wt/_tmp/wt/` are left in place for the orchestrator; agents never remove them.
