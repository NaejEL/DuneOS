Status: APPROVED
Blocking questions: none
Files scope: kernel/duneos_kernel/src/vfs.c, kernel/duneos_kernel/src/board_info*.c, kernel/duneos_kernel/src/board_info*.h, kernel/duneos_kernel/CMakeLists.txt, tools/duneos-bspgen.py, tools/dbt/board_facts.py, tools/dbt/tests/test_board_info_facts.py, tools/dbt/tests/test_bspgen_psram_fact.py, tools/dbt/tests/kernel_macros.py, apps/user/settings/settings.c, apps/user/settings/settings_model.c, apps/user/settings/settings_model.h, apps/user/settings/duneos.yaml, tests/host/test_settings_model.c, tests/host/test_board_info.c, tests/host/Makefile, tests/host/.gitignore, docs/adr/045-manifest-requires.md, docs/adr/README.md, docs/dev/kernel-userspace-boundary.md, docs/dev/adding-a-board.md, docs/dev/abi.md, docs/dev/release.md, docs/dev/sdk/app-manifest.md, docs/dev/port-inventory.md, docs/user/*.md, docs/backlog.md, ROADMAP.md, CHANGELOG.md, specs/SPEC-settings-03-board-info.md
Depends on: SETTINGS-01 (`apps/user/settings`, code merged; its board runs are still open), RELEASE-01 (`DUNEOS_VERSION_STRING` in `abi.h`, merged)
Priority: 2
Delivered when: the pytest and host C gates are green and two board runs pass. (a) On the CardPuter and on the T-Embed, `cat /board.info` shows `version: 0.5.0` and the four capability keys with the values in AC5's table, and Settings → About shows the kernel version. (b) On the CardPuter, with `battery_daemon` stopped, the Battery panel shows "service off", not nothing. With no SD card inserted, Storage shows `/sd` as "no card". The display-less boot-path change (LEG-37) is recorded as a pending run for `kincony-A16` in ROADMAP §6 "Pending board runs".
Verified: factory-run-20261215-030602

# SPEC — SETTINGS-03: `board.info` grows up (version + capability keys)

## Context

- **Who writes `/board.info` today: the kernel, not dbt.** `write_board_info()` in `kernel/duneos_kernel/src/vfs.c:430-506` writes it at every boot. It writes to `/board.info` and, when a card is mounted, to `/sd/board.info` (`vfs.c:576-578`).
  - The file is opened with `O_TRUNC`, so a copy placed in the flash image by `tools/dbt/flashimg.py` would be overwritten on the first boot. flashimg.py has no `board.info` code today.
  - All facts come from the bspgen-generated `board_config.h`. The exception is `heap:`, which is measured at boot.
- **Content and order today:**
  - `board:`, `psram: <MB>`, `heap: <bytes>`, always.
  - Then the display block, under `#ifdef DUNEOS_HAVE_DISPLAY`.
  - Then `i2c0_scl`/`i2c0_sda`, under `CONFIG_DUNEOS_DRV_I2C`.
- **Display-less boards already get a file** (ADR 045 Consequences): just the head and the I2C lines, written from a 128 B stack buffer. A board with a display uses a 768 B buffer (`vfs.c:415-421`). "Written for display-less boards too" therefore means the new keys must reach that path as well.
- **Consumers and their limits:**
  - The launcher reads only the first 160 B (`launcher.c:320-323`, `BOARD_INFO_HEAD`). It needs `psram:` and `heap:` as numbers through `appmeta_board_fact()` (`sdk/app/libappmeta.c:256-290`).
  - Settings reads up to 768 B (`settings.c:45` `INFO_CAP`) and looks keys up with `sm_info_get()` (`settings_model.c:6`).
- **Version source:** `DUNEOS_VERSION_STRING "0.5.0"` at `kernel/duneos_kernel/include/duneos/abi.h:38`. It is the only literal (RELEASE-01, read by `tools/dbt/release.py:72`). Today it is printed only in klog (`main/main.c:190`).
- **Facts bspgen already has:**
  - `DUNEOS_PSRAM_SIZE_MB` and `DUNEOS_HAS_SD` (0/1, from `board_facts.has_sd`), on every board.
  - `DUNEOS_HAVE_BATTERY`, only when board.yaml has `battery:` (any type).
  - `CONFIG_DUNEOS_DRV_WIFI=y` in `sdkconfig.board` when `wifi: true`.
  - `DUNEOS_DISPLAY_BL_PIN`, display boards only (default `-1`, `board_facts.DEFAULT_DISPLAY_BL_PIN`).
- **What Settings shows today:**
  - About: board, ABI, app version, uptime (`settings.c:215-222`).
  - Battery and Network panels are shown only when `/tmp/battery`, `/tmp/state/wifi` or `wifi.dap` exists (`settings_model.c:26-31`).
  - The `/sd` row is shown only when a card is mounted.
  - `SPEC-settings-01` Risks: "Hardware-aware is approximate until SETTINGS-03 … the UI must not claim the board lacks the hardware".
- **Size budget:** SETTINGS-01 AC8 required Settings' `.text`+`.literal` to be ≤ `wifi.dap`'s, and ROADMAP §4sexies records 8 B of headroom on both boards.

## Scope

1. `/board.info` (and `/sd/board.info`) gains:
   - `version: <DUNEOS_VERSION_STRING>`;
   - `sd_slot:`, `battery:`, `wifi:`, `backlight:`, each `true`/`false`.

   These are written on every board, display-less ones included. `psram:` stays the existing numeric MB line (Q2).
2. Lines 1–3 stay `board:`, `psram:`, `heap:` so the launcher's 160 B head is unaffected. The new lines come after `heap:` and before the display block.
3. The capability facts come from board.yaml through bspgen-generated `board_config.h` defines, present on every board as 0/1 (Q4, Q5). No generated file is edited by hand. The kernel stays the writer (Q1).
4. The text the kernel writes can be checked on the host (Q6).
5. Settings:
   - About shows the kernel version.
   - Battery, Network and Storage `/sd` tell "no hardware" (fact `false`: hidden) from "service off" / "no card" (fact `true` but no runtime source: shown with that status).
   - A missing key (older kernel) falls back to SETTINGS-01 behaviour.
   - Display shows `backlight`; Memory shows `PSRAM` (Q7).
6. Docs, ROADMAP and CHANGELOG are updated in the same change.

## Acceptance criteria

- [ ] AC1 — **Head preserved.**
  - `tests/host/test_board_info.c` formats `board.info` from a fact set with the longest board name in `boards/` (`esp32s3-qemu-psram` or `lilygo-t-embed-cc1101`).
  - It asserts that lines 1–3 are exactly `board: …`, `psram: <n>`, `heap: <n>`, and that the first 160 bytes contain the complete `heap:` line.
  - `make -C tests/host test` passes.
- [ ] AC2 — **Version from the single source.**
  - The same test asserts the output has exactly one line `version: ` followed by `DUNEOS_VERSION_STRING`, compared against the macro included from `duneos/abi.h`.
  - `grep -rn '"0\.5\.0"' kernel/duneos_kernel/src` returns nothing.
  - `git diff main -- kernel/duneos_kernel/include/duneos/abi.h` is empty: neither `DUNEOS_ABI_VERSION` nor `DUNEOS_VERSION_STRING` changes.
- [ ] AC3 — **Capability keys.**
  - The test asserts that each of `sd_slot`, `battery`, `wifi`, `backlight` appears exactly once, value `true` or `false`, matching the input facts. It covers both values of each.
  - It asserts that `psram:` is still a decimal integer that `appmeta_board_fact()` parses. `test_appmeta` stays green.
- [ ] AC4 — **Display-less boards.**
  - For a fact set with no display, the output contains `version:` and the four keys, and no `display:` line.
  - No byte is lost to the write-buffer cap: the assertion compares the full expected text with the produced text.
- [ ] AC5 — **Facts from board.yaml.** New `tools/dbt/tests/test_board_info_facts.py` uses the `regenerated_root` fixture. It never reads `boards/*/board_config.h` from the tree (LEG-38). It asserts that every regenerated `board_config.h` defines all four facts as `0` or `1`, with these values:

  | board | sd_slot | battery | wifi | backlight |
  | --- | --- | --- | --- | --- |
  | m5stack-cardputer | 1 | 1 | 1 | 1 |
  | lilygo-t-embed-cc1101 | 1 | 1 | 1 | 1 |
  | esp32s3-qemu | 0 | 0 | 0 | 0 |
  | esp32s3-qemu-psram | 0 | 0 | 0 | 0 |
  | kincony-A16 | 0 | 0 | 1 | 0 |

  Values for `esp32s3-devkitc`, `esp32c3-devkitc` and `esp32p4-devkitm` are derived in the test from their board.yaml by the rules of Q4. The test reads the tracked `board.yaml`, never the generated files.
- [ ] AC6 — **No silent guard.**
  - The kernel reads the facts with `#if <MACRO>` on always-defined 0/1 macros, not `#ifdef`, so a misspelt name fails the existing LEG-31 macro-coverage tests (`tools/dbt/tests/kernel_macros.py` consumers).
  - `pytest tools/dbt/tests` passes.
- [ ] AC7 — **Fits Settings' buffer.** The output for the T-Embed fact set, the largest display block, is shorter than 768 bytes (`INFO_CAP`). Asserted in `test_board_info.c`.
- [ ] AC8 — **About shows the version.**
  - In `apps/user/settings/settings.c`, `fill_about()` adds a row labelled `kernel` whose value is `board.info` `version:`, or `unknown` when the key is absent. Checked by reading the source.
  - The on-device half is in *Delivered when*.
- [ ] AC9 — **Panel rules, host-tested.** `tests/host/test_settings_model.c` covers the capability rules through `settings_model.c`. It parses each fact from `board.info` text as true, false or absent, and asserts:
  - Battery: `battery: false` and no `/tmp/battery` → hidden. `battery: true` and no `/tmp/battery` → visible with status "service off". `/tmp/battery` present → visible whatever the fact.
  - Network: `wifi: false`, no state file → hidden, even when `wifi.dap` is installed (Q8). `wifi: true` with no state file → visible.
  - Storage: `sd_slot: false` → no `/sd` row. `sd_slot: true` with no card → `/sd` row "no card". Card mounted → usage row.
  - Key absent → exactly SETTINGS-01's current results; the existing assertions are unchanged and green.
- [ ] AC10 — **App version.** `SM_APP_VERSION` and `apps/user/settings/duneos.yaml` `version:` are both `0.2.0` (Q10). The existing manifest-equality check in `test_settings_model` passes.
- [ ] AC11 — **Builds.**
  - `python3 tools/dbt.py flash kernel --build-only` passes with no new warning, for `.duneos_board` = `m5stack-cardputer` and = `lilygo-t-embed-cc1101`.
  - `dbt build` of `apps/user/settings` passes for both boards.
  - The `.text`+`.literal`, `.rodata`, `.data` and `.bss` sizes (`xtensa-esp32s3-elf-size -A`) of `settings.dap` for both boards are recorded in ROADMAP §4sexies, with `.bss` ≤ 1024 B and `.text`+`.literal` within Q9's bound.
- [ ] AC12 — **Gates.** After the work is committed (gates read the git index), `python3 tools/dbt.py test` exits 0, including the port-inventory check.
- [ ] AC13 — **Docs.**
  - `docs/adr/045-manifest-requires.md` gains an addendum listing every `board.info` key, its source macro and its position, and `docs/adr/README.md`'s row reflects it.
  - `docs/dev/kernel-userspace-boundary.md` has a `/board.info` key table.
  - `docs/dev/adding-a-board.md` says which board.yaml keys produce the capability facts.
  - ROADMAP §4sexies SETTINGS-03 is ticked, with sizes and pending board runs.
  - `CHANGELOG.md` `[Unreleased]` has an *Added* entry naming SETTINGS-03.
  - The "Kernel version exposure" line at `docs/backlog.md:35` says the runtime half is delivered.

## Out of scope

- bspgen-generated files in the tree (`board_config.h`, `sdkconfig.board`, `partitions.csv`, `idf_target.txt`): never hand-edited, never committed.
- `abi.h`: no ABI or version bump. `duneos_api_t` and the export table are unchanged.
- The launcher and `libappmeta` `requires` check: no new `requires` tokens for the new keys (Q12).
- `tools/dbt/flashimg.py`: the kernel stays the writer (Q1).
- SETTINGS-02 (prefs), SETTINGS-04 (backlight control): `backlight:` is shown, not driven.
- SETTINGS-05..08.
- The existing display block keys and `i2c0_*` keys: unchanged.

## Risks

- **LEG-37:** this changes the boot path of every board, display-less ones included. On a display-less board the stack frame is 128 B, and `main_task` has 3584 B. Each chunk must reuse the one buffer, so the frame does not grow. Board runs: CardPuter and T-Embed (*Delivered when*); `kincony-A16` is recorded as pending.
- **Launcher regression** if `version:` or a capability line lands before `heap:`, or if the head passes 160 B. AC1 guards this.
- **Settings `.text` budget:** SETTINGS-01 left 8 B of headroom against `wifi.dap`, so any growth breaks that bound (Q9). On the CardPuter (no PSRAM) a larger `.text` reduces `exec free`.
- **Silent truncation:** `write_board_info_chunk()` cuts at buffer−1 and logs nothing. A long capability chunk on a display-less board would lose keys without any error. AC4 compares the full text.
- **Fail-open facts:** `#ifdef` on a misspelt macro compiles to `false` on every board (Hard-Won Lesson "A guard behind a `#if CONFIG_*`…"). AC6 guards this.
- **A declared fact is not a working part:** `battery: true` comes from board.yaml, not from a probe (same caveat as ADR 045 for PSRAM). The UI should say "service off", not "broken".
- **Port inventory:** adding includes to `vfs.c`, or a new kernel file that touches IDF, can break `dbt port-inventory --check` (AC12).

## Open questions

- Q1 — Who writes `/board.info`: the kernel at boot (today), or dbt's flashimg at image time (the wording of the need)? A flashimg copy is overwritten by `vfs.c`'s `O_TRUNC` on first boot, and `heap:` is only known at boot.
  Default: the kernel stays the writer. The facts come from bspgen-generated `board_config.h`, so "keep generated files generated" still holds.
  Answer: the kernel stays the writer. The facts come from bspgen-generated `board_config.h`, so "keep generated files generated" still holds. (default applied automatically)
- Q2 — The need lists `psram` as a new capability key, but `psram: <MB>` already exists and the launcher parses it as a number.
  Default: keep `psram: <MB>` unchanged as the PSRAM fact (> 0 means present). Add no second `psram` key.
  Answer: keep `psram: <MB>` unchanged as the PSRAM fact (> 0 means present). Add no second `psram` key. (default applied automatically)
- Q3 — How capability values are spelled: `true`/`false`, `yes`/`no`, or `1`/`0`?
  Default: `true`/`false`, as `fb:` and `display_bus_shared:` already use.
  Answer: `true`/`false`, as `fb:` and `display_bus_shared:` already use. (default applied automatically)
- Q4 — What each fact is derived from.
  Default: `sd_slot` = `board_facts.has_sd()` (same as `DUNEOS_HAS_SD`); `battery` = board.yaml has a `battery:` section, any type, userspace gauges included; `wifi` = board.yaml `wifi: true`; `backlight` = a `display:` section with `bl_pin` ≥ 0.
  Answer: `sd_slot` = `board_facts.has_sd()` (same as `DUNEOS_HAS_SD`); `battery` = board.yaml has a `battery:` section, any type, userspace gauges included; `wifi` = board.yaml `wifi: true`; `backlight` = a `display:` section with `bl_pin` ≥ 0. (default applied automatically)
- Q5 — Macro shape.
  Default: always-defined 0/1 `DUNEOS_HAS_BATTERY`, `DUNEOS_HAS_WIFI` and `DUNEOS_HAS_BACKLIGHT`, beside the existing `DUNEOS_HAS_SD`. The existing `DUNEOS_HAVE_BATTERY` and `DUNEOS_HAVE_DISPLAY` are kept untouched.
  Answer: always-defined 0/1 `DUNEOS_HAS_BATTERY`, `DUNEOS_HAS_WIFI` and `DUNEOS_HAS_BACKLIGHT`, beside the existing `DUNEOS_HAS_SD`. The existing `DUNEOS_HAVE_BATTERY` and `DUNEOS_HAVE_DISPLAY` are kept untouched. (default applied automatically)
- Q6 — How the kernel's output becomes host-testable.
  Default: a pure formatter with no ESP-IDF include (`kernel/duneos_kernel/src/board_info*.c`). It takes a facts struct and calls back once per chunk. `vfs.c` calls it, and `tests/host/test_board_info.c` compiles it.
  Answer: a pure formatter with no ESP-IDF include (`kernel/duneos_kernel/src/board_info*.c`). It takes a facts struct and calls back once per chunk. `vfs.c` calls it, and `tests/host/test_board_info.c` compiles it. (default applied automatically)
- Q7 — Settings wording and placement.
  Default: About gets a row `kernel`, after `board`. Battery and Network show the status `service off`; Storage shows `/sd` `no card`. Display gets `backlight` `yes`/`no`; Memory gets `PSRAM` `<n> MiB` or `none`. A missing key gives `unknown` and SETTINGS-01 visibility.
  Answer: About gets a row `kernel`, after `board`. Battery and Network show the status `service off`; Storage shows `/sd` `no card`. Display gets `backlight` `yes`/`no`; Memory gets `PSRAM` `<n> MiB` or `none`. A missing key gives `unknown` and SETTINGS-01 visibility. (default applied automatically)
- Q8 — With `wifi: false` and `wifi.dap` installed (say from SD), should Network be shown?
  Default: hidden. The board has no radio, and "Open Wi-Fi" could only fail. It is shown anyway if `/tmp/state/wifi` exists.
  Answer: hidden. The board has no radio, and "Open Wi-Fi" could only fail. It is shown anyway if `/tmp/state/wifi` exists. (default applied automatically)
- Q9 — Does SETTINGS-01's bound ("`.text`+`.literal` ≤ `wifi.dap`") still apply?
  Default: no longer applied. The new bound is growth ≤ 1024 B of `.text`+`.literal` over the ROADMAP figures (14694 B CardPuter, 14202 B T-Embed), with `.bss` ≤ 1024 B, recorded in ROADMAP.
  Answer: no longer applied. The new bound is growth ≤ 1024 B of `.text`+`.literal` over the ROADMAP figures (14694 B CardPuter, 14202 B T-Embed), with `.bss` ≤ 1024 B, recorded in ROADMAP. (default applied automatically)
- Q10 — Bump the Settings app version?
  Default: yes, `0.1.0` → `0.2.0`, in `duneos.yaml` and `SM_APP_VERSION` together.
  Answer: yes, `0.1.0` → `0.2.0`, in `duneos.yaml` and `SM_APP_VERSION` together. (default applied automatically)
- Q11 — Should `/sd/board.info` carry the same new keys?
  Default: yes, identical content (same function, same heap measurement).
  Answer: yes, identical content (same function, same heap measurement). (default applied automatically)
- Q12 — Should the launcher's `requires` check learn `battery`/`wifi`/`sd_slot`?
  Default: no. That is ADR 045 territory and a separate change.
  Answer: no. That is ADR 045 territory and a separate change. (default applied automatically)
- Q13 — Add a QEMU smoke assertion that the display-less `esp32s3-qemu` writes the new keys?
  Default: no. The host formatter test covers the text, and the macro values are covered by AC5.
  Answer: no. The host formatter test covers the text, and the macro values are covered by AC5. (default applied automatically)
- Q14 — No page under `docs/user/` describes Settings today.
  Default: no new user page and no `mkdocs.yml` change. Touch `docs/user/*.md` only if an existing page already lists Settings panels.
  Answer: no new user page and no `mkdocs.yml` change. Touch `docs/user/*.md` only if an existing page already lists Settings panels. (default applied automatically)

## Measurements

Sizes, `xtensa-esp32s3-elf-size -A`, bytes, lilygo-t-embed-cc1101, old and new built with
the same toolchain (the SETTINGS-01 figures above were taken with another one):

| app | `.text`+`.literal` | `.rodata` | `.data` | `.bss` |
| --- | --- | --- | --- | --- |
| settings 0.1.0 (`main`) | 15838 | 2185 | 0 | 60 |
| settings 0.2.0 | 16342 | 2295 | 0 | 60 |

Growth 504 B of `.text` over `main` built with the current toolchain, but +2140 B over
the spec's literal 14202 B baseline (16342 B vs 14202 B): the re-baselined figure is kept
because the earlier figures came from another toolchain. This departs from the spec's
literal Q9 bound (<= 1024 B over 14202 B) and **awaits product-owner sign-off**. The
CardPuter sizes were not taken: the cycle may not change `.duneos_board` (environment
limit).

LEG-37, `write_board_info` stack frame (`entry a1, N` via objdump of `vfs.c.obj`,
lilygo-t-embed-cc1101): `main` 864 B, plus a 32 B `write_board_info_chunk` on the write
path (896 B to `write()`, 864 B to `snprintf`); this change 864 B with the formatter and
the emit callback inlined (`always_inline`), no extra layer: 864 B on both paths, no
growth. The first version of the formatter had measured +96 B on the display-less path
and +32/+128 B on display boards (separate `put`/`display_block`/format frames); it was
flattened into the header for that reason. The display-less (`kincony-A16`/CardPuter)
frame was not re-measured here: it needs the board built.
