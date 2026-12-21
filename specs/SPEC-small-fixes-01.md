# SPEC-small-fixes-01 — four small fixes in one change

Status: APPROVED (by the orchestrator, 2026-12-19)

Files scope: `apps/system/shell_core/`, `apps/system/bin/free/`, `apps/system/iconcache/duneos.yaml`, `kernel/duneos_kernel/include/duneos/{meminfo,abi}.h`, `kernel/duneos_kernel/src/{supervisor,vfs}.c`, `tools/duneos-bspgen.py`, `tests/host/test_shell_script.c`, `tools/dbt/tests/`, docs (`docs/user/running-apps.md`, `docs/dev/abi.md`, `docs/dev/adding-a-board.md`, `docs/dev/sdk/app-manifest.md`, `docs/backlog.md`), `CHANGELOG.md`, `ROADMAP.md`.

## 1. `true` and `false` builtins

The shell has no `true`/`false`, so `cmd && true` and `false || echo x` fail with "not found".

- AC1.1: `true` sets `$?` to 0 and `false` sets it to 1, in the line runner and in `sh`.
- AC1.2: `false || echo x` prints `x`; `true && echo y` prints `y`; `false && echo z` prints nothing and leaves `$?` 1; `if false` takes the else branch.
- AC1.3: both are in the builtin table (`is_builtin`), the completion list and `help`.
- AC1.4: `docs/user/running-apps.md` lists them. Host test `test_true_false` in `tests/host/test_shell_script.c`.

## 2. `free` prints the PSRAM row

- AC2.1: `duneos_meminfo_t` ends with `psram_total`, `psram_free`, `psram_largest` (external heap), all zero on a board without PSRAM (`CONFIG_SPIRAM` unset).
- AC2.2: `free` prints a `PSRAM` row (total, free, largest) when `psram_total` is non-zero, and no row otherwise (CardPuter).
- AC2.3: the struct grew, so an app built against the old header would be overrun: `DUNEOS_ABI_VERSION` 10 to 11, `DUNEOS_VERSION_STRING` `0.11.0`, history entry in `abi.h`, `docs/dev/abi.md`, `docs/dev/sdk/app-manifest.md`, `CHANGELOG.md`. The tests that pinned version 10 accept the series from 10 on.

## 3. `iconcache` heap on a 128 px board

The pool is `heap_size: 28672`, sized for 64 px. A 480x800 panel (Guition) shows 128 px icons: 55298 B of working set, the render fails with "out of memory".

- AC3.1: on a board with PSRAM the pool is `heap_size_psram: 131072` (placed in PSRAM, above `DUNEOS_POOL_EXTERNAL_MIN`; it also covers the 192 px renderer bound).
- AC3.2: the no-PSRAM boards keep `heap_size: 28672` (resident RAM of the CardPuter unchanged, measured by `dbt system size`).
- AC3.3: a pytest derives each display board's largest icon size from `board_facts.icon_sizes` and asserts the pool in force covers the working set.
- Pending: the Guition board run (another agent owns that board).

## 4. `DUNEOS_SD_FREQ_KHZ` applied

- AC4.1: `sd_card_bring_up` sets `host.max_freq_khz = DUNEOS_SD_FREQ_KHZ` for SPI and SDMMC.
- AC4.2: bspgen accepts `sd_card.freq_khz` (20000 or 40000) on SPI too and emits it, default 20000. It no longer emits the SPI bus's `max_freq_hz` (40000 on T-Embed, esp32s3-devkitc, esp32p4-devkitm), which is not an SD figure.
- AC4.3: no board declares `sd_card.freq_khz`, so every board's effective clock stays 20 MHz (SDMMC Guition 20000 too; its 40000 in `board.yaml` is the WiFi companion's SDIO clock). A faster card clock is a per-board opt-in, gated on a board run.
- AC4.4: `BL-SD-FREQ-UNAPPLIED` is removed from `docs/backlog.md`; `docs/dev/adding-a-board.md` documents the key.

## 5. Deterministic sysbin packing

- AC5.1: `flashimg._pack` walks the staging tree in sorted directory and file order, so the same tree always gives byte-identical image bytes (the bytes change once against main). Pytest `test_sysbin_pack_deterministic.py` builds one tree in two creation orders and with a scrambled walk and compares the images.

## Gates and board checks

Host + pytest + `dbt test` green; CI FLOOR raised by the new pytest count. LEG-37 board run on the CardPuter and the T-Embed: 3 boots to the launcher, `true; echo $?`, `false; echo $?`, `free`, SD read, app load, `run test_crash` back to the prompt, no canary or watchdog report.
