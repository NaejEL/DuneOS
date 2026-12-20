Status: APPROVED (orchestrator, owner autonomy mandate of 2026-12-20; owner asked for a serious RAM cost evaluation of the network stack)
Blocking questions: none
Priority: 3
Files scope: specs/SPEC-net-ram-01-network-ram-ledger.md, boards/*/ram_budget.yaml, boards/m5stack-cardputer/board.yaml, boards/m5stack-core/board.yaml, tools/duneos-bspgen.py, tools/dbt/rambudget.py, tools/dbt/netledger.py, tools/dbt/net_ram_components.yaml, tools/dbt/system.py, tools/dbt/cli.py, tools/dbt/kernel.py, tools/dbt/tests/**, profiles/*/profile.yaml, kernel/duneos_kernel/src/drivers/net/**, kernel/duneos_kernel/src/vfs/vfs_socket.c, kernel/duneos_kernel/include/duneos/ambient.h, kernel/duneos_kernel/include/duneos/netmem.h, kernel/duneos_kernel/sources.cmake, kernel/duneos_kernel/CMakeLists.txt, arch/xtensa_esp32s3/hal/lwip_start_idf.c, arch/xtensa_esp32s3/hal/hal_wifi*.c, arch/xtensa_esp32s3/hal/hal_lwip_dhcps.c, apps/system/bin/free/**, apps/user/test_netmem/**, sdkconfig.defaults, sdkconfig.net-ram-probe, tests/board/net_tune/**, platform/esp_idf/setup.cmake, tests/host/Makefile, tests/host/.gitignore, tests/host/test_netmem*.c, tests/host/test_vfs_socket.c, tests/host/stubs/**, tests/board/**, .github/workflows/ci.yml, docs/**, mkdocs.yml, project/net-ram-ledger.md, ROADMAP.md, CHANGELOG.md, CLAUDE.md, .claude/agents/factory-planner.md, .knowledge/**
Depends on: NET-CORE-01 (merged, PR #268). The baseline board measurement (AC17) may be taken earlier, on the `origin/main` commit before NET-CORE-01, and recorded as the "before" column.
Delivered when: the verifier approves AC1-AC16. Before merge, the board runs AC17-AC20 pass on the M5Stack Core (`/dev/ttyUSB0`) and the CardPuter (USB 3-2). If AC14 changes a default, AC21 (LEG-37) also passes on every board whose build changed. The T-Embed (3-4) is needed only as a station peer, or if a default it builds with changes.
Verified: factory-run-20261220-113104

Not in scope: every bspgen-generated file (`sdkconfig.board`, `board_config.h`, `partitions.csv`, `idf_target.txt`), `dependencies.lock`, `libdune/**`, `apps/system/wifi_daemon/**`, `apps/system/bin/iw/**`, `third_party/**`, `kernel/duneos_kernel/include/duneos/abi.h` (see Q9), and in `.claude/agents/factory-planner.md` everything except the "DuneOS specifics" section outside the harness markers.

# SPEC — NET-RAM-01: a RAM ledger for the network stack, measured, tooled and enforced

## Context

- **Owner requirement (2026-12-20).** "Une chose importante sera l'évaluation du coût en RAM": every network feature must have a known cost, and that cost must be enforced. RAM is the project's top constraint. Two boards on the bench have no PSRAM: the CardPuter (ESP32-S3FN8) and the M5Stack Core (plain ESP32, `boards/m5stack-core/board.yaml:10` `psram_size_mb: 0`, `wifi: true` at `:132`).
- **Figures the caller reports, not yet recorded in the tree.** On the M5Stack Core, internal free RAM is ~67.5 KB at idle and ~18.5 KB with WIFI-AP-01's soft-AP up (largest block 16 KB). So bringing WiFi up plus the AP costs ~49 KB. Whether that 49 KB includes `duneos_wifi_init()` itself is not recorded. `git grep` on `specs/`, `ROADMAP.md`, `docs/` and `project/` finds no trace of it.
- **The figures in the tree disagree with each other.**
  - ADR 030 says "WiFi + lwIP alone is ~70 KiB".
  - The WIFI-AP-01 spec and `drv_wifi.c` say about 45 KiB.
  - `boards/m5stack-cardputer/ram_budget.yaml` `wifi_stack.internal_bytes` is 41100. It was measured 2026-12-15 and not isolated again in RAM-03, which measured 58396 B with `wifi_daemon` resident.
  - `boards/lilygo-t-embed-cc1101/ram_budget.yaml` gives 51164.
  - No figure exists per socket, per TCP connection, per AP station or per in-flight packet.
- **Kernel pre-flights.**
  - `drv_wifi.c:93-94`: `WIFI_INIT_MIN_FREE_INTERNAL` 55 KiB and `WIFI_INIT_MIN_LARGEST_BLOCK` 16 KiB.
  - `drv_wifi.c:356`: `WIFI_AP_MIN_FREE_INTERNAL` is 16 KiB, flagged "provisional, to be resized from the board measurement". NET-CORE-01 AC27 resizes it from a CardPuter measurement.
  - `tools/dbt/rambudget.py:31-32` copies the init pair by hand.
- **`dbt system size` today** (`tools/dbt/rambudget.py`, called from `system.py:640` and run for every profile by the CI "Size gate" step, `ci.yml:597-608`):
  - It models the apps of each scenario: S1 boot, S2 iconcache, S3 "WiFi up" (the launcher loads beside the WiFi stack), S4 script.
  - It checks them against `boards/<board>/ram_budget.yaml`.
  - The network is modelled in two ways only:
    - `wifi_baseline` plus the init floor, when `wifi_daemon` is a boot service (`boots_wifi`);
    - one `wifi_stack` number, when `wifi_daemon` is shipped (`ships_wifi`).
  - A profile cannot declare an AP, a TCP connection count or a station count.
  - `null` prints "not measured" and passes.
  - `boards/m5stack-core/` has no `ram_budget.yaml` (M5CORE-01 spec, line 101).
- **Network knobs in `sdkconfig.defaults:80-120`, one set for every board:**
  - WiFi: static RX 4, dynamic RX 8, dynamic TX 8, AMPDU TX/RX off, `ESP_WIFI_IRAM_OPT=n`/`RX_IRAM_OPT=n`, cache TX 8, mgmt sbuf 8;
  - lwIP: IPv6 off, 8 sockets, mailboxes 16/6/6, TCP window and send buffer 2880;
  - DHCP server: 4 stations, no hostname.
  - NET-LWIP-01's P5 options record pins the lwIP values (`tools/dbt/tests/test_lwip_options.py`).
  - Per-board deviations go through `board.yaml` `kconfig:`, a raw passthrough that bspgen emits last and that refuses only watchdog symbols (`duneos-bspgen.py:2188-2213`). Typed keys are preferred where they exist (`main_task_stack`).
  - On the hosted-radio Guition the `CONFIG_ESP_WIFI_*` names map to `WIFI_RMT_*` (`duneos-bspgen.py:2138`).
- **Measurement tools today:**
  - `free` (`apps/system/bin/free/free.c`) prints `duneos_meminfo_t`: internal free, largest, low-water, the boot baselines, and the boot stack from `/tmp/state/stack`. The kernel publishes that file (`duneos_boot.c:111`), which is the precedent for kernel-published state.
  - BLE-01 is the precedent for an opt-in measurement build: an env-var overlay `sdkconfig.ble-probe` (`platform/esp_idf/setup.cmake:42`), a dated record, and a test that the default build is unchanged.
  - Engineering records live under `docs/audit-*.md`, excluded from MkDocs by name (`mkdocs.yml:16-24`), or under `project/`.
  - `klog_d` compiles to nothing under `CONFIG_DUNEOS_KERNEL_SILENT` (`klog.h:24`).
- **Phase 34** (worktree `net-core-01`, `ROADMAP.md:1918`) chains NET-CORE-01, then NET-SVC-01, then NET-CORE-02, then TLS, mDNS, SDK protocols, IPv6/NAT, network update, BLE, LoRa and other links. None of them states a RAM budget rule. NET-SVC-01 estimates 8-12 KiB per daemon, unmeasured.
- **Lessons that apply:**
  - tmpfs with WiFi up keeps a file's first chunk, so a state file is written once at start and then updated in place (ADR 034 addendum).
  - A test never reads a gitignored artefact (LEG-38), so the map file and the build `sdkconfig` are read only by `dbt` commands, never by pytest.
  - A change to what a board links runs on that board before `main` (LEG-37).

## Scope

1. **The ledger: one machine-readable source and one generated record.**
   - Per-board figures live in `boards/<board>/ram_budget.yaml`, in a new `network:` section:
     - `static`: for each component, the internal DRAM `.data`+`.bss` and the IRAM, from the map file, with the build commit;
     - `modes`: internal bytes held and the largest block left, measured for `sta` (associated, idle), `ap` (up, 0 stations), `apsta`, and later `eth`;
     - `per_unit`: bytes for each open UDP socket, each open TCP socket, each established TCP connection, each associated AP station, and the peak extra while traffic flows ("in flight");
     - `floor`: internal free and largest block that must remain with the declared network up;
     - `psram`: for each component on a PSRAM board, whether its dynamic part goes to PSRAM (`yes`/`no`/`unknown`).
   - Each figure carries `value`, `source` (`map` | `measured` | `computed` | `estimate`), `date` and `commit`. An `estimate` names its basis.
   - `boards/m5stack-core/ram_budget.yaml` is created. The `wifi_stack` key is migrated into `network.modes.sta`.
   - The components are listed in a tracked `tools/dbt/net_ram_components.yaml`, which maps archive and object names to components:
     - the WiFi blob (`libnet80211`, `libpp`, `libcore`, `libphy`, `libwpa_supplicant` and the coexistence libraries actually linked);
     - `esp_wifi`, lwIP, `esp_netif` remnants and the ESP-IDF event loop;
     - the DuneOS WiFi driver, the netdev registry, the socket VFS bridge, the DHCP-server glue and the lwIP start file;
     - the soft-AP;
     - placeholder rows, `estimate` and unmeasured: TLS/mbedTLS session, mDNS, NET-SVC-01's daemons (kernel side only: their app cost is already modelled from their ELF), and `sdk/net/httpd` per connection (kernel side only: its buffers are in the app's own pool).
   - The human-readable ledger `project/net-ram-ledger.md` embeds the table that `dbt ram-ledger table` generates from those YAML files, plus the procedure, the study and the recommendations.
2. **Measurement tooling, in three tiers.**
   - (a) **Static.** `dbt ram-ledger static --board <b> [--check]` reads `build-<b>/duneos.map` and prints each component's figures. `--check` compares them with `network.static`.
   - (b) **Runtime, shipped on every board.** The kernel records internal free and largest block before and after each named network bring-up and tear-down step into a fixed static table. It logs each delta with `klog_d`, and publishes the table, plus open/peak socket counts, at `/tmp/state/netmem`. The file is created at boot before any network step, has a fixed size, and is updated in place. `free` prints a network section from it.
   - (c) **Opt-in calibration build.** An overlay `sdkconfig.net-ram-probe` turns on lwIP's stats and memp stats when `DUNEOS_NET_RAM_PROBE=1`, the BLE-01 pattern. It is never shipped and is used once per board to cross-check the per-unit figures.
   - (d) **A side-loaded probe app, `apps/user/test_netmem`.** Modes: open N sockets; TCP sink; TCP source for T seconds; N concurrent connections. Each step prints parsable lines with the internal free, largest and low-water deltas, and the throughput.
3. **Budgets enforced.**
   - A profile may declare `network: {modes: [...], tcp_connections: N, sockets: N, ap_stations: N}`.
   - Modes are inferred when not declared, and a declaration can only add to the inference:
     - `wifi_daemon` shipped gives `sta`;
     - `ap_daemon` or `ap_smoke` shipped gives `ap`;
     - both give `apsta`.
   - `dbt system size` gains a network scenario for the declared combination, beside the S1 boot set:
     - need: the mode's bytes plus the per-unit costs times the counts;
     - available: the measured baseline minus the charged apps;
     - it fails when what is left is below `floor.internal_free`, or when the mode's largest block is below `floor.internal_largest`.
   - S3 uses the same mode figure.
   - A declared mode with no measured value is charged its estimate, labelled "estimate". With neither, the scenario fails as "cost unknown".
   - The kernel pre-flight constant for the AP is checked by pytest against every no-PSRAM board's measured AP increment.
4. **Rule for every Phase 34 spec**, written into `ROADMAP.md` Phase 34 and into the "DuneOS specifics" section of `.claude/agents/factory-planner.md`:
   - a network spec states its predicted internal-RAM cost (static and per mode/unit) in its Context;
   - it fills or updates its `ram_budget.yaml` `network` rows from a board measurement before merge;
   - it keeps `dbt ram-ledger static --check` and `dbt system size` green.
5. **Tuning study.**
   - A tracked way builds a kernel variant with a named knob set, in its own build directory, without changing the default build.
   - A measured table on the M5Stack Core and the CardPuter covers the variants of AC13.
   - The record recommends defaults per board.
   - Any default that changes is applied through a typed `board.yaml` key that bspgen emits (Q6), or through `sdkconfig.defaults` when it holds for every board. It is LEG-37-run on each board whose build changes.
6. **Board-run safety.**
   - Runs are headless.
   - Station runs use the board's existing known network through `wifi_daemon`. AP runs use an open test AP (`ap_smoke … --open`).
   - No script reads `/data/wifi/known.yaml` or `/etc/wifi/known.yaml`, or prints any credential.
   - No motor, I2C actuator, GPIO output or sound command is issued.
7. **Docs.**
   - A product page `docs/dev/network-memory.md` in the nav covers: reading `free`'s network section, the profile `network:` key, the `ram_budget.yaml` `network` section, the tuning knobs and their trade-offs. It carries no ticket IDs.
   - CHANGELOG, ROADMAP Phase 34 row and §6 rows, and the CI pytest `FLOOR` are updated.
8. **Builder rules.**
   - Never `git commit --amend`.
   - Commit before running a test that reads the index.
   - `git submodule update --init` if submodules are missing.

## Acceptance criteria

### Ledger and static tooling
- [ ] AC1 — **Components file and table.**
  - `tools/dbt/net_ram_components.yaml` lists every component of Scope 1.
  - `dbt ram-ledger table` prints one row per component per board, from the tracked `ram_budget.yaml` files only.
  - `tools/dbt/tests/test_net_ram_ledger.py`, reading the git index, asserts:
    1. every `network` figure of every `ram_budget.yaml` has `value`, `source` in the closed set, `date` and `commit` (an `estimate` has a non-empty `basis` instead of `commit`);
    2. every component of the components file appears in the m5stack-core and m5stack-cardputer files;
    3. the table embedded in `project/net-ram-ledger.md` is byte-identical to the one the command generates.
  - The PR records the negative case of (3), an edited cell.
- [ ] AC2 — **Static from the map.**
  - `tools/dbt/tests/test_netledger_static.py` builds a synthetic GNU ld map in `tmp_path` and checks that `dbt ram-ledger static` (entered through `dbt.cli.main()`) attributes `.data`, `.bss`, `.dram*` and `.iram*` input sections to the right components, including one archive member listed twice.
  - `--check` exits non-zero in three cases:
    - (a) a component exceeds its recorded value by more than the tolerance (Q4);
    - (b) a map input whose archive matches the blob patterns `lib*wifi*|libnet80211|libpp|libphy|libcore|libwpa*` is not attributed;
    - (c) the board has no `network.static` record.
  - Each case is a named test.
- [ ] AC3 — **Static check in CI.**
  - The `kernel-build` job runs `python tools/dbt.py ram-ledger static --board "$BOARD" --check` after the build for every board whose `ram_budget.yaml` has `network.static`.
  - `network.static` is filled for m5stack-cardputer and m5stack-core, at least.
  - The CI run of the PR is green on that step.

### Runtime tooling
- [ ] AC4 — **Step table.**
  - `tests/host/test_netmem.c` compiles the shipped netmem unit against a fake `osal_mem_info`.
  - These steps each record one entry with interface name, free before and after, and largest after: driver init, lwIP start, `wlan0` attach, `wlan0` associated with a lease, `ap0` link up, `ap0` addressed with its DHCP server, `ap0` down, `wlan0` disconnected.
  - The table keeps its named constant size; once full, the newest entry replaces the oldest.
  - The published record has the same size before and after 100 updates.
  - Recording works with `CONFIG_DUNEOS_KERNEL_SILENT` defined, because the record does not depend on `klog_d`.
- [ ] AC5 — **Hooks in place.**
  - A pytest on the index asserts that each step of AC4 is recorded from the kernel file that performs it (the netdev, WiFi and DHCP-server sources).
  - `dbt ram-ledger static` on the CardPuter build shows the netmem unit costing at most 512 B of internal DRAM. The value is recorded in the PR.
- [ ] AC6 — **`free` network section.**
  - A host test of `free`'s pure formatting unit takes a fixed `/tmp/state/netmem` sample. It prints one line per step, with the signed delta, and one `sockets open N peak M` line.
  - With the file absent, `free`'s output is unchanged.
  - `test_bin_args_need_fs_read.py` still passes.
- [ ] AC7 — **Probe app.**
  - `apps/user/test_netmem` builds for m5stack-core and m5stack-cardputer through `dbt buildall`. Its manifest has `NET | FS_READ` and a `heap_size` > 0, so its own buffers come from its pool and stay out of the kernel delta.
  - A host test of its pure unit (argument parsing and the report line format) passes.
  - A pytest asserts that it calls no `duneos_wifi_*`, `i2c`, `gpio` or `/dev/dsp` API.
- [ ] AC8 — **Calibration overlay.**
  - `sdkconfig.net-ram-probe` exists and the record quotes it verbatim.
  - For m5stack-cardputer and m5stack-core, the default `dbt flash kernel --build-only` gives a `build-<b>/sdkconfig` with `# CONFIG_LWIP_STATS is not set`.
  - With `DUNEOS_NET_RAM_PROBE=1` and the record's procedure, the build passes and has `CONFIG_LWIP_STATS=y`.
  - Verified by grep of both artefacts, recorded in the PR.

### Budgets
- [ ] AC9 — **Schema.**
  - `rambudget.load_capacity` reads the `network` section.
  - A file still carrying `wifi_stack` is refused with a message naming `network.modes.sta`.
  - The three existing files and the new m5stack-core file are migrated, and their measured values are preserved with their sources.
  - `test_rambudget.py` passes, with fixture cases for each figure kind written in `tmp_path`.
- [ ] AC10 — **Profile key.**
  - `load_profile` accepts `network:` with `modes` ⊂ {`sta`, `ap`, `apsta`, `eth`} and non-negative integer counts, and refuses an unknown key or mode by name.
  - The inference of Scope 3 is tested on fixture profiles: `wifi_daemon` only; `ap_smoke` only; both; a declaration adding `apsta` to an inferred `sta`.
- [ ] AC11 — **Network scenario.** Fixture cases in `test_rambudget.py`:
  - exactly at the floor passes;
  - 1 B under it fails, and the output names the mode and the largest per-unit contributor;
  - a mode with only an estimate passes with the label `estimate`;
  - a mode with neither fails with `cost unknown`;
  - a `known_shortfalls` entry for the new row turns the failure into the acknowledged warning;
  - a declared `tcp_connections: 2` adds 2 × `per_unit.tcp_connection`;
  - S3 uses `network.modes.sta`.
- [ ] AC12 — **Every profile sized; pre-flight constant tied to the ledger.**
  - The CI size gate passes for every profile: each fits, or carries a `known_shortfalls` entry with its board measurement.
  - `m5stack-core-default` is sized with its inferred `sta`.
  - `tools/dbt/tests/test_wifi_preflight_vs_ledger.py` reads `WIFI_AP_MIN_FREE_INTERNAL` from `drv_wifi.c`. For every board with `psram: 0` and a measured `ap` and `sta`, it asserts the constant is ≥ `modes.ap − modes.sta`.
  - `rambudget.py` reads `WIFI_INIT_MIN_*` from `drv_wifi.c` instead of copying them, as it already does for `DUNEOS_POOL_EXTERNAL_MIN`.

### Tuning
- [ ] AC13 — **Variants build.**
  - Each variant is a tracked file under `tests/board/net_tune/`, built by a documented `dbt` invocation into its own build directory. The default build directory and `build-<b>/sdkconfig` are unchanged, which the PR shows with a diff of the default sdkconfig before and after.
  - Mandatory variants:
    - baseline;
    - `ESP_WIFI_DYNAMIC_RX_BUFFER_NUM` 4 and 16;
    - `ESP_WIFI_STATIC_RX_BUFFER_NUM` 2;
    - `ESP_WIFI_DYNAMIC_TX_BUFFER_NUM` 4;
    - `ESP_WIFI_CACHE_TX_BUFFER_NUM` 4;
    - `LWIP_TCP_WND_DEFAULT`/`SND_BUF_DEFAULT` 1440 and 5760;
    - `LWIP_MAX_SOCKETS` 4;
    - TCP/IP task stack 1 KiB below the current value;
    - `LWIP_DHCPS_MAX_STATION_NUM` and the AP's max stations at 1 and 2;
    - AMPDU RX on (PSRAM-board contrast, measured on the CardPuter only if it builds).
  - A value ESP-IDF refuses is recorded as "refused by Kconfig" with the message.

### Rules and docs
- [ ] AC14 — **Recommendations applied.**
  - `project/net-ram-ledger.md` ends with a per-board recommended set (M5Stack Core, CardPuter; PSRAM boards keep the current set unless measured).
  - Each value that differs from today's is applied as Q6 decides. bspgen's emission is covered by a pytest that regenerates into `tmp_path`, including the `WIFI_RMT_*` mapping on a hosted-radio fixture.
  - `test_lwip_options.py` and the ADR 013 options record follow any lwIP value that changes.
  - If no default changes, the record says why, figure by figure.
- [ ] AC15 — **Phase 34 rule.**
  - `ROADMAP.md` Phase 34 has a "RAM cost rule" paragraph stating Scope 4, and a NET-RAM-01 row placed after NET-CORE-01.
  - The "DuneOS specifics" section of `.claude/agents/factory-planner.md` gains the same rule as item 7. The harness-managed blocks are byte-identical to before.
- [ ] AC16 — **Docs and gates.**
  - `docs/dev/network-memory.md` is in the `mkdocs.yml` nav. `test_wiki_is_product_docs.py` passes.
  - CHANGELOG `[Unreleased]` has an entry.
  - The CI pytest `FLOOR` is raised by the new count, with a comment.
  - `python3 tools/dbt.py test` passes. `python3 tools/dbt.py flash kernel --build-only` passes with no new warning for m5stack-cardputer, m5stack-core, lilygo-t-embed-cc1101, guition-jc4880p443c and kincony-A16. `python3 tools/dbt.py buildall` passes.

### Board runs (headless, checked-in `tests/board/net_ram_*.yaml`)
- [ ] AC17 — **Baseline ledger.** On the M5Stack Core and the CardPuter, the default profile with `free` read at each point (internal free, largest, low-water, and the netmem table once it exists):
  1. idle without WiFi;
  2. `wlan0` associated with the board's existing known network, idle;
  3. `ap0` up, open (`ap_smoke net-ram-test --open`), 0 stations;
  4. STA+AP;
  5. AP with 1 station: the other board joins the open test AP;
  6. after `stop`, back to idle, within 1 KiB of point 1.

  The figures fill `network.modes` with commit and date. The caller's ~67.5/18.5 KB M5 figures are re-measured, and both readings are recorded side by side. If a board has no known network, its STA points are recorded as pending in ROADMAP §6. A network is never added.
- [ ] AC18 — **Per-unit figures.** With `test_netmem` on each board, the per-unit figures are recorded and fill `network.per_unit`:
  - open 1, 4 and 8 UDP sockets, and the same with TCP;
  - 1 and 2 established TCP connections to a `test_netmem` sink on the peer board;
  - a 30 s TCP transfer in each direction, giving the in-flight peak (idle-connected free minus low-water) and the throughput in KB/s.

  The calibration build (AC8) is run once per board, and its memp and pbuf stats are recorded next to the delta figures.
- [ ] AC19 — **Tuning table.** For every AC13 variant, on both boards, the record has measured figures:
  - internal free and largest, idle-associated;
  - the in-flight peak;
  - TCP throughput in both directions;
  - whether one AP station joins and fetches `GET /` from `ap_smoke`.

  The PR names the commit of each row.
- [ ] AC20 — **Safety audit.** `tools/dbt/tests/test_net_ram_board_scripts.py`, reading the index, fails if any `tests/board/net_ram_*.yaml` or `tests/board/net_tune/**` contains any of: `known.yaml`, `psk`, `passphrase`, `i2c`, `gpio`, `bala`, `motor`, `/dev/dsp`, `tone`, `play`. The PR records the negative case.
- [ ] AC21 — **LEG-37 for changed defaults.** For each board whose build changes under AC14: 3 cold boots reaching the launcher (or the shell); `free`, `ps`, `ifconfig`, `iw scan` run; `klog` shows no canary, end-of-stack watchpoint or task-watchdog report; AC17 point 2 or 3 still works. The PR holds the transcripts.

## Out of scope
- Making any network feature smaller beyond choosing knob values: no lwIP or blob patching, no new allocator. Any such idea is recorded as a follow-up in the ledger.
- TLS, mDNS, and NET-SVC-01's daemons themselves: their rows are estimates here and are measured by their own specs under the Phase 34 rule.
- `LWIP_STATS` or any memp-stats option in a shipped build.
- Exported symbols and `DUNEOS_ABI_VERSION`, unless Q9 forces it.
- A per-interface RAM field in NET-CORE-01's frozen `struct duneos_if_stats`.
- Ethernet measurements: the kincony-A16 is not on the bench. Its `eth` mode is an `estimate` row.
- Bspgen-generated files, `wifi_daemon`, `iw`, `libdune/`.

## Risks
- **Default changes are LEG-37 changes.** A changed `sdkconfig.defaults` value reaches every board, including the T-Embed and the hosted Guition. That is why Q6 prefers per-board typed keys and AC21 runs each changed board.
- **Chip differences.** On the plain ESP32, IRAM is not heap, so `ESP_WIFI_IRAM_OPT` trades differently than on the S3's unified D/IRAM. Figures are per board and never carried across chips.
- **Largest block is not additive.** The scenario uses the measured largest block per mode, not a sum. A combination never measured is "unknown", not derived.
- **Measurement noise.** WiFi buffers are allocated lazily, and the low-water figure depends on traffic. Each figure records how many runs it took and the spread. The tolerance (Q4) applies only to static figures.
- **tmpfs with WiFi up.** `/tmp/state/netmem` must exist at full size before the first network step, otherwise its updates fail once WiFi is up (ADR 034 addendum).
- **Kernel cost of the tooling itself.** The step table and hooks are capped at 512 B (AC5), and their stack use on `main_task` paths must be checked (LEG-37).
- **Today's M5 AP state leaves 18.5 KB free and a 16 KB largest block.** The launcher likely cannot load beside it. The new gate may turn a currently green profile red the day it declares `ap`. That is the intended finding, acknowledged through `known_shortfalls` with the measurement, or fixed by tuning.
- **Station test entries.** Joining the open test AP stores an open entry in the station board's known networks. The owner removes it, and scripts never read the file.
- **Conflicts with NET-CORE-01** if built in parallel: same driver files, ci.yml `FLOOR`, ROADMAP. Hence the ordering in Q1.

## Open questions (defaults taken)
- Q1 — Order: run in parallel with NET-CORE-01, right after it, or after NET-SVC-01?
  Default: right after NET-CORE-01 and before NET-SVC-01 and NET-CORE-02. The runtime hooks go into the files NET-CORE-01 rewrites, and per-interface figures need its registry. NET-SVC-01 and NET-CORE-02 then measure themselves with this tooling (recommend adding NET-RAM-01 to their Depends on). The AC17 baseline may be taken on today's `main` as the "before" column.
- Q2 — Where the ledger lives.
  Default: figures in `boards/<board>/ram_budget.yaml` (already the measured-capacity source `dbt` reads), and a generated table in `project/net-ram-ledger.md`, kept identical by AC1. Not `docs/`: it is an engineering record with dates and commits.
- Q3 — Runtime view: a kernel-published state file, a new ioctl or export, or klog only?
  Default: `/tmp/state/netmem` plus `klog_d`. This follows the `/tmp/state/stack` precedent, costs no ABI, and survives `CONFIG_DUNEOS_KERNEL_SILENT`. klog alone is lost on silent builds and when the ring wraps.
- Q4 — Static tolerance in `--check`.
  Default: 256 B per component. Growth beyond that needs an updated `network.static` in the same PR, which makes the cost visible in review.
- Q5 — Unmeasured declared mode: pass with "not measured" (today's convention), charge an estimate, or fail?
  Default: charge the estimate and label it; fail when there is no figure at all. The owner asked for enforced costs, and the existing "not measured passes" rule would let a new feature ship uncosted.
- Q6 — How a per-board knob is set: raw `board.yaml` `kconfig:` lines, a typed key, or `sdkconfig.defaults`?
  Default: a typed `network_memory:` block in `board.yaml`, translated by bspgen (with the `WIFI_RMT_*` names on hosted radios). Bspgen refuses a raw `kconfig:` entry for the same symbol, as it does for `main_task_stack`. `sdkconfig.defaults` changes only for a value that is better on every board.
- Q7 — Floor values when a board does not declare `network.floor`.
  Default: `margins.internal` (8192 B, already in every file) for free, and 16 KiB for largest (`WIFI_MIN_LARGEST_BLOCK`, the block the kernel already demands for WiFi). Each board may raise both.
- Q8 — Peer for throughput runs: the host PC or a second board?
  Default: a second DuneOS board (M5 Core ↔ CardPuter, T-Embed as a spare). Whether the PC shares a network with the boards is not known, and the run must stay headless and reproducible.
- Q9 — If publishing socket counts or the step table needs a new export, bump the ABI or keep it kernel-internal?
  Default: kernel-internal (the kernel writes the file, `free` reads it). No `DUNEOS_ABI_VERSION` change. If the Builder finds an export unavoidable, it bumps the ABI by the usual additive rule and says so in the PR.
- Q10 — Inference of modes from shipped apps when `network:` is absent.
  Default: on (Scope 3). It keeps existing profiles valid and charges what a profile can start. A declaration can add to the inference, never remove from it.
- Q11 — (orchestrator, 2026-12-20, after round 1) M5 Core figures and other boards' kernel builds.
  Decision: build the M5 Core (and any other board whose figure is needed) in a scratch worktree under `/home/naej/repos/DuneOS.harness-wt/_tmp/wt/<name>` (never under `/tmp`), with its own `.duneos_board`; remove it when done. The M5 Core is connected on `/dev/ttyUSB0`: a measured figure from it is better than an estimate, and an estimate for a connected board does not pass. The AP-mode largest-block check must fail, not pass, when the board declares AP and no figure exists (Q5). Kernel builds of the boards nobody measures (Guition, kincony) are left to CI.
  Addendum (orchestrator, after round 3): the orchestrator prepared `/home/naej/repos/DuneOS.harness-wt/_tmp/wt/m5core-ram` (submodules filled, `.duneos_board` = `m5stack-core`, kernel built in `build-m5stack-core/` at the branch head `829a768c`). The Builder reads the M5 Core static figures from that build's map; if the branch code changes a measured component after that commit, it runs `git -C <wt> checkout --detach <new head>` then `python3 tools/dbt.py flash kernel --build-only` from that worktree. Never create, copy into or remove a worktree: the orchestrator owns that one and removes it after the merge.
