Status: DELIVERED
Blocking questions: none
Files scope: ROADMAP.md, specs/SPEC-ble-01-measure-ble-cost.md, .github/workflows/ci.yml, docs/audit-ble-cost-2026-12.md, docs/adr/048-*.md, docs/adr/README.md, CMakeLists.txt, kernel/duneos_kernel/Kconfig, kernel/duneos_kernel/CMakeLists.txt, kernel/duneos_kernel/src/diag/**, sdkconfig.ble-probe, tests/host/**
Depends on: CTRL-01
Priority: 2

# SPEC — BLE-01: Measure what BLE costs before promising it
## Context
- `ROADMAP.md` §6ter, BLE-01 entry: "The cost has never been measured; the only radio figure on record is WiFi + lwIP at ~70 KiB (ADR 030). Method: free internal heap (`heap_caps_get_free_size(MALLOC_CAP_INTERNAL)`) with and without the controller and NimBLE, WiFi on and off, on the CardPuter and the T-Embed. An ADR then decides 'every board' or 'PSRAM-gated via REQ-01'. Verified by: the measured figures and that ADR."
- No `CONFIG_BT*` exists anywhere in the tree: not in `sdkconfig.defaults`, not in any `boards/*/board.yaml`, not in bspgen (`specs/SPEC-apps-01-app-collection-phase.md:16`). ADR 009 puts Bluetooth in the kernel. ADR 013:154 defers the BLE API to a future ADR.
- There are precedents for how measurements are done and recorded. `docs/audit-ram-2026-06.md` is a dated RAM audit with static-image figures. The `free` bin (`apps/system/bin/free/free.c`) reads `duneos_meminfo_t` (`kernel/duneos_kernel/include/duneos/meminfo.h:22-35`: `internal_free`, `internal_largest`, `internal_min_free`, …). `drv_wifi.c:93-94` refuses WiFi bring-up below 55 KiB free internal or 16 KiB largest block.
- Budget: on the CardPuter (no PSRAM) about 193 KiB of heap is left at boot, against about 198 KiB of reservations (arena + exec pool + WiFi), per `docs/audit-ram-2026-06.md` §1.1. The kernel partition is 1.5 MB (`tools/duneos-bspgen.py:733` `_KERNEL_SIZE`).
- The highest ADR is 047, so this spec's ADR is 048.

## Scope
1. **An opt-in measurement build.** A tracked, documented way to build the kernel for `m5stack-cardputer` and `lilygo-t-embed-cc1101` with the BT controller and the NimBLE host compiled in. It is off by default, and the default build of every board is unchanged by it.
2. **A probe**, compiled only in that build, that reports `internal_free` and `internal_largest` for each state of the matrix below and writes them somewhere readable on the board (klog or `/tmp/state`). If a BT init call fails, the probe records the failure instead of aborting.
3. **A measurement record**, `docs/audit-ble-cost-2026-12.md`. It holds the exact procedure, the exact BT sdkconfig fragment, and an empty results table for the matrix: {BT not compiled, BT compiled but not initialised, controller enabled, controller + NimBLE host scanning} × {WiFi off, WiFi associated} × {CardPuter, T-Embed}, i.e. 16 cells × 2 metrics. It also has a static-image table (DIRAM / IRAM / flash) for each board, with and without BT compiled.
4. **ADR 048**, at status Proposed. It states the rule that will pick "every board" or "PSRAM-gated via REQ-01" from the figures, and how an app declares the need in each outcome.
5. **ROADMAP update**: the BLE-01 entry links the spec, the record and ADR 048, and says the board runs are open.

## Acceptance criteria
- [ ] AC1. `docs/audit-ble-cost-2026-12.md` exists and contains:
  - the exact sdkconfig fragment the measurement build applies;
  - the step-by-step procedure, from build command to reading the figure on the board;
  - a results table with exactly the 16 rows of the Scope 3 matrix and the columns `internal_free` and `internal_largest`.
  
  Verified by reading the file and counting the table rows.
- [ ] AC2. The default build is untouched. For `m5stack-cardputer` and `lilygo-t-embed-cc1101`, after bspgen and `idf.py fullclean`, `idf.py build` passes with no new warning. The resulting `build/sdkconfig` contains `# CONFIG_BT_ENABLED is not set`, and `build/duneos.map` contains no symbol matching `esp_bt_|ble_hs_|nimble`. Verified by `grep` on both artefacts, per board.
- [ ] AC3. The measurement build builds. Following the procedure of AC1 verbatim, `idf.py build` passes for both boards, and the resulting `build/sdkconfig` has `CONFIG_BT_ENABLED=y` and `CONFIG_BT_NIMBLE_ENABLED=y`. Verified by running the procedure and grepping `build/sdkconfig`.
- [ ] AC4. No ABI or export change. `git diff origin/main -- kernel/duneos_kernel/include/duneos/abi.h kernel/duneos_kernel/src/symbols.c kernel/duneos_kernel/src/api.c` is empty. Verified by that command.
- [ ] AC5. The static-image table in the record is filled for both boards, with and without BT. It holds the DIRAM used, IRAM used and flash code+rodata figures as printed by `idf.py size` for the AC2 and AC3 builds; these are host-side and need no board. Verified by re-running `idf.py size` on the same commit.
- [ ] AC6. `docs/adr/048-*.md` exists with `**Status:** Proposed`. It states a decision rule that is numeric and bound to named cells of the AC1 table. It states how an app declares BLE need in each outcome: either the REQ-01 `requires:` token, or "no marker". `docs/adr/README.md` has a row for 048. Verified by reading both files.
- [ ] AC7. The pure parts of the probe (state sequencing, formatting of the result record) have a host test under `tests/host/` that passes with host gcc. Verified by building and running it per `docs/testing.md`.
- [ ] AC8. The `ROADMAP.md` BLE-01 entry links `specs/SPEC-ble-01-measure-ble-cost.md`, `docs/audit-ble-cost-2026-12.md` and ADR 048, stays `[ ]`, and names the open board runs (AC9). `.github/workflows/ci.yml` is unchanged unless Q4 is answered otherwise. `python -m pytest tools/dbt/tests -q` is green. Verified by reading the files and running the tests.
- [ ] AC9 (post-merge, on hardware). All 16 cells of the AC1 table are filled on a CardPuter and a T-Embed, each with two numbers or the `esp_err` name of the failing call, together with the commit hash measured. ADR 048 then moves to Accepted with the outcome its own rule produces, and the `ROADMAP.md` "BLE scan" App-families row is updated to that outcome. Verified by reading the record and the ADR.

## Out of scope
- Any BLE driver, API, daemon, `/dev` node or GATT surface; 6bis.5 and the BLE app family.
- Enabling BT in any shipped configuration, any `board.yaml`, or bspgen. Hand-editing bspgen-generated files.
- Exported symbols, `abi.h`, `DUNEOS_ABI_VERSION`.
- Tuning BLE memory (frugal NimBLE settings in the style of ADR 030). The ADR may recommend it as follow-up work.
- Classic Bluetooth, and boards other than the two named.

## Risks
- **CardPuter abort.** `esp_bt_controller_init`/`nimble_port_init` may hit an `ESP_ERROR_CHECK` abort when heap is short (Hard-Won Lesson: "pre-flight what IDF would check"). The probe must check the heap first or record the error, so that a failed cell is still a result and not a reboot loop.
- **Static cost on every board.** The BT controller reserves static DRAM/IRAM at link time. The "compiled but not initialised" row exists to expose this cost, which is paid even if BLE never starts.
- **WiFi + BLE coexistence.** It needs the ESP-IDF coexistence module. The coexistence setting must be recorded in the fragment, or the "WiFi associated" rows are not comparable.
- **Partition size.** NimBLE + controller add a large amount of flash code, and the factory partition is 1.5 MB (`duneos-bspgen.py:733`). If the measurement build overflows it, AC3 fails. That is itself a finding to record, but bspgen must not be changed to absorb it.
- **Stack depth (LEG-37).** The probe adds frames. It must not run on `main_task` deep in the boot chain; the boot-stack figure reported by `free` should be checked in the measurement build.
- **VFS slots.** NimBLE registers no VFS fd range, but if the probe adds a mount, count the slots (`CONFIG_VFS_MAX_COUNT=12`).
- **Rot.** Without a CI job (Q4) the measurement build can stop compiling unnoticed.

## Open questions
- Q1. How is the measurement build selected? (a) A tracked sdkconfig overlay, opt-in through an environment variable read in `CMakeLists.txt`. (b) A kernel Kconfig option, default `n`, set by a local `sdkconfig` edit. (c) Untracked local edits, documented only in the record.
  Default: (a). It is reproducible by a third party, leaves the default `SDKCONFIG_DEFAULTS` list unchanged when the variable is absent, and is checked by AC2/AC3.
- Q2. Which NimBLE role set is measured?
  Default: observer/central only (scan). That is the "BLE scan, own-device tools" family the gate serves. Other roles stay at ESP-IDF defaults, and everything is recorded verbatim in the fragment.
- Q3. What is the decision rule in ADR 048?
  Default: "every board" if and only if, in the CardPuter cell "controller + NimBLE scanning, WiFi associated", `internal_free` ≥ 55 KiB and `internal_largest` ≥ 16 KiB. These are the existing WiFi bring-up watermarks (`drv_wifi.c:93-94`), i.e. the board keeps the headroom it already demands. Otherwise "PSRAM-gated via REQ-01 (`requires: {psram: true}`)".
- Q4. Should CI build the measurement configuration so the recipe does not rot?
  Default: no. A BT build adds a full kernel build per board to CI for a one-off measurement. Leave `.github/workflows/ci.yml` unchanged and record the risk.
- Q5. On the T-Embed (PSRAM), is NimBLE measured with its default allocation, or with allocation moved to SPIRAM?
  Default: the ESP-IDF default allocation, measured as internal heap as BLE-01 specifies. The SPIRAM variant is mentioned in the ADR as a lever, not measured.
- Q6. CLAUDE.md already says "45 ADRs, 000 to 044", which is out of date since 045-047. Should this spec fix the count when it adds 048?
  Default: no. CLAUDE.md is outside Files scope; the stale count is reported to the PO as documentation debt.

---

I made no edits. Relevant paths:
- `/home/naej/repos/DuneOS/ROADMAP.md` (§6ter BLE-01 and DATA-02 entries)
- `/home/naej/repos/DuneOS/specs/SPEC-data-02-wifi-data-path.md`
- `/home/naej/repos/DuneOS/docs/adr/030-wifi-frugal-memory.md`
- `/home/naej/repos/DuneOS/docs/audit-ram-2026-06.md`
- `/home/naej/repos/DuneOS/kernel/duneos_kernel/include/duneos/meminfo.h`
- `/home/naej/repos/DuneOS/kernel/duneos_kernel/src/drivers/net/drv_wifi.c`
- `/home/naej/repos/DuneOS/CMakeLists.txt`
- `/home/naej/repos/DuneOS/tools/duneos-bspgen.py`
