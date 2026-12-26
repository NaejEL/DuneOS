Status: APPROVED (orchestrator, owner autonomy mandate; owner priority RAM and the bala remote)
Blocking questions: none
Priority: 2
Depends on: NET-RAM-03 (merged) and its board-run record (PR #286, merged); BALA-02 (merged, PR #285: its board runs AC23 and AC25 run inside this spec's board runs).
Delivered when: the verifier approves AC1-AC14. Before merge, the orchestrator's headless board runs AC15-AC24 pass on the M5Stack Core (`/dev/ttyUSB0`, profile `m5stack-core-default` and the probe build), the CardPuter (USB 3-2) and the T-Embed (USB 3-4, open peer AP and remote client), plus LEG-37 on every bench board whose kernel image changed (the Guition 3-1 included if its image changed). kincony-A16 (plain ESP32, not on the bench) gets a row in `project/roadmap/board-runs-pending.md` and is the one named exception. The orchestrator sets the M5 largest-block threshold from the AC16 run in a follow-up commit on the branch (Q9). The BALA-02 AC24 owner session (motors on, phone, owner at the bench) may still be pending at merge.
Files scope: specs/SPEC-net-ram-04-m5-wifi-beside-bala.md, specs/SPEC-net-ram-03-m5-ram-and-teardown-gaps.md, specs/SPEC-bala-02-web-remote.md, kernel/duneos_loader/src/**, kernel/duneos_loader/include/duneos/**, kernel/duneos_loader/Kconfig, kernel/duneos_loader/CMakeLists.txt, kernel/duneos_kernel/src/**, kernel/duneos_kernel/include/duneos/**, kernel/duneos_kernel/Kconfig, kernel/duneos_kernel/CMakeLists.txt, kernel/duneos_kernel/sources.cmake, arch/xtensa_esp32s3/hal/**, arch/xtensa_esp32/**, sdkconfig.defaults, kconfig/sdkconfig.net-ram-probe, boards/m5stack-core/board.yaml, boards/m5stack-core/ram_budget.yaml, boards/m5stack-cardputer/ram_budget.yaml, boards/kincony-A16/ram_budget.yaml, tools/duneos-bspgen.py, tools/dbt/**, tools/netref/**, apps/system/wifi_daemon/**, apps/system/uart_shell/duneos.yaml, apps/system/bin/free/**, apps/user/bala/duneos.yaml, apps/user/test_netmem/**, apps/user/test_bala_remote/**, profiles/m5stack-core-default/**, profiles/m5stack-core-netram/**, tests/host/**, tests/board/net_ram_*.yaml, tests/board/net_tune/**, tests/board/bala-remote*.yaml, project/net-ram-ledger.md, project/roadmap/**, project/port-inventory.md, project/legacy-audit.md, docs/dev/**, docs/user/**, docs/adr/008-memory-fragmentation.md, docs/adr/060-stop-is-a-request.md, docs/adr/079-network-interfaces-netdev-layer.md, mkdocs.yml, docs/qemu-test-bench.md, ROADMAP.md, CHANGELOG.md, CLAUDE.md, .github/workflows/ci.yml, .knowledge/**
Verified: factory-run-20261221-075644
Scope limits: never hand-edit a bspgen-generated file (`sdkconfig.board`, `board_config.h`, `partitions.csv`, `idf_target.txt`); `dependencies.lock` is never staged (leave it unstaged if a build rewrites it); no edit under `third_party/**`, `libdune/**`, `sdk/**`, `apps/user/ap_smoke/**`, `apps/system/bala_safe/**`, or bala's sources (only its `duneos.yaml`, AC5); no profile other than the two M5 Core ones; the ESP32-S3 and ESP32-P4 exec paths of the loader keep their behaviour; `kernel/duneos_kernel/include/duneos/abi.h` only if an export is unavoidable (an additive bump, stated in the PR).

# SPEC — NET-RAM-04: bala and its web remote beside WiFi on the M5Stack Core

## Context

**Goal.** On the M5Stack Core (plain ESP32, no PSRAM, no SD card, `boards/m5stack-core`), `bala` with its BALA-02 web remote runs beside a WiFi station, and a phone drives it. This spec also fixes the M5 network defects the NET-RAM-03 board runs of 2026-12-21 found (main 6d6dd330, logs `_tmp/m5run/nr03-*` on the bench machine).

**Measured, `m5stack-core-default`, 2026-12-21.**
- Idle (boot set + launcher):
  - 8-bit internal: 78968 B free, 47104 B largest. Stock ESP-IDF (`tools/netref`) reads 279136 B with the same caps: `MALLOC_CAP_INTERNAL|MALLOC_CAP_8BIT`, `netref.c:27`.
  - Exec pool: 42120 / 65536 B used. Arena: 2888 B free of 65536.
- Station associated, `wifi_daemon` resident, launcher resident:
  - 21424 B free, 16384 B largest.
  - Exec pool: 48068 B used. Arena: 1732 B free.
  - Bring-up rows: driver init 30268 B, lwIP 4036 B, attach 544 B, associated 2284 B.
  - The link holds 10 min.
- Beside the station:
  - `run -b snake` loads, and the next command fails `alloc failed: manifest JSON tree (... heap: largest 248 B, free 360 B)`.
  - tetris fails `alloc failed: strtab 1023 B`.
  - Every later shell command fails `cannot pass arguments (/tmp full, 8812 B free)` (`nr03-m5-games.log`).
- Soft-AP:
  - Beside `wifi_daemon`: 5436 B free, 3712 B largest.
  - `ap_smoke` alone: 26272 B free, 21504 B largest. It serves `GET /`.
- Tuning: `static_rx_2` gives +3372 B associated and is the only variant whose 30 s TCP send completes (44 kBps). `dyn_rx_4` changes nothing.
- Itemisation still pending in `boards/m5stack-core/ram_budget.yaml` `idle_itemized`: `tmp_files`, `task_stacks`, `freertos_idf_statics`, `iram_displaced_dram`, `heap_overhead`, `unattributed`.
- Levers still `pending_board_run` in `reclaim`: `app_arena`, `exec_pool`, `task_stacks`, `kconfig_choices`.

**Unused memory, measured.** The probe build's heap region dump (`nr03-idle-probe-1.log`, three boots identical) lists region 2 at `0x4008f11c`, size 69348 B, **68444 B free, caps 0x803**. Those caps are EXEC|32BIT|INTERNAL, with no 8BIT, so this is IRAM-only memory. It is equally free at kernel-ready and at boot-set.

With the station associated, `free` reads EXEC 89868 B = 21424 B (8-bit free) + 68444 B. EXEC covers regions 1-3, so region 2 is still untouched with WiFi up.

The exec pool is not there. `duneos_loader_init()` (`kernel/duneos_loader/src/loader.c:1310-1340`) takes it with `OSAL_MEM_EXEC` from the D/IRAM region 3 (log `exec pool IRAM=0x400ab930`), and it accepts only addresses inside `SOC_DIRAM_IRAM_LOW..HIGH`. So 65536 B of 8-bit DRAM hold app code, while 68 KB of IRAM that can hold nothing but code sit idle.

**The load path cannot load bala beside WiFi at all.** On the plain ESP32 the loader stages the whole relocated code image in one contiguous DRAM buffer of the code's size (`loader.c:620-631`, `osal_mem_alloc(exec_total, OSAL_MEM_INTERNAL)`). It then copies the image word by word through the inverted alias (`build_install_exec`). For bala that buffer is about 47 KiB; beside the station the largest block is 16384 B.

**bala's need.** Derived from the BALA-02 build (`size -A` of `apps/user/bala/build/app.elf` in the `bala-02` worktree, board record m5stack-core; `dbt info` re-measures it in AC5):
- `.text` 47209 B, so exec ≈ 47212 B. The pre-BALA-02 build matched: exec 39764 B logged for `.text` 39763 B.
- `.rodata` 6280 + `.data` 4 + `.bss` 1764 = data 8048 B. Same rule as before: the logged 12792 B equalled 4768 + 4 + 8020.
- Resident: 55260 B. With `heap_size: 32768` and the main stack (7296 B logged on the last measured build), the total is ≈ 95 KB.

**Today, station associated and launcher handed off (ADR 031):**
- Exec pool: 65536 − (48068 − 968 `free` − 19972 launcher) = 38408 B free against 47212 B, **8804 B short**.
- 8-bit heap: 21424 + 5552 (launcher stack) = 26976 B against 32768 + 7296 = 40064 B resident, **13088 B short**. The 47 KiB staging block cannot exist on top of that.

**Derived after this spec (to be measured, AC15/AC18):**
- Exec pool moved to IRAM-only memory: +65536 B of 8-bit heap. Idle ≈ 144504 B, associated ≈ 86960 B.
- Exec need with bala:
  - Uart_shell 19496 + btn_gpio 432 + battery_daemon 1252 + wifi_daemon 5948 + bala 47212 = 74340 B.
  - `wifi_daemon` 5948 B = associated used 48068 − `free` 968 − idle resident 41152.
  - Add the running command, up to `iw` 3620 B. That is about 6-10 KiB more than region 2 holds, so an overflow extent of at most 12288 B comes from the 8-bit heap while bala runs (Q2).
- With bala driving:
  - 86960 + 5552 − 12288 − 40064 − ~1000 (slot, mailbox) ≈ 39 KB.
  - Minus the remote's listener and two connections: 512 + 2 × 720 (measured idle connection).
  - Result: **≈ 37 KB free**, before the optional levers of AC5.

**Network mode for the remote: station (argued, Q1).**
- The station costs 57544 B (78968 → 21424): kernel bring-up 37132 B, `wifi_daemon` 12612 B resident, its `/tmp` files 8208 B.
- The soft-AP costs 52704 B (78976 → 26272) with `ap_smoke` alone, its own HTTP server included.
- The gap is at most 4840 B in the AP's favour. That is 7 % of the 65536 B the exec-pool move returns, and with the move both modes fit.
- An AP-only remote also needs an AP owner that does not exist as a product:
  - `ap_smoke` is interim and gets no more investment (BALA-02 context).
  - `ap_daemon` is NET-SVC-01 (PROPOSED).
  - BALA-02 forbids bala any `duneos_wifi_*` call.
  - The phone would also lose its usual network and internet while it drives.
- The station is therefore the gated mode. The soft-AP stays supported (bala is link-agnostic) and is measured beside bala as a reported figure.

**Defects found by the NET-RAM-03 board runs.**
1. **`stop wifi_daemon` crashes the M5 kernel** (`nr03-m5-ac16.log`, `nr03-m5-ac16-klog-after.log`).
   - Sequence: `iw disconnect`, `WiFi driver released`, then `'wifi_daemon' stopped — forced after 1000 ms, no safe point` (`supervisor.c:1286`).
   - Then `kernel exception cause=28 pc=0x40193424 vaddr=0x00000042`. The PC resolves to `xQueueGenericSend`, queue.c:937 (the `pxQueue->uxItemSize` assert). This was resolved against the `nr03-runs` worktree's ELF, built after the crash run.
   - Then a nested exception in `panic_abort` and an interrupt-watchdog reset.
   - `uxItemSize` sits at offset 0x40 of `Queue_t` in this configuration, so the fault is consistent with a queue handle of value 0x2: a stale or freed handle.
   - In `nr03-m5-transfer.log` the same stop reached a safe point at 1058 ms, just past the 1000 ms grace. So after a driver release the daemon spends about 1 s in a call that is not a safe point (ADR 060).
2. **WiFi cannot restart after a soft-AP stop.** The largest block is 14336 B, under the 16 KiB pre-flight (`WIFI_INIT_MIN_LARGEST_BLOCK`, `drv_wifi.c`). Three repeat cycles refused at 8192-14336 B largest. No run has measured the largest single bring-up allocation, so the 16 KiB figure was never re-derived (`reclaim.wifi_preflight_watermark.largest_block_basis`).
3. **TCP send stalls on the default buffers.** `test_netmem` connects at 11740 B free and prints no `source` line in 90 s. Then `'test_netmem' leaked 1 fd(s) — reclaimed` (`nr03-m5-transfer.log`). While a transfer runs, `cat /tmp/state/lwipstats` cannot start (980 B free).
4. **CardPuter teardown residue.** A full stop leaves 12628 B below a fresh boot (132216 → 119588). Of that, 10532 B are attributed and 2096 B are open, against the 1024 B bound of NET-RAM-02 AC15. Three more cycles lose 128, 92 and 76 B, against 3 × 108 B for `wpa_cb` (`nr03-cp-baseline.log`, ledger).
5. **Tooling.**
   - `tests/board/net_ram_m5.yaml` uses `start snake` / `start tetris`, which only restart a stopped service (`start: 'snake' not found or not stopped`).
   - `tools/netref/netref.py` finds no esptool under the system Python.
   - A relative `--build-root` resolves under `tools/`.
   - After a flash it reopens the old tty name while the S3 re-enumerates.
   - Opening `/dev/ttyUSB0` does not reliably reset the M5. An RTS pulse with DTR low works (`_tmp/nr03_m5reset.py`).

## Scope

1. **Exec placement on the plain ESP32.**
   - The exec pool takes the IRAM-only heap region first and holds no 8-bit DRAM at idle.
   - A bounded overflow extent from the 8-bit heap exists only while a load needs it (Q2).
   - Apps are written into IRAM with aligned 32-bit accesses, in place or in bounded chunks. No DRAM buffer scales with the app's code.
   - The ESP32-S3/P4 paths keep their behaviour.
2. **Re-itemise and decide** the M5's internal RAM with the new layout: the six pending AC1 rows of NET-RAM-03, the pending levers, and bala's `heap_size`.
3. **bala beside the station:** the gated `dbt system size` scenario and the long board run. The soft-AP beside bala is measured and reported.
4. **Defects 1-5** of the Context.
5. **Docs** for the new layout and decisions.
6. **Builder rules.**
   - A cycle never reverts a file: no `git checkout <rev> -- <path>`, `git restore`, `git revert`, or any other command that brings back an older version of a file. Fix forward. If a build rewrites `dependencies.lock`, leave it unstaged.
   - Never `git commit --amend`. Commit (or `git add`) before any test that reads the index.
   - Scratch worktrees and build copies only under `/home/naej/repos/DuneOS.harness-wt/_tmp/wt/`, never `/tmp`. Leave them in place and name them in the hand-back.
   - Board runs are the orchestrator's.
   - No test drives the motors: `bala` runs headless with the motors disabled, and only `bala --remote [--port <n>]` or `bala probe` appear in a script (`test_bala_board_scripts.py`).
   - No sound: nothing touches GPIO25 or opens `/dev/dsp` on the M5.
   - No SSID other than the open test network, no passphrase, and no read or write of a saved-network file or the NVS.
   - Never `pkill -f` a pattern matching your own shell.

## Acceptance criteria

### Host and build gates

- [ ] AC1 — **Exec pool in IRAM-only memory (plain ESP32).**
  - The pool comes from a caps class that excludes 8BIT. This is an OSAL memory class or a HAL heap call; the kernel uses no `heap_caps_*` outside the HAL (OSAL-02).
  - It is sized at init from the IRAM-only range the HAL reserves from the heap (the range's size from the kernel's code to the D/IRAM alias), minus a stated guard, and capped by `CONFIG_DUNEOS_EXEC_POOL_KB` if that is lower.
  - The boot log names both parts, for example `exec pool: iram-only <n> B, dram 0 B`.
  - The `pool outside DIRAM IRAM range` refusal accepts that region.
  - `tests/host/test_exec_pool.c` gains named cases for a pool made of two disjoint ranges:
    - Allocation prefers the first range.
    - It falls back to the second only when no extent of the first fits.
    - Frees coalesce within a range only.
    - A block never straddles the two.
  - `python3 tools/dbt.py flash kernel --build-only` passes with no new warning for m5stack-core and kincony-A16.
- [ ] AC2 — **No code-sized DRAM staging.** On the plain ESP32 the loader allocates no DRAM buffer whose size depends on the app's exec size.
  - Every write into the exec block is an aligned 32-bit store, directly to the IRAM address or through the per-word alias.
  - Relocations that patch bytes are applied as aligned 32-bit read-modify-writes covering every word they touch: `R_XTENSA_SLOT0_OP` across a word boundary, `R_XTENSA_32` and `R_XTENSA_DIFF32`.
  - A host test runs the shipped write and patch helpers against a fake memory that aborts on any non-word or unaligned access. It covers each patch offset 0-3 and a 3-byte instruction straddling two words, and its patched image equals a byte-wise reference.
  - A pytest on the git index fails if `loader.c` contains an allocation sized by `exec_total` in the `CONFIG_IDF_TARGET_ESP32` branch.
  - The `launch mem:` line's `load transient` keeps its meaning and now excludes any staging copy.
- [ ] AC3 — **Exec overflow bounded and visible.**
  - While no app needs it, the overflow extent holds 0 B.
  - When a load uses it, one `klog_w` names the app and the bytes.
  - It is returned to the heap when its last block is freed.
  - At most 12288 B of the 8-bit heap is ever held for exec (Q2), refused beyond with `-ENOMEM` and the MEM-01 `alloc failed` line.
  - `free` prints the IRAM-only and DRAM parts of the pool separately.
  - Host tests cover the bound and the release.
- [ ] AC4 — **Itemisation complete.** In `boards/m5stack-core/ram_budget.yaml` `idle_itemized`, every NET-RAM-03 AC1 row is a `map|measured|computed` row with the new layout, and `status` reads `measured`:
  - `tmp_files`, `task_stacks` (kernel tasks included, from the probe dump or a kernel stack report, not only `ps`), `freertos_idf_statics`, `iram_displaced_dram` (now including the IRAM-only region's use), `heap_overhead`, `unattributed`.
  - `exec_pool` shows its IRAM-only and DRAM parts.
  - `tools/dbt/tests/test_net_ram_ledger.py` (index) enforces:
    - consumers + `unattributed` = `stock_boot_free − duneos_idle_free` to the byte;
    - `unattributed` ≤ 4096 B;
    - both figures read with the same heap caps, named in the file.
  - Rows that only AC15 can measure carry `pending_board_run` until the orchestrator fills them. The test enforces the arithmetic once `status: measured`.
- [ ] AC5 — **Lever decisions.** `reclaim:` gains or updates these keys. Each has `bytes` (map, measured or computed, never estimated), `cost`, `decision` (`adopted|rejected`) and `reason`, rendered by `dbt ram-ledger table` into `project/net-ram-ledger.md` (byte-identity check).
  - `exec_pool_iram_only`: adopted, AC1.
  - `exec_staging`: adopted, AC2.
  - `exec_pool` and `app_arena`: Q7.
  - `task_stacks`: `uart_shell` 20480, peak 5232; `wifi_daemon` 10064, peak 6864. NET-RAM-03 AC4 rule, Q6.
  - `bala_heap_size`: Q5, from the pool high-water probe line of BALA-02 Amendment C.
  - `kconfig_choices`: M5 static RX buffers, Q4.
  - `remote_network_mode`: station, with the Context's figures.
  - `wifi_preflight_watermark`: largest-block derivation, AC7.
  - A pytest checks presence and form.
  - Any adopted stack or heap change lands in the manifest or `board.yaml` it names. `apps/user/bala/duneos.yaml` `heap_size` changes only by Q5. `dbt build` of bala for m5stack-core passes with no warning and no unresolved symbol.
- [ ] AC6 — **The gate passes without acknowledgements.**
  - `python3 tools/dbt.py system size --profile m5stack-core-default` passes. That includes the BALA-02 `NET bala remote (sta)` scenario, whose exec need is checked against the pool's two parts.
  - `--profile m5stack-core-netram` passes too.
  - Every M5 `known_shortfalls` entry tracked by NET-RAM-03 (idle target, station target, network floor) is removed. `idle_free_min` 98304, `sta_free_min` 33792 and `sta_largest_min` 16384 stay as they are, or rise.
  - `boards/m5stack-core/ram_budget.yaml` gains `network.floor.bala_remote_free_min` (32768) and `bala_remote_largest_min` (16384), Q8.
  - A pytest builds a capacity file in `tmp_path` with a two-part exec pool. It checks:
    - an exec need above the IRAM-only part is charged to DRAM up to the AC3 bound;
    - above that bound the scenario fails;
    - the scenario passes otherwise.
- [ ] AC7 — **WiFi start after a soft-AP stop.**
  - The probe build (`DUNEOS_NET_RAM_PROBE=1` only) records, for each bring-up step (driver init, lwIP start, AP start, station attach), the largest single allocation and the largest free block before and after. The record goes to the netmem file or klog. The default build has none of it (pytest or `ram-ledger static --check`).
  - The PR names which allocation leaves the 14336 B largest block after a soft-AP stop: which block stays live between the freed ones, and who owns it.
  - The fix either frees, moves or pre-places it so that a station start succeeds after an AP stop, or the board-run figure of AC16 shows the restart succeeding with the AC1 layout.
  - `WIFI_INIT_MIN_LARGEST_BLOCK` becomes per board, through a `board.yaml` key bspgen translates (as `wifi_min_free_internal` already is).
  - The M5 value is the measured largest single bring-up allocation + 4096 B, set by the orchestrator from AC16 (Q9). Until then the kernel default stays 16384 B.
  - The pre-flight still refuses with `-1`/`ENOMEM` and one `klog_w`, never an ESP-IDF abort. A host test covers both sides of each threshold.
- [ ] AC8 — **The stop crash.**
  - The PR names the cause with its evidence: the stale handle's owner, the code path that sends to it after the forced stop, and why the daemon misses the 1000 ms grace after a driver release.
  - A host test models the identified sequence through the shipped unit, with a fake OSAL or supervisor where needed: a task stopped while inside the identified call, then the late send or give. It fails on the pre-fix code (shown in the PR, from a scratch worktree) and passes after.
  - The fix keeps ADR 060's model: the wait becomes a stop safe point or is bounded under `DUNEOS_STOP_GRACE_MS`, and a forced stop leaves no live handle to a freed object. `DUNEOS_STOP_GRACE_MS` is not raised.
  - ADR 060 gets an addendum if its rules change.
- [ ] AC9 — **TCP send and the fd leak.**
  - `test_netmem` closes every fd on every exit path: normal end, error, SIGTERM/stop, and a send that never completes. A host test counts fds before and after each path.
  - The PR names the cause of the stall on the default buffers (for example a TX-buffer allocation the blob retries forever below a free threshold) with its evidence from the probe build.
  - If the cause is a heap floor, AC5's `kconfig_choices` decision and the AC1 layout must clear it, and AC17 proves it.
- [ ] AC10 — **CardPuter residue.**
  - `boards/m5stack-cardputer/ram_budget.yaml` `network.permanent` attributes the 2096 B open remainder as measured or map rows, each naming its owner.
  - `per_cycle` names the call or component behind the 128/92/76 B steps, unless it is fixed.
  - `test_net_ram_ledger.py` checks the 1024 B bound once the AC21 board figure is recorded, and marks it open before that (NET-RAM-03 Amendment B logic).
- [ ] AC11 — **Board-script and tooling fixes**, each with a pytest that enters through `dbt.cli.main` or the module functions (`PYTHONPATH=tools`, no subprocess, no gitignored read):
  - (a) `tests/board/net_ram_m5.yaml` launches apps with `run -b`. A pytest over `tests/board/*.yaml` refuses a `start <name>` step whose name is not a service in the script's profile `init_flash`.
  - (b) `netref.py` finds esptool the way dbt's flash flow does when run under the system Python. The test monkeypatches the interpreter and the venv away.
  - (c) A relative `--build-root` resolves against the current directory.
  - (d) After a flash, `netref.py` re-resolves the port by USB serial number or location before reading. The test uses fake port records where the tty name changes and the serial stays.
  - (e) `dbt shell run/script` and `netref.py` send an EN reset (DTR low, RTS high ~200 ms, RTS low) before a session on a USB-UART bridge class such as the CP210x, and never on `usb-serial-jtag`, `duneos-cdc` or `rom-download`. A `--no-reset` option opts out. The test records the line sequence on a fake serial object.
- [ ] AC12 — **Docs.**
  - `docs/dev/network-memory.md` covers the M5's internal RAM with the new layout: exec pool in IRAM-only memory, the overflow, what WiFi and bala need, and why the remote runs over the station.
  - The loader or memory page in `docs/dev/` describes exec placement per chip.
  - ADR 008 addendum: exec placement on the plain ESP32.
  - ADR 079 addendum if the WiFi pre-flight thresholds become per board.
  - `CLAUDE.md`: correct every claim about exec-pool placement and the plain-ESP32 load path (grep the tree, fix every hit).
  - `docs/user/bala.md` states that the remote works beside WiFi on the M5.
  - `CHANGELOG.md` `[Unreleased]`.
  - Rows for AC15-AC24 and the kincony LEG-37 in `project/roadmap/board-runs-pending.md`; `ROADMAP.md` Now line.
  - `test_wiki_is_product_docs.py` passes (no ticket ids in `docs/`).
- [ ] AC13 — **No regression elsewhere.**
  - `python3 tools/dbt.py ram-ledger static --board <b> --check` passes for m5stack-core and m5stack-cardputer.
  - For each board whose kernel image changed, the PR states the `.data`+`.bss` delta from the map. No ESP32-S3 or P4 board loses static DRAM.
  - `tools/dbt/tests/test_ram02_static_ram.py` passes: the exec pool is never reached from an IRAM ISR, and nothing it holds runs with the flash cache off.
- [ ] AC14 — **Gates, after committing.**
  - `python3 tools/dbt.py test` passes.
  - `make -C tests/host test` builds every new suite with `-Werror`, each listed in `TESTS` before `all:`.
  - The CI pytest `FLOOR` is raised by the new count, with a comment.
  - `python3 tools/dbt.py flash kernel --build-only` passes with no new warning for m5stack-core, m5stack-cardputer, lilygo-t-embed-cc1101, guition-jc4880p443c and kincony-A16.
  - `python3 tools/dbt.py buildall` passes.
  - `dbt system check` and `dbt system size` pass for both M5 profiles.

### Board runs (orchestrator, headless, checked-in `tests/board/*.yaml`)

Common setup for the board runs:
- Peer: the T-Embed (USB 3-4), flashed with this branch, runs `run -b ap_smoke --open` on the open network `net-ram-peer`.
- M5 station: joins with `iw join --temp net-ram-peer`. The M5 has no SD card and no saved network.
- Session start: every M5 session starts with the AC11(e) reset.
- bala: always runs with the motors disabled.

- [ ] AC15 — **New layout measured.**
  - Runs: 3 cold boots each on `m5stack-core-default` and the probe build.
  - The region dump shows region 2 (IRAM-only) holding the pool and the pool's DRAM part at 0 B.
  - Idle `free` ≥ `idle_free_min` (98304 B).
  - The AC4 rows are filled from these runs and from `ps`.
  - The stock figure is retaken with `tools/netref` the same day.
- [x] AC16 — **WiFi restarts after a soft-AP stop.**
  - On `m5stack-core-netram`, repeated 3 times in one boot:
    1. station up and down;
    2. `ap_smoke --open` 60 s, then stop;
    3. station `iw join --temp` again.
  - Each start associates, with no `wifi init deferred`.
  - The probe build records the bring-up allocation figures of AC7.
  - The largest block after each stop is recorded. The third is within 4096 B of the first.
- [x] AC17 — **Transfer and tools under load.** On `m5stack-core-netram` with the boot set and launcher:
  - a 30 s `test_netmem` source to the peer completes;
  - during it, `free`, `cat /tmp/state/lwipstats` (probe build) and `ps` run;
  - afterwards no `leaked ... fd(s)` line and no `cannot pass arguments` line appear in klog.
- [ ] AC18 — **bala and the remote beside the station, 30 minutes** (`tests/board/bala-remote-headless.yaml` and `bala-remote-peer.yaml`, extended).
  - Setup on `m5stack-core-default`: `run -b wifi_daemon`, `iw join --temp net-ram-peer`, `stop launcher`, `run -b bala --remote`.
  - Load: the T-Embed runs `test_bala_remote --pattern drive --seconds 1800` against the URL and token bala prints.
  - Pass conditions:
    - (1) bala loads with no `alloc failed`, and its `launch mem:` line is recorded with the exec split.
    - (2) At every 60 s sample: INTERNAL free ≥ **32768 B** and largest ≥ **16384 B**. The low-water over the whole run is ≥ 16384 B.
    - (3) The client's final line reads `err=0`, with `p95` ≤ 100 ms.
    - (4) `/tmp/bala.txt` shows `remote drive`, `motors off`, `overruns 0`, `i2c_err 0`.
    - (5) `iw status` reads connected at every check.
    - (6) `free`, `ps` and `klog` run at the end.
    - (7) klog shows no `ENOMEM`, `alloc failed`, `cannot pass arguments`, canary, watchpoint or watchdog report.
    - (8) After `stop bala`, free is within 1024 B of the pre-bala figure, and the open-socket count equals it.
  - The same session runs BALA-02 AC23's R2-R11 steps, which closes BALA-02 AC23.
- [ ] AC19 — **bala from the launcher.**
  - On `m5stack-core-default`, with the station associated, `run -b launcher` hands off to bala (`duneos_supervisor_chain`, ADR 031) through the launcher's headless entry if one exists; otherwise this point is folded into the owner session of AC24 in BALA-02.
  - snake and tetris are each launched with `run -b` beside the associated station and load.
- [ ] AC20 — **Stop is safe.**
  - On `m5stack-core-default`, 20 cycles of: `run -b wifi_daemon`, `iw join --temp`, `iw disconnect`, `stop wifi_daemon`.
  - At least 5 of the cycles stop right after `iw disconnect` (the AC16 timing of NET-RAM-03).
  - No kernel exception, no `previous reset:` line at the next boot, and each stop logged at a safe point within the grace.
  - The same sequence runs 5 times on the CardPuter.
- [ ] AC21 — **CardPuter residue.**
  - On `cardputer-full`, NET-RAM-02 AC15's sequence, then removal of the `/tmp` files the residue script lists.
  - Free is within 1024 B of fresh-boot free minus `network.permanent`.
  - Over 3 more cycles each post-stop free stays within `per_cycle` × cycles of the first.
- [ ] AC22 — **Soft-AP beside bala, reported, not gated.**
  - On `m5stack-core-netram` (with `bala` added to its `apps_flash` if needed), `run -b ap_smoke --open` replaces the station, then `run -b bala --remote`.
  - A CardPuter station on that AP runs `test_bala_remote --pattern status --seconds 120`.
  - Free, largest and the client line go into `reclaim.remote_network_mode`.
  - If it does not fit, the run records the figures: no fix is owed here.
- [ ] AC23 — **Tooling on the bench.**
  - `tools/netref/netref.py --board m5stack-core` runs under the system Python with a relative `--build-root`.
  - `--board m5stack-cardputer` reads its figures after re-enumeration with no scratch reader.
  - After each run the board is reflashed with DuneOS and reaches the shell without a manual reset.
- [ ] AC24 — **LEG-37.**
  - 3 cold boots on every bench board whose kernel image changed: at least the M5 Core; the CardPuter and T-Embed if their image changed; the Guition if its image changed.
  - Each reaches the shell or launcher, runs `free`, `ps`, `ifconfig` and `iw scan`, and leaves klog clean.
  - The boot-stack peak is recorded against `main_task_stack` (5120 on the M5).
  - On the M5, one `bala probe` and one load of each boot-set app.
  - kincony-A16 is recorded as pending (not on the bench).

## Out of scope
- Patching the WiFi blob or lwIP, and stopping lwIP's TCP/IP thread.
- Moving app `.rodata` or data into IRAM-only memory: that memory accepts 32-bit access only, and byte loads would fault.
- The 8-bit-IRAM exception emulation as well.
- An AP owned by bala, an `ap_daemon`, `httpd_listen_on`, mDNS, TLS (NET-SVC-01 and later).
- Any change to bala's controller, estimator, gains, tricks, arbitration or remote protocol. Remote motor enable or disable.
- ESP32-S3/P4 exec placement, PSRAM boards' defaults, and profiles other than the two M5 Core ones.
- Bspgen-generated files, `third_party/`, `libdune/`, `sdk/`, `ap_smoke`.

## Risks
- **IRAM-only access rules.** One byte or halfword store to the pool raises LoadStoreError, at load time or later. AC2's fake memory aborts on such accesses, and AC15/AC18/AC24 load every boot-set app and bala on the board.
  - `.literal` reads (L32R) from IRAM are 32-bit and allowed.
  - `CONFIG_ESP_SYSTEM_MEMPROT_FEATURE=n` stays.
- **The region's size moves with the kernel's IRAM text.** The pool is sized at init from the measured region (AC1), not hard-coded. `dbt system size` reads the measured capacity row.
- **Exec overflow and fragmentation.** An on-demand 8-bit block of up to 12 KiB taken while WiFi is up can land between long-lived blocks (SUP-03, ADR 008). AC3 bounds it and logs it. AC18 samples the largest block for 30 min.
- **LEG-37.** The loader change alters what every plain-ESP32 board links and does at load. Stack lowering (AC5) can overflow into the heap far from its cause. The watchpoint and canary stay on, AC24 runs, and kincony-A16 stays pending.
- **RAM-02.** Nothing reached with the flash cache off may be in flash, and no IRAM ISR may call the heap (`test_ram02_static_ram.py`).
- **Stop semantics.** Making a WiFi wait a safe point must not let a stopped daemon leave the driver half-released (ADR 060). AC20 runs the race 20 times.
- **Remote traffic.** The `in_flight` bound (25600 B) is a worst case. If real traffic approaches it, AC18's low-water bound catches it.
- **Safety.** No motor command, and no sound: GPIO25 and `/dev/dsp` are never touched on the M5. No secret or saved network is used. Pings go only to the peer board.
- **Process.**
  - Tests construct what they assert against, never read a gitignored file, read tracked content from the index, and never call the CLI by subprocess.
  - `docs/` carries no ticket ids.
  - Never revert a file with git; fix forward.

## Open questions (defaults taken)
- Q1 — Network mode the remote is gated on: (a) station through `wifi_daemon`; (b) soft-AP only; (c) both gated.
  Default: (a), with the soft-AP measured in AC22. The measured gap is at most 4840 B in the AP's favour, about 7 % of the 65536 B that AC1 returns. An AP-only product needs an AP owner that is interim (`ap_smoke`) or still proposed (NET-SVC-01). The phone keeps its usual network.
- Q2 — Exec overflow: (a) an on-demand extent from the 8-bit heap, at most 12288 B, released when empty; (b) a fixed DRAM extent carved at boot; (c) none (bala's code must shrink).
  Default: (a). It holds 0 B at idle, the most RAM-efficient choice, and the derived need beside WiFi is about 6-10 KiB over the IRAM-only region.
- Q3 — Chip-wide or M5 only.
  Default: every plain ESP32 (a chip fact, through `#ifdef CONFIG_IDF_TARGET_ESP32` and a Kconfig default), as NET-RAM-03 did for the klog ring. kincony-A16's LEG-37 stays a pending row, the one named exception.
- Q4 — Static RX buffers on the M5.
  Default: adopt `static_rx_2` through a `board.yaml` key that bspgen translates, never a raw `kconfig:`. It is +3372 B associated and the only measured variant whose transfer completes. AC17 re-checks the transfer with it.
- Q5 — bala's `heap_size`.
  Default: lower it to the pool high-water measured over AC18 (BALA-02 Amendment C probe line) + max(25 %, 2048 B), only if that saves ≥ 4 KiB. Otherwise keep 32768. The orchestrator applies it from the board figure in a follow-up commit; the cycle records the rule.
- Q6 — `uart_shell` (20480, peak 5232) and `wifi_daemon` (10064, peak 6864) stacks.
  Default: NET-RAM-03 AC4's rule: measured peak + max(25 %, 512 B), lowered only with peaks taken over `tests/board/smoke.yaml` plus the NET-RAM and bala scripts on the M5, never below the stack `dbt` computes.
- Q7 — Arena and exec-pool capacity.
  Default: the arena shrinks only by what Q6 frees inside it and only if `dbt system size` still passes every M5 scenario with `margins.arena` 8192. The exec-pool capacity is the measured IRAM-only figure.
- Q8 — N and M of the bala run.
  Default: N = 30 min; M = 32768 B free and 16384 B largest at each sample, low-water ≥ 16384 B. Derived headroom: ≈ 37 KB before Q4/Q5/Q6.
- Q9 — Largest-block threshold.
  Default: per board; the M5 value is the measured largest single bring-up allocation + 4096 B, set by the orchestrator after AC16. Every other board keeps 16384 B until measured.
- Q10 — Crash fix approach.
  Default: make the long wait a stop safe point (ADR 060) and invalidate the stale handle at teardown. Never raise `DUNEOS_STOP_GRACE_MS`.
- Q11 — M5 reset method.
  Default: an RTS (EN) pulse with DTR low for USB-UART bridge classes, on by default, with `--no-reset`.
- Q12 — Port re-resolution after a flash.
  Default: by USB serial number, then by USB location.
- Q13 — ABI impact.
  Default: none. Exec placement and the loader are kernel-internal. If an export is unavoidable, it is an additive bump stated in the PR.
  Builder note: the default did not hold. AC3 needs `free` to print the IRAM-only part of the exec pool apart, and `duneos_meminfo_t` cannot grow without a layout change, so `duneos_meminfo_exec_split` is a new export: additive, `duneos_meminfo_t` keeps its layout, ABI 15 -> 16, an app declaring v15 or lower still loads. CHANGELOG.md states it; the PR states it too.
- Q14 — bala on `m5stack-core-netram` for AC22.
  Default: add `bala` to that profile's `apps_flash` only (not `init_flash`). `bala_safe` stays in `init_flash` of `m5stack-core-default`.

## Owner decisions after cycle 1 (2026-12-21)

- **The 3083 B "WiFi up" shortfall on the M5 is closed by stack sizing, not by an acknowledged shortfall.** Measured on the M5 with today's main: `uart_shell` uses 4688 B of its 20480 B stack after boot, `ps`, `free` and the smoke script. The builder measures the peaks itself, headless on the M5 (`dbt shell run|script --port /dev/ttyUSB0`; the M5 has no SD card, so a deep script is written to `/tmp` through the shell): `uart_shell` at the shell's deepest nesting bound (`shell_nest_ok`), `wifi_daemon` through a station join and leave. It then sets each stack to the measured peak plus 2048 B, rounded up to 1024 B. If the build system has no per-board stack override, a manifest change applies to every board only when the same deep run on the CardPuter and the T-Embed stays under the new size minus 512 B. Otherwise it adds the smallest per-board override. The measured peaks and the new sizes go in the PR body and in the board-run record.
- **AC10** (the CardPuter's 2096 B remainder and the 128/92/76 B steps) may stay `pending_board_run` if the cause is not visible in code or maps. The board run names it.
- **Builders and verifiers never run `git reset`, `git checkout -- <path>`, `git restore` or `git worktree remove`**: the harness blocks them and the run stops. Scratch worktrees go under `DuneOS.harness-wt/_tmp/wt/` and are left in place for the orchestrator to remove.

## Builder findings (not owner decisions)

- **Stack peaks, measured in cycle 2** (headless on the M5 Core, `/dev/ttyUSB0`, `dbt shell script` after a `reboot` step, `ps` high-water marks). `uart_shell` at the interpreter's nesting bound (a sourced script running `$(...)` twice, a function running `$(...)`, three nested functions, a pipeline as the leaf): 4560 B after boot, 6976 B, 7760 B, 8448 B, and 8688 B on a path whose inner command is not found. New size 8688 + 2048 = 10736 B, rounded up to 1024 B: **11264 B** (was 20480). `uart_shell` runs only on the plain-ESP32 boards (m5stack-core, kincony-A16), so no CardPuter or T-Embed run applies; kincony-A16 shares the code and the compiler and is a pending LEG-37 row. `wifi_daemon`: 6784 B (peak at start, unchanged through a scan, a join that found no peer, a disconnect, `ifconfig wlan0 down` and `up`, a stop) in a 10064 B stack: not lowered, 8192 B stay. The association path was not measured (the open peer network was not up); the board run must read `wifi_daemon` through an associated join and leave and raise `stack_size` to peak + 2048 B rounded up to 1024 B if that is above 8192 B.
- **The exec pool figure and the idle overflow, measured in cycle 3** (M5 Core, this branch's kernel, `free` and the boot log). Carving the pool through the allocator (`heap_caps`) gave `exec pool: iram-only 64960 B` on a region whose linker map has 69344 B past the kernel's code: the kernel's IRAM text did not grow (`_iram_end` 0x4008f11c is the start of the probe dump's region 2); the loss was inside the allocator (its control block at the region's start and the bucket rounding that caps one allocation at 65472 B). The HAL now reserves `[_iram_end, 0x400A0000)` from the heap (`SOC_RESERVE_MEMORY_REGION` in `arch/xtensa_esp32/hal/hal_exec_ram.c`) and the loader takes the pool from that range less a 512 B guard: **68832 B**, boot log `exec pool: iram-only 68832 B, dram 0 B (IRAM=0x4008f120, reserved range 69344 B, guard 512 B, cap 128 KB)`. `uart_shell` 19496 B + `btn_gpio` 432 B + `battery_daemon` 1252 B + `bala` 47208 B = 68388 B fit together (444 B spare), `bala probe` loads with `wifi_daemon` resident (in the overflow, 5948 B, while it lives) and the launcher stopped, and idle `free` reads `exec pool 42172 / 68832 used (iram-only 42172 / 68832, dram 0 / 0)`: the overflow holds 0 B at idle. An app under 4096 B (every bin command, 3620 B at most) is never spilled to the overflow, so a command at an idle prompt holds no 8-bit heap either.

## Builder notes, fix round (AC13/AC14 figures for the PR)

`python3 tools/dbt.py flash kernel --build-only`, exit 0 and no warning attributable to this diff (the only one is CMake's author warning from ExternalProject, in every build), on m5stack-core, m5stack-cardputer, lilygo-t-embed-cc1101, guition-jc4880p443c and kincony-A16, and on the probe build (`--net-tune probe`, build-m5stack-core.net-probe). `ram-ledger static --check` passes for m5stack-core and m5stack-cardputer.

`.dram0.data` + `.dram0.bss` + `.noinit` of each `duneos.elf` (section headers; RTC and flash excluded), the pre-change tree (`git archive 82532ad8`, built in a scratch directory with the same profiles) against this tree:

| Board | Chip | Before | After | Delta |
| --- | --- | --- | --- | --- |
| m5stack-cardputer | ESP32-S3 | 60368 | 60368 | 0 |
| lilygo-t-embed-cc1101 | ESP32-S3 | 68016 | 68016 | 0 |
| guition-jc4880p443c | ESP32-P4 | 56228 | 56228 | 0 |
| m5stack-core | ESP32 | 52640 | 52696 | +56 (`.dram0.bss`) |
| kincony-A16 | ESP32 | 51324 | 51388 | +64 (`.dram0.bss`) |

No ESP32-S3 or ESP32-P4 board loses static DRAM: `.data`, `.bss` and `.noinit` are byte-identical in size. Two things keep it so: the loader's exec-pool statistics hook is one function with an `iram` flag instead of a second hook (a new `duneos_loader_ops_t` field cost 4 B of `.bss`), and the TX-path flags `s_tx_closed` and `s_tx_busy` (a `uint8_t`) are declared next to `s_attached` so the three bytes fill that word's padding. The two plain-ESP32 boards grow by the loader's exec-pool state (`s_exec_extents` +56 B for the overflow range, `s_exec_mem` 12 B, `s_exec_overflow_bound` 4 B, `s_exec_pool_dram` 1 B, the 8 B `reserved_region_duneos_exec_ram` descriptor, less the 1 B `s_build_scratch_owned`; plain ESP32 only), the price of the IRAM-only pool; the board runs read the effect on free RAM.

The AC15 re-measure is essential, not a formality: the `bala remote` scenario of `dbt system size` passes with 444 B of exec pool headroom (68388 of 68832 B), and the idle and station targets rest on computed figures.

## Board run of 2026-12-21 (orchestrator, main `6600abef`)

Headless. Core `/dev/ttyUSB0`, CardPuter USB 3-2 (`cardputer-full`), T-Embed USB 3-4 (`t-embed-full`, the open peer AP `net-ram-peer` and the remote client). bala ran with the motors off throughout; no motor command but a stop was sent. Not delivered: AC15 and AC18-AC23 are open.

| AC | Result | Figures |
| --- | --- | --- |
| AC15 | measured, open | `exec pool: iram-only 68832 B, dram 0 B` on every boot; the probe's region dump lists DRAM regions only (no IRAM-only range). Idle free 154664/154672/154672 B, largest 110592 B (`m5stack-core-default`), 149316 B x3 (probe build). With bala beside the boot set the pool reads `iram-only 68388 / 68832` (444 B spare) and the overflow `dram 6968 / 6968`. Stock retaken 279136 B. The AC4 rows `tmp_files`, `task_stacks`, `iram_displaced_dram`, `heap_overhead`, `unattributed` are not filled. |
| AC16 | pass | 88/88 in one boot on `m5stack-core-netram` with the probe kernel. Largest after the stops 94208 B, then 90112 B (the third within 4096 B of the first). Bring-up largest single allocation 6656 B (driver init); every other step at most 1696 B. Q9: the M5 threshold is 6656 + 4096 = 10752 B, not applied in this run. |
| AC17 | pass | 89144 B associated, 61084 B (59392 B largest) during the 30 s source; `lwipstats` and `ps` run during it; `test_netmem` exits 0; no `leaked` or `cannot pass arguments` line. |
| AC18 | fail | Client `ok=17996 err=5`, `p95` 72 ms over 1800 s. Telemetry `mode=FAULT overruns=00115 dt_max_us=63143`, motors off. Low-water since boot 36880 B. After `stop bala`: 99092 B against 99200 B, sockets 0 against 0. The 60 s samples did not run: `run -b bala --remote` shows no URL (a background launch drops the app's stdout), so bala ran in the foreground and held the shell. `heap_size` (Q5) stays 32768 B: the pool high-water was not readable. |
| AC19 | fail in part | No headless launcher entry (owner session, BALA-02 AC24). `snake` loads and runs beside the station; `tetris` loads, then exits with code 11 within 10 s. |
| AC20 | fail | No exception, no `previous reset:`. Core: the 5 immediate stops at a safe point in 727-824 ms; the 15 stops 3 s after `iw disconnect`: 9 forced after 1000 ms, 6 at a safe point after 1113-1305 ms. CardPuter: 2 forced, 3 after 1159-1163 ms. |
| AC21 | fail | Fresh 132768 B, after the stop and removals 121048 B: 1188 B above `network.permanent` (bound 1024 B). Repeat cycles -96/-96/-88 B, within `per_cycle`. |
| AC22 | reported | AP up, launcher stopped: 106928 B free, 102400 B largest. `bala --remote` loads but prints no URL in 30 s on the soft-AP; no client figure. With the launcher resident bala does not load (47208 B against a 27680 B extent). |
| AC23 | fail in part | Core: system Python, relative `--build-root`, sta 279136 -> 244384 B, ap 279136 -> 242900 B, reflashed, shell reached. CardPuter: netref opens the old tty 2 s after the flash (the S3 is still re-enumerating) and does not enter download mode itself; sta 361520 -> 321852 B, ap 361520 -> 320304 B read with a scratch reader; reflashed, shell reached. |
| AC24 | pass on the bench | Core 4364/4380/4268 (default) and 4324/4308/4420 (probe) of 5632 B, `bala probe` ok each boot; CardPuter 4452/4452/4532; T-Embed 4600 x3. Guition and kincony-A16 pending. |

Also measured: `wifi_daemon` stack peak through a join and a leave, 6992 B on the Core and 7120 B on the CardPuter, of 10064 B. Peak + 2048 B rounded up to 1024 B is 9216 B, not under 8192 B: the stack is unchanged. `dbt shell --port /dev/ttyUSB0` does not pulse EN (no port record for an explicit path, and `--usb 3-1` refuses the CP2104): the Core sessions used an RTS pulse before each script. `m5stack-core-netram` now carries `bala` in `apps_flash` (Q14), for AC22.
