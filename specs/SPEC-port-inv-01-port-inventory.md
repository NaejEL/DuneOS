# SPEC — PORT-INV-01: ESP-IDF / Xtensa port inventory

Status: DELIVERED
Blocking questions: none
Files scope: docs/dev/port-inventory.md, tools/dbt/port_inventory.py, tools/dbt/cli.py, tools/dbt/tests/test_port_inventory.py, mkdocs.yml, docs/dev/adding-an-architecture.md, docs/dev/dbt/overview.md, ROADMAP.md, CHANGELOG.md, CLAUDE.md, specs/SPEC-port-inv-01-port-inventory.md
Depends on: none
Priority: 1

## Context

Item 9 of ROADMAP §6 (`ROADMAP.md:2126-2129`) is the last exit criterion of the milestone: "Every remaining ESP-IDF / Xtensa touchpoint in the kernel, the SDK and dbt: where it is, behind which interface, and what the P4 port must rewrite." Phase 28 (`ROADMAP.md:2170-2172`) says this inventory is its plan. The CLAUDE.md milestone row still lists it as open.

Measured on 2026-12-15 (rgkb index fresh), comments included in these counts:
- **C/H/CMake/Kconfig:** about 84 tracked files under `kernel/ sdk/ libdune/ lib/ arch/ main/` match ESP-IDF, FreeRTOS or Xtensa patterns. The biggest are `loader.c` (157 hits), `osal_freertos.c`, `vfs.c`, `hal_wifi.c`, `supervisor.c` and `drv_wifi.c`. The `.c/.h` files with an ESP-IDF, FreeRTOS or vendor `#include` are a subset of 47.
- **dbt:** 18 files under `tools/dbt/` (tests excluded), led by `toolchain/esp_idf.py`, `setup.py`, `tui.py`, `qemu.py`, `sdkconfig_check.py` and `flashimg.py`. `tools/duneos-bspgen.py` emits `sdkconfig.board`, which makes it an ESP-IDF touchpoint too.
- **Interfaces that already exist:**
  - OSAL ([ADR 050](docs/adr/050-osal-boundary.md); its OSAL-02 addendum lists what remains: `loader.c` FreeRTOS includes, `drv_wifi.c` `esp_heap_caps.h`).
  - HAL headers `kernel/duneos_kernel/include/duneos/hal_*.h`, implemented in `arch/*/hal/`.
  - The toolchain plugin `tools/dbt/toolchain/esp_idf.py`.
  - `arch/*/arch.cmake`.
- **Comment noise:** many hits are prose in comments (`hal_gpio.h:6-7`, `abi.h:22-25`, `loader_reloc_riscv.c:17` only *mention* ESP-IDF or Xtensa). The detection rule ignores comments.

Pattern to follow: `tools/dbt/tests/test_devfs_rows.py` — reads the git index (`ls-files -s` + `cat-file blob`), asserts a minimum count so an empty sweep cannot pass, has red-proof tests.

**Granularity:** one row per file; the committed doc carries **no** line numbers (they would go stale on almost every kernel edit). The doc carries file, touchpoint **kinds**, interface and Phase 28 action; the test checks file set and kinds both ways; `dbt port-inventory` prints the live `file:line:kind` list.

**Generated or hand-written:** hybrid. Machine columns (file, kinds) are checked against a scan; judgement columns (interface, action) are hand-written and checked against a fixed vocabulary plus path rules.

## Scope

### Detection rule

In `tools/dbt/port_inventory.py`: pure, reads text through an injected reader, no I/O of its own.

**Scanned set.** Tracked files (`git ls-files`) under `kernel/`, `sdk/`, `libdune/`, `lib/`, `arch/`, `main/` and `tools/dbt/`, plus `tools/duneos-bspgen.py`.
- File types: `.c`, `.h`, `.py`, `.cmake`, `CMakeLists.txt`, `Kconfig*`, `idf_component.yml`.
- Excluded: `tools/dbt/tests/**` and `tools/dbt/port_inventory.py` itself.

**Comment stripping before matching:**
- `.c/.h`: remove `/* … */` and `// …`. String literals are kept.
- Every other type: remove lines whose first non-blank character is `#`. Python docstrings are kept.

**Kinds.** A file gets every kind with at least one hit:

| Kind | Applies to | Patterns |
| --- | --- | --- |
| `inc` | `.c/.h` | `#include` of `esp_*`, `freertos/`, `driver/`, `hal/`, `soc/`, `rom/`, `xtensa/`, `sdkconfig.h`, `tusb*`, `tinyusb*`, `lwip/`, `nvs*`, `spi_flash*` |
| `api` | `.c/.h` | `esp_\w+\s*\(`, `heap_caps_\w+`, `esp_err_t`, `ESP_OK`, `ESP_FAIL`, `ESP_ERR_\w+`, `ESP_ERROR_CHECK`, `IRAM_ATTR`, `DRAM_ATTR`, `RTC_\w*_ATTR`, `EXT_RAM_\w*ATTR` |
| `rtos` | `.c/.h` | FreeRTOS identifiers: the `(x\|v\|ux\|pv\|ul)(Task\|Queue\|Semaphore\|Timer\|EventGroup\|StreamBuffer\|Ringbuffer\|Port)[A-Z]\w*` family, `port[A-Z_]\w*`, `pd(MS_TO_TICKS\|TRUE\|FALSE\|PASS\|FAIL)`, `config[A-Z][A-Z_]+`, `\w+Handle_t`, `Static\w+_t`, `TickType_t`, `BaseType_t` |
| `cfg` | all | `CONFIG_(IDF\|ESP\|ESP32S3\|FREERTOS\|SPIRAM\|SOC)\w*`, `ESP_PLATFORM`, `IDF_TARGET\w*`, `IDF_PATH`, `idf_component_register`, `sdkconfig`; the file name `idf_component.yml` |
| `isa` | all | `xtensa` (case-insensitive), `\bxt_\w+`, `XtExcFrame`, `XCHAL_\w+`, `esp32s3` |
| `tool` | `.py`, `.cmake`, `CMakeLists.txt` | `idf.py`, `esptool`, `espefuse`, `espsecure`, `esp-idf` (case-insensitive), `.duneos_idf`, `find_idf_root` |

### The doc: `docs/dev/port-inventory.md`

1. A short header: what is scanned, the kinds legend, how to get line numbers (`python3 tools/dbt.py port-inventory`).
2. One Markdown table per root group: kernel, loader, `lib/` + libdune + SDK, `arch/`, `main/`, dbt + bspgen. Columns `| File | Kinds | Interface | Phase 28 action | Note |`:
   - **File:** path in backticks, relative to the repo root.
   - **Kinds:** comma-separated, sorted.
   - **Interface:** one of `OSAL`, `HAL`, `arch.cmake`, `arch-ops`, `toolchain-plugin`, `abi`, `none`.
   - **Phase 28 action:** one of `keep` (same ESP-IDF API exists on the P4), `port` (new `arch/riscv32` implementation needed), `extract` (move ISA code behind `duneos_arch_ops_t` / `duneos_arch_exception_t`, per ROADMAP Phase 28), `retarget` (config/toolchain/chip values for riscv32/P4), `defer-28.5` (only a non-ESP-IDF port needs it).
   - **Note:** one line saying what must change; not empty for `port`, `extract`, `retarget`.
3. A closing "Phase 28 plan" section: `extract` rows, then `port`, then `retarget`, as an ordered checklist naming files.

### `dbt port-inventory`

Registered in `tools/dbt/cli.py`. No flag: prints `path:line:kind` for every hit (same scan over the git index). `--check`: exits non-zero and names each problem when the doc and the scan disagree.

### Docs kept in sync

- `mkdocs.yml`: nav entry `Port inventory: dev/port-inventory.md` next to "Adding an architecture".
- `docs/dev/adding-an-architecture.md`: link to the inventory.
- `docs/dev/dbt/overview.md`: the new command.
- `ROADMAP.md`: §6 item 9 becomes `[x]` with a link; the Phase 28 header links the doc as its plan.
- `CHANGELOG.md`: `[Unreleased] / Added` entry.
- `CLAUDE.md`: the milestone row drops "an inventory of every ESP-IDF/Xtensa touchpoint" from "Still open".

## Acceptance criteria

- [ ] **AC1 — Doc exists and is in the nav.** `docs/dev/port-inventory.md` exists; `mkdocs.yml` `nav` contains `dev/port-inventory.md`. `test_port_inventory.py::test_doc_in_mkdocs_nav` (index).
- [ ] **AC2 — Doc and scan agree.** The set of files in the doc's tables equals the set the detection rule finds in the git index; each row's `Kinds` equals the scanned kinds. `test_inventory_matches_tree`.
- [ ] **AC3 — An empty sweep cannot pass.** The scan finds ≥ 80 files and includes: `kernel/duneos_loader/src/loader.c` `isa`; `kernel/duneos_kernel/src/osal_freertos.c` `rtos`; `arch/xtensa_esp32s3/hal/hal_gpio.c` `inc`; `tools/dbt/toolchain/esp_idf.py` `tool`; `tools/duneos-bspgen.py` `cfg`. `test_scan_floor`.
- [ ] **AC4 — The gate goes red on drift** (pure-function tests, no file writes): `test_gate_is_red_on_unlisted_file` (a source with `#include "esp_log.h"` at an unlisted path → named as missing); `test_gate_is_red_on_stale_row` (a row for a file with no hits or untracked → named stale); `test_gate_is_red_on_kind_mismatch` (a listed file gains a new kind → names file and kind).
- [ ] **AC5 — Comments are not touchpoints.** A `.c` whose only `xtensa`/`esp_err_t` text is inside comments yields no kinds; a `.py` line starting with `# ESP-IDF` yields none. `test_comment_only_mention_is_not_a_touchpoint`.
- [ ] **AC6 — Judgement columns valid and path-consistent.** Every `Interface` and `Phase 28 action` is from the vocabularies; `Note` non-empty for `port`/`extract`/`retarget`. Path rules: `arch/*/hal/*` → `HAL`; `kernel/duneos_kernel/src/osal_*.c` and `include/duneos/osal.h` → `OSAL`; `tools/dbt/toolchain/*` → `toolchain-plugin`; `arch/*/arch.cmake` → `arch.cmake`. `test_rows_use_known_vocabulary`.
- [ ] **AC7 — ISA code to extract is marked.** `kernel/duneos_loader/src/loader.c` and `kernel/duneos_kernel/src/supervisor.c` carry `extract` and appear in the "Phase 28 plan" section. `test_phase28_plan_lists_extract_rows`.
- [ ] **AC8 — The command works.** `dbt.cli.main(["port-inventory", "--check"])` returns 0 on the committed tree; `dbt.cli.main(["port-inventory"])` prints at least one line matching `^kernel/duneos_loader/src/loader\.c:\d+:isa$`. `test_cli_port_inventory`, via `dbt.cli.main`, never `tools/dbt.py`.
- [ ] **AC9 — Test rules.** All tracked content read through the git index, never the working tree, never a gitignored path (root `conftest.py` green). `python3 tools/dbt.py test` passes.
- [ ] **AC10 — Docs in sync** (`git grep` on the committed tree): `ROADMAP.md` §6 item 9 has `[x]` and `docs/dev/port-inventory.md`; the Phase 28 header has `docs/dev/port-inventory.md`; `CHANGELOG.md` `[Unreleased]` has `PORT-INV-01`; `docs/dev/adding-an-architecture.md` has `port-inventory.md`; `docs/dev/dbt/overview.md` has `port-inventory`; `CLAUDE.md` no longer contains `an inventory of every ESP-IDF/Xtensa touchpoint`.
- [ ] **AC11 — Host-only.** `git diff --stat main...HEAD` touches nothing under `kernel/`, `arch/`, `main/`, `lib/`, `libdune/`, `sdk/`, `apps/`, `boards/`.

## Out of scope

- Any C, kernel, HAL, loader or ABI change; `DUNEOS_ABI_VERSION` unchanged.
- The extraction or P4 port itself (Phase 28); Phase 28.5 dbt refactors.
- `apps/`, `tests/host/`, `third_party/`, `boards/` (incl. bspgen outputs), `profiles/`.
- Root `CMakeLists.txt` and `sdkconfig.defaults` (Q2).
- ADR 050 (Q5).
- `.github/workflows/ci.yml`: the existing count floor is a minimum and only rises.

## Risks

- **Pattern false positives/negatives**: `config[A-Z]…` and `port[A-Z_]…` could match DuneOS identifiers (limited to `.c/.h`; the Builder inspects the first scan); Python docstrings are not stripped. The two-way check makes an over-broad rule show up as odd rows, not silent gaps.
- **Maintenance friction**: a new `esp_*` call in a file without an `api` row turns the gate red — intended. Line moves never do.
- **Judgement columns can be wrong but pass**: the Verifier spot-checks the `kernel/src/drivers/**` rows against the P4's peripheral set (no WiFi on the P4, for example).
- **Commit before you measure**: the test reads the index; the Builder commits the doc before running the gates.

## Open questions

- Q1 — Line numbers in the committed doc, as the need's "(file:line)" suggests? Options: (a) file-level doc, `dbt port-inventory` prints live `file:line`; (b) a Lines column regenerated by `--write` and checked exactly; (c) hit counts per kind.
  Default: (a). Line numbers in ~100 files would turn the gate red on most kernel edits; (a) keeps "where" exact and on demand.
  Answer: (a). Line numbers in ~100 files would turn the gate red on most kernel edits; (a) keeps "where" exact and on demand. (default applied automatically)
- Q2 — Include the root `CMakeLists.txt`, `sdkconfig.defaults` and partition-related root files?
  Default: no — the need names the roots; they are Phase 28.5 front 2; the scanned roots are listed in the doc header, so the omission is visible.
  Answer: no — the need names the roots; they are Phase 28.5 front 2; the scanned roots are listed in the doc header, so the omission is visible. (default applied automatically)
- Q3 — Include `tools/duneos-bspgen.py`, outside `tools/dbt/`?
  Default: yes — `dbt bspgen` wraps it and it is where the P4's `sdkconfig.board` values come from (`retarget`).
  Answer: yes — `dbt bspgen` wraps it and it is where the P4's `sdkconfig.board` values come from (`retarget`). (default applied automatically)
- Q4 — Inventory hits in `tools/dbt/tests/**`?
  Default: no — fixtures asserting ESP-IDF behaviour of tools already listed; they would double the rows without adding plan content.
  Answer: no — fixtures asserting ESP-IDF behaviour of tools already listed; they would double the rows without adding plan content. (default applied automatically)
- Q5 — Update ADR 050's OSAL-02 addendum to point at the inventory?
  Default: no — the ADR records a decision; the inventory is linked from ROADMAP and the dev wiki.
  Answer: no — the ADR records a decision; the inventory is linked from ROADMAP and the dev wiki. (default applied automatically)
